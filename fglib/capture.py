"""Kernel, user and mixed capture entry point."""
import argparse
import contextlib
import fcntl
import fnmatch
import json
import math
import os
from pathlib import Path
import platform
import re
import secrets
import shutil
import shlex
import signal
import stat
import subprocess
import sys
import tempfile

from . import uftrace_runtime
from .raw import MAGIC as RAW_MAGIC


SCHED_EVENTS = ('sched_switch', 'sched_waking', 'sched_wakeup')
OPTIONAL_SCHED_EVENTS = ('sched_blocked_reason',)
LIFECYCLE_EVENTS = ('sched_process_exec', 'sched_process_exit')
FILTERS = ('set_ftrace_pid', 'set_event_pid', 'set_graph_function', 'set_graph_notrace',
           'set_ftrace_filter', 'set_ftrace_notrace')
SETTINGS = ('tracing_on', 'current_tracer', 'trace_clock', 'max_graph_depth',
            'tracing_cpumask', 'set_event', 'buffer_size_kb') + FILTERS


def resolve_events(root, selectors):
    available = sorted(str(path.parent.relative_to(Path(root) / 'events')).replace('/', ':')
                       for path in (Path(root) / 'events').glob('*/*/enable'))
    selected = []
    for selector in selectors:
        if not re.fullmatch(r'[A-Za-z0-9_*?]+(?::[A-Za-z0-9_*?]+)?', selector):
            raise OSError('invalid event selector: ' + selector)
        pattern = selector if ':' in selector else selector + ':*'
        matches = [name for name in available if fnmatch.fnmatchcase(name, pattern)]
        if not matches:
            raise OSError('event selector matched no available events: ' + selector)
        selected.extend(name for name in matches if name not in selected)
    return selected


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')


def normalized(name, value):
    value = value.strip()
    if name.endswith('/filter') and value in ('none', '0'):
        return ''
    if name == 'trace_clock':
        match = re.search(r'\[([^\]]+)\]', value)
        return match.group(1) if match else value
    if name in FILTERS:
        return '\n'.join(line for line in value.splitlines()
                         if line and not line.startswith('#') and line != 'no pid')
    return value


class TracefsSession:
    def __init__(self, root, evidence, lock_path=Path('/run/funcgraph-capture.lock'), events=()):
        self.root = Path(root)
        self.evidence = evidence
        self.lock_path = lock_path
        self.lock = None
        self.before = {}
        self.events = events

    def snapshot(self):
        names = list(SETTINGS)
        names += [str(path.relative_to(self.root)) for path in sorted(self.root.glob('options/*'))]
        names += [str(path.relative_to(self.root))
                  for path in sorted(self.root.glob('per_cpu/cpu*/buffer_size_kb'))]
        names += ['events/sched/' + event + '/enable' for event in SCHED_EVENTS + OPTIONAL_SCHED_EVENTS + LIFECYCLE_EVENTS]
        names += ['events/' + event.replace(':', '/') + '/' + field
                  for event in self.events for field in ('enable', 'filter')]
        return {name: normalized(name, (self.root / name).read_text())
                for name in names if (self.root / name).exists()}

    def write(self, name, value):
        if name.endswith('/filter') and value in ('', 'none'):
            value = '0'
        (self.root / name).write_text((' ' if value == '' else str(value)) + '\n')

    def __enter__(self):
        descriptor = os.open(self.lock_path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
        self.lock = os.fdopen(descriptor, 'r+')
        try:
            if not stat.S_ISREG(os.fstat(descriptor).st_mode):
                raise OSError('capture lock is not a regular file')
            try:
                fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise OSError('another fgcapture session owns tracefs') from None
            self.before = self.snapshot()
            for name in ('tracing_on', 'current_tracer', 'trace_clock', 'set_event'):
                if name not in self.before:
                    raise OSError('required tracefs setting is missing: ' + name)
            if self.before['tracing_on'] != '0' or self.before['set_event']:
                raise OSError('tracing/events are active; refusing to interrupt another session')
            if (self.root / 'events/enable').read_text().strip() != '0':
                raise OSError('trace events are enabled; refusing to interrupt another session')
            if any(self.before.get(name) for name in FILTERS):
                raise OSError('mixed capture requires idle tracefs with empty PID/function filters')
            if 'function_graph' not in (self.root / 'available_tracers').read_text().split():
                raise OSError('function_graph tracer is unavailable')
            if 'mono' not in (self.root / 'trace_clock').read_text().replace('[', '').replace(']', '').split():
                raise OSError('tracefs mono clock is unavailable')
            write_json(self.evidence / 'tracefs-before.json', self.before)
            print('fgcapture: using idle tracefs; existing trace buffer contents will be consumed', file=sys.stderr)
            return self
        except BaseException:
            self.lock.close()
            self.lock = None
            raise

    def configure(self, args):
        for event in self.events:
            path = 'events/' + event.replace(':', '/') + '/filter'
            if path in self.before:
                self.write(path, 0)
        for name, value in (('funcgraph-args', int(args.args)), ('funcgraph-retval', 1),
                            ('funcgraph-retaddr', 1)):
            path = 'options/' + name
            if path in self.before:
                self.write(path, value)
            else:
                print('fgcapture: kernel option unavailable: ' + name, file=sys.stderr)

    def __exit__(self, *exception):
        previous = signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGINT, signal.SIGTERM})
        errors = []
        try:
            ordered = ['tracing_on', 'current_tracer']
            ordered += [name for name in self.before if name not in ('tracing_on', 'current_tracer', 'buffer_size_kb')]
            if not any(name.startswith('per_cpu/') for name in self.before):
                ordered += ['buffer_size_kb']
            ordered += ['current_tracer', 'tracing_on']
            for index, name in enumerate(ordered):
                value = ('0' if name == 'tracing_on' else 'nop') if index < 2 else self.before.get(name)
                if value is None:
                    continue
                try:
                    self.write(name, value)
                except OSError as error:
                    errors.append(name + ': ' + str(error))
            try:
                after = self.snapshot()
            except OSError as error:
                after = {}
                errors.append('readback: ' + str(error))
            write_json(self.evidence / 'tracefs-after.json', after)
            differences = {name: [value, after.get(name)] for name, value in self.before.items()
                           if after.get(name) != value}
            write_json(self.evidence / 'tracefs-restore.json', {'errors': errors, 'differences': differences})
            if errors or differences:
                raise OSError('tracefs restoration failed; inspect ' + str(self.evidence / 'tracefs-restore.json'))
            print('fgcapture: restored all {} saved tracefs settings'.format(len(self.before)), file=sys.stderr)
        finally:
            self.lock.close()
            signal.pthread_sigmask(signal.SIG_SETMASK, previous)


class CaptureInterrupted(Exception):
    def __init__(self, signum):
        self.signum = signum


@contextlib.contextmanager
def interruptible():
    received = []

    def handler(signum, frame):
        if not received:
            received.append(signum)
            raise CaptureInterrupted(signum)

    previous = {signum: signal.signal(signum, handler) for signum in (signal.SIGINT, signal.SIGTERM)}
    try:
        yield
    finally:
        for signum, handler in previous.items():
            signal.signal(signum, handler)


def run_record(command):
    process = None
    failed = False
    pending = []

    def defer(signum, frame):
        pending.append(signum)

    try:
        previous = {signum: signal.signal(signum, defer) for signum in (signal.SIGINT, signal.SIGTERM)}
        try:
            process = subprocess.Popen(command, start_new_session=True)
        finally:
            for signum, handler in previous.items():
                signal.signal(signum, handler)
        if pending:
            raise CaptureInterrupted(pending[0])
        return process.wait()
    except BaseException:
        failed = True
        raise
    finally:
        if process is not None and (failed or process.poll() is None):
            previous = signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGINT, signal.SIGTERM})
            try:
                with contextlib.suppress(ProcessLookupError):
                    os.killpg(process.pid, signal.SIGTERM)
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    with contextlib.suppress(ProcessLookupError):
                        os.killpg(process.pid, signal.SIGKILL)
                    process.wait()
            finally:
                signal.pthread_sigmask(signal.SIG_SETMASK, previous)


def positive(value):
    number = int(value)
    if number < 1:
        raise argparse.ArgumentTypeError('must be a positive integer')
    return number


def parser():
    result = argparse.ArgumentParser(description='Capture kernel, user, or mixed function graphs.',
        epilog='Default kernel mode forwards legacy options to fgcapture.sh. '
               'Binary kernel capture: fgcapture --raw --help. '
               'User/mixed examples: fgcapture --user -o user.data -- ./app; '
               'sudo fgcapture --mixed -o mixed.data -- ./app. '
               'Applications need instrumentation (-pg -g on x86_64). '
               'Generate HTML: funcgraph --uftrace mixed.data --timeline --enable-fold --filter --output mixed.html')
    mode = result.add_mutually_exclusive_group()
    mode.add_argument('--kernel', action='store_true', help='kernel-only text capture (default)')
    mode.add_argument('--user', action='store_true', help='user-only uftrace capture; no tracefs access')
    mode.add_argument('--mixed', action='store_true', help='user + kernel, scheduling and exec/exit in one recording')
    result.add_argument('-o', '--output', help='new uftrace directory (default user.data / mixed.data)')
    result.add_argument('--uftrace-bin', help='optional recorder override; bundled uftrace is preferred')
    values = result.add_mutually_exclusive_group()
    values.add_argument('--args', dest='args', action='store_true', help='capture arguments/returns (default)')
    values.add_argument('--no-args', dest='args', action='store_false', help='disable argument capture')
    result.set_defaults(args=True, sched=None)
    scheduling = result.add_mutually_exclusive_group()
    scheduling.add_argument('--sched', dest='sched', action='store_true', help='capture scheduling (default in mixed mode)')
    scheduling.add_argument('--no-sched', dest='sched', action='store_false', help='omit scheduling; retain exec/exit in mixed mode')
    result.add_argument('-b', type=positive, default=16384, metavar='KB', help='kernel buffer KB per CPU (default 16384)')
    result.add_argument('-g', '--graph', help='comma-separated kernel graph roots (default architecture syscall roots)')
    result.add_argument('-n', '--notrace', help='optional comma-separated excluded kernel graph roots')
    result.add_argument('--kernel-depth', type=positive, default=8, help='kernel depth limit (default 8; increase deliberately)')
    result.add_argument('-e', '--event', action='append', default=[], metavar='SYSTEM:EVENT',
                        help='extra kernel tracepoints; repeat, use SYSTEM or quote SYSTEM:*; requires kernel/mixed mode')
    result.add_argument('-A', '--argument', action='append', default=[], help='additional uftrace argument specification')
    result.add_argument('-R', '--retval', action='append', default=[], help='additional uftrace return specification')
    result.add_argument('command', nargs=argparse.REMAINDER, help='-- command [arguments...]')
    return result


def build_command(args, tracer, tracefs=None):
    if args.user and args.event:
        raise OSError('--event requires kernel or mixed mode, not --user')
    command = tracer + ['record', '--clock=mono', '--srcline', '-T', '.@callsite']
    if args.args:
        command += ['--auto-args']
    if args.mixed:
        command += ['-K', str(args.kernel_depth), '--kernel-full', '--kernel-buffer={}k'.format(args.b)]
        events = LIFECYCLE_EVENTS + (SCHED_EVENTS if args.sched is not False else ())
        selected = []
        for event in events:
            if (tracefs / 'events/sched' / event / 'enable').exists():
                selected.append('sched:' + event)
            else:
                print('fgcapture: kernel event unavailable: ' + event, file=sys.stderr)
        if args.sched is not False:
            selected.extend('sched:' + event for event in OPTIONAL_SCHED_EVENTS
                            if (tracefs / 'events/sched' / event / 'enable').exists())
        selected.extend(event for event in resolve_events(tracefs, args.event) if event not in selected)
        for event in selected:
            command += ['-E', event + '@kernel']
    if args.mixed or not args.sched:
        command += ['--no-sched']
    if platform.machine() in ('aarch64', 'arm64'):
        command += ['-P', '.']
    graph = args.graph
    if args.mixed and graph is None:
        architecture = platform.machine()
        roots = {'x86_64': '__x64_sys_.*', 'aarch64': '__arm64_sys_.*', 'arm64': '__arm64_sys_.*'}
        if architecture not in roots:
            raise OSError('choose explicit kernel graph roots with -g on ' + architecture)
        graph = roots[architecture]
    for graph, option in ((graph, '-F'), (args.notrace, '-N')):
        if graph:
            command += [option, ';'.join(name + '@kernel' for name in graph.split(','))]
    for value in args.argument:
        command += ['-A', value]
    for value in args.retval:
        command += ['-R', value]
    return command + ['-d', str(args.output)] + args.command


def kernel_command(arguments):
    source = Path(__file__).resolve().parent.parent / 'fgcapture.sh'
    installed = Path(sys.argv[0]).resolve().with_name('fgcapture.sh')
    script = next((str(path) for path in (source, installed) if path.is_file()), None)
    if not script:
        script = shutil.which('fgcapture.sh')
    if not script:
        raise OSError('fgcapture.sh is unavailable; reinstall FuncGraph')
    boundary = arguments.index('--') if '--' in arguments else len(arguments)
    forwarded = [argument for argument in arguments[:boundary] if argument != '--kernel']
    return subprocess.call(['bash', script] + forwarded + arguments[boundary:])


def tracefs_root():
    for root in (Path('/sys/kernel/tracing'), Path('/sys/kernel/debug/tracing')):
        if (root / 'current_tracer').exists():
            return root
    raise OSError('tracefs is unavailable; mount tracefs before capture')


def raw_parser():
    result = argparse.ArgumentParser(prog='fgcapture --raw', description='Record a trace-cmd container.',
                                     allow_abbrev=False)
    result.add_argument('-o', '--output', default='trace.dat', help='new output file (default trace.dat)')
    result.add_argument('--open-kernelshark', action='store_true',
                        help='capture via sudo, then open KernelShark as the desktop user; do not run this with sudo')
    result.add_argument('-d', metavar='SECONDS', help='record this long without a command (default 1)')
    result.add_argument('-b', type=positive, metavar='KB', help='per-CPU buffer size; default is the kernel instance size')
    result.add_argument('-e', '--event', action='append', default=[], metavar='SYSTEM:EVENT',
                        help='extra kernel tracepoints; repeat, use SYSTEM or quote SYSTEM:*')
    result.add_argument('--function-graph', action='store_true', help='add function_graph (requires -g)')
    result.add_argument('-g', '--graph', metavar='FUNC[,FUNC]', help='graph roots in function-graph mode')
    result.add_argument('--kernel-depth', type=positive, metavar='N', help='maximum graph depth (default 8)')
    result.add_argument('--trace-cmd-bin', metavar='PATH', help='recorder override; default trace-cmd on PATH')
    result.add_argument('command', nargs=argparse.REMAINDER,
                        help='-- command [arguments...]; the command sets duration, not the PID filter')
    return result


def capture_and_open_kernelshark(arguments, output):
    if os.geteuid() == 0:
        raise OSError('run --open-kernelshark as your desktop user, without sudo; only the capture is elevated')
    if not (os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY')):
        raise OSError('--open-kernelshark requires a graphical session; omit it to capture without opening a window')
    sudo = shutil.which('sudo')
    if not sudo:
        raise OSError('sudo is required for --open-kernelshark to elevate only the capture')
    launcher = Path(__file__).resolve().parent.parent / 'fgreport'
    if not os.access(launcher, os.X_OK):
        launcher = shutil.which('fgreport')
    if not launcher:
        raise OSError('fgreport not found; run ./fgcapture from a FuncGraph checkout with KernelShark built')
    launcher = str(launcher)
    try:
        check = subprocess.run([launcher, 'kernelshark', '--check-launch'])
    except KeyboardInterrupt:
        return 130
    except OSError as error:
        raise OSError(f'cannot check KernelShark before capture: {error}') from error
    if check.returncode:
        raise OSError('KernelShark is not ready; capture did not start. '
                      'Fix the launcher error or omit --open-kernelshark to record only')
    capture_entry = str(Path(sys.argv[0]).absolute())
    with subprocess.Popen([sudo, '--', capture_entry, *arguments]) as process:
        try:
            status = process.wait()
        except KeyboardInterrupt:
            return 130
    if status:
        return status if status > 0 else 128 - status
    print(f'fgcapture: opening KernelShark with {shlex.quote(str(output))}', file=sys.stderr)
    try:
        os.execv(launcher, [launcher, 'kernelshark', '--', str(output)])
    except OSError as error:
        raise OSError(f'could not start KernelShark; recording retained at {output}: {error}') from error


def configure_raw(args, instance):
    (instance / 'tracing_on').write_text('0\n')
    tracers = (instance / 'available_tracers').read_text().split()
    tracer = 'function_graph' if args.function_graph else 'nop'
    if tracer not in tracers:
        raise OSError('tracefs tracer unavailable: ' + tracer)
    clocks = (instance / 'trace_clock').read_text().replace('[', '').replace(']', '').split()
    if 'mono' not in clocks:
        raise OSError('tracefs clock unavailable: mono')
    events = [f'sched:{event}' for event in SCHED_EVENTS + OPTIONAL_SCHED_EVENTS + LIFECYCLE_EVENTS
              if (instance / 'events/sched' / event / 'enable').exists()]
    if 'sched:sched_switch' not in events:
        raise OSError('raw capture requires sched:sched_switch')
    events = dict.fromkeys(events + resolve_events(instance, args.event))
    (instance / 'trace_clock').write_text('mono\n')
    if args.b is not None:
        (instance / 'buffer_size_kb').write_text(f'{args.b}\n')
    if args.function_graph:
        for setting in ('set_graph_function', 'max_graph_depth'):
            if not (instance / setting).is_file():
                raise OSError(f'function graph requires per-instance {setting}; refusing to use the top-level buffer')
        (instance / 'max_graph_depth').write_text(f'{args.kernel_depth or 8}\n')
        with (instance / 'set_graph_function').open('w', buffering=1) as graph:
            for name in args.graph.split(','):
                graph.write(name + '\n')
        if not normalized('set_graph_function', (instance / 'set_graph_function').read_text()):
            raise OSError('no function graph roots were installed')
    (instance / 'current_tracer').write_text(tracer + '\n')
    for event in events:
        (instance / 'events' / event.replace(':', '/') / 'enable').write_text('1\n')


def record_raw(arguments):
    parser = raw_parser()
    boundary = arguments.index('--') if '--' in arguments else len(arguments)
    args = parser.parse_args([value for value in arguments[:boundary] if value != '--raw'] + arguments[boundary:])
    if args.command[:1] == ['--']:
        args.command = args.command[1:]
        if not args.command:
            parser.error('missing workload command after --')
    elif args.command:
        parser.error('put -- before the workload command')
    if args.function_graph and not args.graph:
        parser.error('--function-graph requires -g FUNC[,FUNC]')
    if not args.function_graph and (args.graph is not None or args.kernel_depth is not None):
        parser.error('-g and --kernel-depth require --function-graph')
    if args.graph and any(not re.fullmatch(r'[A-Za-z0-9_.$*?]+', name) for name in args.graph.split(',')):
        parser.error('invalid function graph root; use comma-separated function names or globs')
    if args.d is not None:
        if args.command:
            parser.error('use either -d or -- COMMAND, not both')
        try:
            duration = float(args.d)
        except ValueError:
            duration = 0
        if not re.fullmatch(r'(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)', args.d) or not math.isfinite(duration) or duration <= 0:
            parser.error('-d must be a positive number of seconds')
    output = Path(args.output).absolute()
    if args.open_kernelshark:
        forwarded = [value for value in arguments[:boundary] if value != '--open-kernelshark']
        return capture_and_open_kernelshark(forwarded + arguments[boundary:], output)
    recorder = shutil.which(args.trace_cmd_bin or 'trace-cmd')
    if recorder is None:
        raise OSError('trace-cmd not found; install it or select it with --trace-cmd-bin')
    if os.geteuid() != 0:
        raise OSError('raw capture requires root for tracefs')
    root = tracefs_root()
    if not (root / 'instances').is_dir():
        raise OSError('raw capture requires tracefs buffer instances; refusing to use the top-level buffer')
    if os.path.lexists(output):
        raise OSError('refusing to overwrite an existing capture: ' + str(output))
    instance = 'funcgraph-' + secrets.token_hex(8)
    instance_path = root / 'instances' / instance
    workload = args.command or ['sleep', args.d or '1']
    if shutil.which(workload[0]) is None:
        raise OSError(f'workload executable not found: {workload[0]}')
    try:
        with tempfile.TemporaryDirectory(prefix='.fgcapture-', dir=output.parent) as workspace:
            staged = Path(workspace) / 'trace.dat'
            with interruptible():
                instance_path.mkdir()
                try:
                    configure_raw(args, instance_path)
                    (instance_path / 'tracing_on').write_text('1\n')
                    try:
                        workload_status = run_record(workload)
                    finally:
                        (instance_path / 'tracing_on').write_text('0\n')
                    status = run_record([recorder, 'extract', '-B', instance, '-o', str(staged)])
                finally:
                    instance_path.rmdir()
            if status:
                raise OSError('trace-cmd exited with status {}'.format(status))
            if not staged.is_file() or staged.stat().st_size <= len(RAW_MAGIC):
                raise OSError('trace-cmd did not save a trace.dat container')
            with staged.open('rb') as data:
                if data.read(len(RAW_MAGIC)) != RAW_MAGIC:
                    raise OSError('trace-cmd output is not a trace.dat container')
            os.link(staged, output)
    except CaptureInterrupted:
        print('fgcapture: interrupted; raw output was not published', file=sys.stderr)
        raise
    print('fgcapture: generate HTML with: fgreport {}'.format(shlex.quote(str(output))), file=sys.stderr)
    if workload_status:
        print(f'fgcapture: workload exited with status {workload_status}; trace saved', file=sys.stderr)
    return 128 - workload_status if workload_status < 0 else workload_status


def main(argv=None):
    arguments = list(sys.argv[1:] if argv is None else argv)
    prefix = arguments[:arguments.index('--')] if '--' in arguments else arguments
    try:
        if '--raw' in prefix:
            try:
                return record_raw(arguments)
            except CaptureInterrupted as error:
                return 128 + error.signum
        if '--open-kernelshark' in prefix:
            raise OSError('--open-kernelshark requires --raw')
        if not any(value in prefix for value in ('--user', '--mixed', '--help', '-h')):
            return kernel_command(arguments)
        args = parser().parse_args(arguments)
        if args.command[:1] == ['--']:
            args.command = args.command[1:]
        if not args.command:
            raise OSError('user/mixed capture requires -- command [arguments...]')
        if args.user and (args.graph or args.notrace):
            raise OSError('-g/-n select kernel graphs; use --mixed')
        if args.user and args.event:
            raise OSError('--event requires kernel or mixed mode, not --user')
        tracer = uftrace_runtime.command(args.uftrace_bin)
        args.output = Path(args.output or ('mixed.data' if args.mixed else 'user.data')).absolute()
        if args.output.exists() or args.output.is_symlink():
            raise OSError('refusing to overwrite an existing capture: ' + str(args.output))
        evidence = args.output.with_name(args.output.name + '.fgcapture')
        if args.mixed and os.geteuid() != 0:
            raise OSError('mixed capture requires root for tracefs; user-only capture does not')
        tracefs = tracefs_root() if args.mixed else None
        events = resolve_events(tracefs, args.event) if args.mixed else []
        evidence.mkdir()
        session = TracefsSession(tracefs, evidence, events=events) if args.mixed else contextlib.nullcontext()
        with interruptible(), session as state:
            if state is not None:
                state.configure(args)
            invocation = build_command(args, tracer, tracefs)
            write_json(evidence / 'command.json', invocation)
            print('fgcapture: recording {} to {}'.format('user + kernel' if args.mixed else 'user', args.output), file=sys.stderr)
            result = run_record(invocation)
        if result:
            return result if result > 0 else 128 - result
        if args.mixed and (not (args.output / 'kernel_header').is_file() or
                           not (args.output / 'kernel-funcgraph.info').is_file() or
                           not (args.output / 'funcgraph-clock').is_file() or
                           not any(path.stat().st_size for path in args.output.glob('kernel-cpu*.dat'))):
            raise OSError('uftrace did not save kernel data; refusing to claim a mixed capture')
        print('fgcapture: generate HTML with: fgreport --uftrace {}'.format(shlex.quote(str(args.output))), file=sys.stderr)
        return 0
    except CaptureInterrupted as error:
        print('fgcapture: interrupted; partial recording retained', file=sys.stderr)
        return 128 + error.signum
    except (OSError, ValueError) as error:
        print('fgcapture: ' + str(error), file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
