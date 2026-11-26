"""Command line interface: argument parsing, toolchain discovery, pipeline."""

import os
import re
import shlex
import subprocess
import argparse
import sys
import time
from itertools import islice

from .constants import ERROR_CODE_MAP, PROJECT_DIR
import configparser

import lzma

from . import config, inputs, prefilter
from .model import FtraceLine
from .parser import parse_ftrace_file
from .modules import ModuleIndex
from .report import write_html
from .uftrace import UftraceInputError
from .util import SOURCE_BROWSERS, check_gawk_available, source_browser_url, verbose_print


LARGE_OFFLINE_TEXT_ROWS = 75_000


def build_compare_data(args, parsed_lines, timeline_json, vmlinux_path, module_dirs, module_index=None,
                       rettype_resolver=None):
    """Compare tab data: per-function statistics of --compare BASE vs. this trace."""
    from . import compare, timeline as tlmod
    t0 = time.time()
    base_lines, _ = inputs.read_lines([args.compare], raw_instance=args.raw_instance)
    pre = prefilter.Filter(pids=args.pid, comms=args.comm, cpus=args.cpu, time_range=args.time_range,
                           graph=args.graph, notrace=args.notrace)
    if pre.active():
        if isinstance(base_lines, inputs.UftraceInput):
            raise UftraceInputError('CLI pre-filters are not supported for uftrace; use the report filters')
        base_lines, _ = prefilter.apply(base_lines, pre)     # same filter on both sides
    resolver = rettype_resolver if rettype_resolver is not None else ReturnTypeResolver(
        vmlinux_path, module_dirs, args, module_index=module_index)
    if timeline_json is not None:
        cur = timeline_json
    else:
        cur = tlmod.build_timeline([l.raw_line for l in parsed_lines], rettype_resolver=resolver, errno_map=ERROR_CODE_MAP,
                                   overhead=parse_overhead(args.overhead)).to_data()
    data = compare.compare(cur, base_lines, rettype_resolver=resolver, overhead=parse_overhead(args.overhead), base_name=os.path.basename(args.compare),
                           cur_name=os.path.basename(input_name(args)))
    print(f"Compare: {len(data['rows'])} functions vs {args.compare}, {time.time() - t0:.2f}s")
    return data


def parse_overhead(text):
    if not text:
        return None
    try:
        parts = [int(float(x)) for x in text.split(',')]
    except ValueError:
        print(f"Error: --overhead expects CHILD_NS[,SELF_NS], got {text!r}", file=sys.stderr)
        sys.exit(1)
    return (parts[0], parts[1] if len(parts) > 1 else 0)


class ReturnTypeResolver:
    """Resolve each model's modules using BTF caches owned by this report only."""

    def __init__(self, vmlinux_path, module_dirs, args, module_index=None):
        from .btf import ReturnTypeLoader
        self.module_index = module_index if module_index is not None else ModuleIndex(module_dirs, args.verbose)
        self.loader = None if args.no_btf or not (vmlinux_path or args.btf) else ReturnTypeLoader(vmlinux_path, args.btf)
        self.verbose = args.verbose
        self._reported = set()

    def __call__(self, module_names):
        if self.loader is None:
            return None
        paths = []
        for name in sorted({name for name in module_names if name}):
            path = self.module_index.find(name)
            if path:
                paths.append(path)
        database = self.loader.build(paths)
        if database not in self._reported:
            self._reported.add(database)
            for error in database.errors:
                verbose_print(f"BTF: {error}", self.verbose)
            if len(database) == 0:
                print("Note: no BTF found (vmlinux lacks .BTF); error paths will be unverified", file=sys.stderr)
            else:
                verbose_print(f"BTF: {len(database)} function return types from {database.sources}", self.verbose)
        return database if len(database) else None


def load_rettypes(parsed_lines, vmlinux_path, module_dirs, args, module_index=None):
    """Compatibility helper; standalone calls never share a process-global database."""
    resolver = ReturnTypeResolver(vmlinux_path, module_dirs, args, module_index=module_index)
    return resolver(line.get('module_name') for line in parsed_lines)


def build_timeline_data(lines, vmlinux_path, module_dirs, args, structured_data=None, module_index=None,
                        rettype_resolver=None, wait_focus=None):
    """Build the Timeline tab data set. Returns a JSON-serializable dict or None on failure."""
    from . import timeline as tlmod
    t0 = time.time()
    if structured_data is None:
        resolver = rettype_resolver if rettype_resolver is not None else ReturnTypeResolver(
            vmlinux_path, module_dirs, args, module_index=module_index)
        builder = tlmod.build_timeline(lines, rettype_resolver=resolver, errno_map=ERROR_CODE_MAP, verbose=args.verbose,
                                       overhead=parse_overhead(args.overhead), wait_focus=wait_focus)
        data = builder.to_data()
    else:
        data = structured_data
    if args.tail_calls:
        from . import tailcalls
        data['tail_calls'] = tailcalls.analyze(data, vmlinux_path)
        evidence = data['tail_calls']
        supported = sum(pair['status'] == 'supported' for pair in evidence['pairs'].values())
        print(f"Tail jumps: {supported}/{len(evidence['pairs'])} unique caller-mismatch relationships supported by supplied binary")
        if evidence['status'] == 'unavailable':
            print('Note: tail-jump analysis unavailable: ' + evidence['reason'], file=sys.stderr)
    st = data['stats']
    if data.get('kvm'):
        kvm = data['kvm']
        closed = sum(not record[7] for record in kvm['intervals'])
        print(f"KVM: {len(kvm['events'])} events, {closed} closed boundary windows, "
              f"{len(kvm['intervals']) - closed} open ends, {len(kvm['issues'])} boundary gaps")
    print(f"Timeline: {st['slices']} slices, {st['tasks']} tasks, mode={data['mode']}, "
          f"{sum(1 for c in data['chains'] if not c[6])} error chains (+{sum(c[6] for c in data['chains'])} minor), {st['offcpu']} off-CPU, {time.time() - t0:.2f}s")
    if data['n'] == 0:
        timed_events = data['mode'] in ('abs', 'rel') and (
            any(data.get(name) for name in ('offcpu', 'wakeups', 'resched', 'irqoff', 'sections')) or
            data.get('uftrace', {}).get('lifecycle') or
            data.get('kvm', {}).get('events') or
            data['caps'].get('sched_events') and any(task['runs'] for task in data['tasks']))
        if not timed_events:
            print("Note: no function calls or timed scheduling/lifecycle events found; timeline tab omitted", file=sys.stderr)
            return None
        scope = 'KVM / scheduling / lifecycle' if data.get('kvm') else 'scheduling/lifecycle'
        print(f"Note: no function calls found; timeline shows {scope} observations only", file=sys.stderr)
    return data


def build_parser():
    """Command line options."""
    parser = argparse.ArgumentParser(description='Convert ftrace or uftrace output to interactive HTML')
    parser.add_argument('ftrace_file', nargs='*',
                        help="ftrace output file(s); '-' reads stdin, .gz/.xz/.bz2 are decompressed, "
                             'several files are merged by timestamp')
    parser.add_argument('--input-format', choices=('auto', 'text', 'raw', 'uftrace'), default='auto',
                        help='Primary input format: auto-detect ftrace text, trace-cmd trace.dat or uftrace JSONL')
    parser.add_argument('--uftrace', metavar='DIR', help='Read a recording directory using patched uftrace dump --fgraph')
    parser.add_argument('--uftrace-bin', metavar='PATH',
                        help='Override patched uftrace (default: bundled executable, then uftrace on PATH)')
    parser.add_argument('--user-src', metavar='DIR', help='Embed recorded user source from this local source root')
    parser.add_argument('--raw-instance', metavar='NAME',
                        help='Select this named trace-cmd buffer instead of the top-level buffer (also for --compare)')
    parser.add_argument('--config', metavar='FILE',
                        help='INI file with option defaults (default: ./funcgraph.ini or ~/.config/funcgraph/config.ini)')
    parser.add_argument('--preset', metavar='NAME', help='use the [preset NAME] section of the config file')
    parser.add_argument('--no-config', action='store_true', help='ignore config files')
    parser.add_argument('--vmlinux', help='Path to vmlinux (for source locations, links and BTF). Optional: without it '
                        'the report has no source information but the trace views, timeline and analyses work')
    parser.add_argument('--kernel-src', type=str,
                        help='Path to kernel source root')
    parser.add_argument('--module-dirs', nargs='*', default=[],
                        help='Directories to search for kernel modules')
    parser.add_argument('--module-srcs', nargs='*', default=[],
                        help='Module source code root directories (can specify multiple paths)')
    parser.add_argument('--source-browser', choices=tuple(SOURCE_BROWSERS),
                        help='Online kernel source browser (default: github, torvalds/linux); '
                             'overrides a base-url inherited from config')
    parser.add_argument('--source-browser-rev', metavar='REV',
                        help='Online source tag/branch/commit (default: master for github, latest for elixir); '
                             'independent of --source-rev, which controls embedded source')
    parser.add_argument('--base-url', help='Custom base URL for source code links; overrides built-in browser settings')
    parser.add_argument('--module-url', action='append', help='Module URL mapping (can be specified multiple times, format: url:mod1,mod2)')
    parser.add_argument('--output', default='ftrace_viz.html', help='Output HTML file path (single/single-windowed) or dedicated report directory (sidecar/auto)')
    parser.add_argument('--initial-timeline-range', metavar='START:END|fit',
                        help='Open Timeline fitted to absolute timestamps (e.g. 1200ns:2600ns) or all calls; keeps all events')
    parser.add_argument('--initial-timeline-color', choices=('context', 'function', 'cpu'),
                        help='Open Timeline using this slice coloring; does not filter data')
    parser.add_argument('--initial-timeline-cpu', type=int, metavar='N',
                        help='Initially display calls entered and waits started on CPU N; keep other events in the report')
    parser.add_argument('--initial-timeline-depth', type=int, metavar='N',
                        help='Initially show recorded call depths through N (inclusive); keep all calls and waits')
    raw_selection = parser.add_mutually_exclusive_group()
    raw_selection.add_argument('--initial-raw-call', metavar='CPU:OFFSET',
                               help='Select a trace-cmd call by its raw record identity on opening Timeline (KernelShark handoff)')
    raw_selection.add_argument('--initial-raw-wait', metavar='OUT,IN,WAKE,PHASE',
                               help='Open an exact trace-cmd wait. OUT, IN, WAKE are CPU:OFFSET (WAKE may be -); '
                                    'PHASE is off-cpu or runnable (KernelShark handoff)')
    parser.add_argument('--report-mode', choices=('single', 'single-windowed', 'sidecar', 'auto'),
                        help=f'default: offline HTML, gzip-windowed with Timeline and {LARGE_OFFLINE_TEXT_ROWS:,}+ Text rows; '
                             'single: always render full Text; single-windowed: offline HTML with on-demand Text; '
                             'sidecar: HTTP directory; auto: choose by --sidecar-threshold; only single works without --timeline')
    parser.add_argument('--windowed-compression', choices=('none', 'gzip'),
                        help='compress embedded Text and sources in single-windowed reports (gzip requires browser DecompressionStream); '
                             f'default: gzip at {LARGE_OFFLINE_TEXT_ROWS:,}+ Text rows, none below')
    parser.add_argument('--sidecar-threshold', type=int, metavar='BYTES',
                        help='Required for auto mode: switch only when complete uncompressed UTF-8 HTML exceeds this nonnegative byte count (no default)')
    parser.add_argument('--auto-search', action='store_true',
                        help='Automatically search common module directories')
    parser.add_argument('--verbose', action='store_true',
                        help='Enable verbose output for debugging')
    parser.add_argument('--fast', action='store_true',
                        help='Use fastfaddr2line.py for vmlinux processing')
    parser.add_argument('--use-external', action='store_true',
                        help='Force using external faddr2line')
    parser.add_argument('--highlight-code', action='store_true',
                        help='Enable syntax highlighting for C source code (requires Pygments)')
    parser.add_argument('--path-prefix', nargs='*', default=[],
                        help='Alternative path prefixes to strip from file paths (can specify multiple paths)')
    parser.add_argument('--filter', action='store_true',
                        help='Enable filter box in HTML for CPU/PID/Comm filtering')
    parser.add_argument('--func-links', action='store_true',
                        help='Enable source links for function names (adds some overhead)')
    parser.add_argument('--entry-offset', type=int, default=0,
                        help='Offset to add to function entry addresses (for -fpatchable-function-entry)')
    parser.add_argument('--enable-fold', action='store_true',
                        help='Enable function call folding (adds some overhead)')
    flt = parser.add_argument_group('pre-filter (applied before conversion; keeps whole call trees)')
    def csv(conv):
        def f(text):
            try:
                return [conv(x) for x in text.split(',') if x]
            except ValueError:
                raise argparse.ArgumentTypeError(f'bad list {text!r}')
        return f
    flt.add_argument('--pid', type=csv(int), metavar='PID[,PID]', help='keep only these tasks')
    flt.add_argument('--comm', type=csv(str), metavar='RE[,RE]', help='keep tasks whose comm matches')
    flt.add_argument('--cpu', type=csv(int), metavar='N[,N]', help='keep only these CPUs')
    flt.add_argument('--time-range', metavar='START:END',
                     help='keep calls starting in this window; absolute seconds, or +offset from the first '
                          'timestamp with units, e.g. +2ms:+5ms')
    flt.add_argument('--graph', type=csv(str), metavar='RE[,RE]', help='keep only the call trees of matching functions')
    flt.add_argument('--notrace', type=csv(str), metavar='RE[,RE]', help='drop the call trees of matching functions')
    parser.add_argument('--overhead', metavar='CHILD_NS[,SELF_NS]',
                        help='tracing overhead per traced child call (and per call) to offer corrected durations; '
                             "default: read from a '# fgcapture: overhead' header (fgcapture.sh --calibrate)")
    src = parser.add_argument_group('source code for the source blocks (default: the local tree faddr2line reads)')
    src.add_argument('--source-url', metavar='TEMPLATE',
                     help="fetch files from a URL with {path} and optional {rev}, e.g. "
                          "'https://raw.githubusercontent.com/torvalds/linux/{rev}/{path}'")
    src.add_argument('--source-rev', metavar='REV',
                     help='revision for {rev}; without --source-url: read files with `git show REV:path` from --kernel-src')
    src.add_argument('--source-cache', metavar='DIR', help='cache for fetched files (default ~/.cache/funcgraph/src)')
    parser.add_argument('--export', metavar='FILE',
                        help='also write the analysis results: FILE.json (functions, errors, critical sections, '
                             'scheduling latency, atomic sleeps, off-CPU) or FILE.csv (per-function statistics)')
    parser.add_argument('--compare', metavar='BASE_TRACE',
                        help='Add a Compare tab: per-function calls/self/inclusive time vs. this base trace')
    text_view = parser.add_mutually_exclusive_group()
    text_view.add_argument('--no-text-view', action='store_true',
                        help='Only build the Timeline/Compare tabs (no per-line text view; '
                             'skip address resolution unless --keep-source is used); '
                             'for traces too large for the text view (more than ~100k lines)')
    text_view.add_argument('--text-view', action='store_true',
                           help='Keep Text even when the configuration or preset disables it')
    parser.add_argument('--keep-source', action='store_true',
                        help='With --timeline --no-text-view, retain resolved source blocks and inline frames '
                             'without per-line Text DOM; adds normal source-resolution generation cost')
    parser.add_argument('--timeline', action='store_true',
                        help='Add a Timeline tab: per-task flame chart over time with context/error-path coloring')
    parser.add_argument('--tail-calls', action='store_true',
                        help='With --timeline and --vmlinux, inspect caller/parent mismatches for static tail-jump evidence '
                             '(ELF64 x86-64/arm64; needs pyelftools and objdump; adds generation work)')
    parser.add_argument('--btf', nargs='*', default=None, metavar='FILE',
                        help='BTF sources for return-type checks (raw /sys/kernel/btf/* copies or ELF files). '
                             'Default: the .BTF section of --vmlinux and of resolved modules')
    parser.add_argument('--no-btf', action='store_true',
                        help='Do not use BTF; error paths are guessed from return values only')
    return parser


def parse_initial_range(spec):
    if spec == 'fit':
        return ()
    start, end, relative_start, relative_end = prefilter.parse_range(spec)
    if start is None or end is None or relative_start or relative_end or start > end:
        raise ValueError('expected two ordered absolute timestamps, or fit')
    return start, end


def is_raw_identity(value):
    match = re.fullmatch(r'([0-9]{1,10}):([0-9]{1,20})', value)
    return bool(match and int(match[1]) < 2**31 and int(match[2]) < 2**64)


def parse_raw_wait(value):
    parts = value.split(',')
    if len(parts) != 4:
        return None
    out, resume, wake, phase = parts
    if (not is_raw_identity(out) or not is_raw_identity(resume) or not (wake == '-' or is_raw_identity(wake)) or
            phase not in ('off-cpu', 'runnable') or (wake == '-' and phase == 'runnable')):
        return None
    return out, resume, wake, phase


def validate_args(args):
    """Check paths/URLs; exits on fatal errors, warns otherwise."""
    if bool(args.uftrace) == bool(args.ftrace_file):
        print('Error: supply trace file(s) or --uftrace DIR, not both', file=sys.stderr)
        sys.exit(1)
    if args.uftrace and (not os.path.isdir(args.uftrace) or args.input_format not in ('auto', 'uftrace')):
        print('Error: --uftrace needs an existing recording directory and auto or uftrace input format', file=sys.stderr)
        sys.exit(1)
    if args.initial_raw_call is not None or args.initial_raw_wait is not None:
        if args.initial_raw_wait is not None:
            args.initial_raw_wait = parse_raw_wait(args.initial_raw_wait)
            option, syntax = '--initial-raw-wait', 'OUT,IN,WAKE,PHASE (see --help)'
            valid = args.initial_raw_wait is not None
        else:
            option, syntax = '--initial-raw-call', 'CPU:OFFSET'
            valid = is_raw_identity(args.initial_raw_call)
        if not valid or not args.timeline or len(args.ftrace_file) != 1 or args.input_format not in ('auto', 'raw'):
            print(f'Error: {option} needs {syntax}, --timeline and one trace-cmd container', file=sys.stderr)
            sys.exit(1)
    if args.user_src and not os.path.isdir(args.user_src):
        print('Error: --user-src needs an existing source directory', file=sys.stderr)
        sys.exit(1)
    if args.report_mode not in (None, 'single', 'single-windowed', 'sidecar', 'auto'):
        print('Error: report mode must be single, single-windowed, sidecar or auto', file=sys.stderr)
        sys.exit(1)
    if args.report_mode not in (None, 'single') and not args.timeline:
        print(f'Error: --report-mode {args.report_mode} requires --timeline', file=sys.stderr)
        sys.exit(1)
    if args.report_mode == 'single-windowed' and args.no_text_view:
        print('Error: --report-mode single-windowed requires a Text view', file=sys.stderr)
        sys.exit(1)
    if args.windowed_compression not in (None, 'none', 'gzip') or args.windowed_compression == 'gzip' and args.report_mode != 'single-windowed':
        print('Error: --windowed-compression must be none, or gzip with --report-mode single-windowed', file=sys.stderr)
        sys.exit(1)
    if args.sidecar_threshold is not None and args.sidecar_threshold < 0:
        print('Error: --sidecar-threshold must be a nonnegative byte count', file=sys.stderr)
        sys.exit(1)
    if args.report_mode == 'auto' and args.sidecar_threshold is None:
        print('Error: --report-mode auto requires --sidecar-threshold BYTES', file=sys.stderr)
        sys.exit(1)
    if args.tail_calls and not (args.timeline and args.vmlinux):
        print('Error: --tail-calls needs --timeline and --vmlinux', file=sys.stderr)
        sys.exit(1)
    if args.keep_source and not (args.timeline and args.no_text_view):
        print('Error: --keep-source needs --timeline and --no-text-view', file=sys.stderr)
        sys.exit(1)
    if args.initial_timeline_color is not None and not args.timeline:
        print('Error: --initial-timeline-color requires --timeline', file=sys.stderr)
        sys.exit(1)
    if args.initial_timeline_cpu is not None and (not args.timeline or not 0 <= args.initial_timeline_cpu < 2**31):
        print('Error: --initial-timeline-cpu requires --timeline and a nonnegative CPU number', file=sys.stderr)
        sys.exit(1)
    if args.initial_timeline_depth is not None and (not args.timeline or not 0 <= args.initial_timeline_depth < 2**31):
        print('Error: --initial-timeline-depth requires --timeline and a nonnegative recorded depth', file=sys.stderr)
        sys.exit(1)
    if args.initial_timeline_range is not None:
        try:
            if not args.timeline:
                raise ValueError('requires --timeline')
            parse_initial_range(args.initial_timeline_range)
        except ValueError as error:
            print(f'Error: --initial-timeline-range: {error}', file=sys.stderr)
            sys.exit(1)
    if args.time_range:
        try:
            prefilter.parse_range(args.time_range)
        except ValueError as e:
            print(f"Error: --time-range: {e}", file=sys.stderr)
            sys.exit(1)
    # 参数健壮性检查
    # 检查ftrace文件是否存在
    if args.compare and not os.path.isfile(args.compare):
        print(f"Error: --compare file '{args.compare}' does not exist", file=sys.stderr)
        sys.exit(1)
    for p in args.ftrace_file:
        if p == '-':
            continue
        if not os.path.exists(p):
            print(f"Error: ftrace file '{p}' does not exist", file=sys.stderr)
            sys.exit(1)
        if not os.path.isfile(p):
            print(f"Error: '{p}' is not a regular file", file=sys.stderr)
            sys.exit(1)
    if args.ftrace_file.count('-') > 1:
        print("Error: '-' (stdin) can be given only once", file=sys.stderr)
        sys.exit(1)

    if args.vmlinux and not os.path.exists(args.vmlinux):
        print(f"Error: vmlinux file '{args.vmlinux}' does not exist", file=sys.stderr)
        sys.exit(1)

    if args.vmlinux and not os.path.isfile(args.vmlinux):
        print(f"Error: '{args.vmlinux}' is not a regular file", file=sys.stderr)
        sys.exit(1)

    # 检查kernel-src路径（如果提供）
    if args.kernel_src:
        if not os.path.exists(args.kernel_src):
            print(f"Error: kernel source directory '{args.kernel_src}' does not exist", file=sys.stderr)
            sys.exit(1)
        if not os.path.isdir(args.kernel_src):
            print(f"Error: '{args.kernel_src}' is not a directory", file=sys.stderr)
            sys.exit(1)

    # 检查module-dirs路径
    for module_dir in args.module_dirs:
        if not os.path.exists(module_dir):
            print(f"Warning: module directory '{module_dir}' does not exist", file=sys.stderr)
        elif not os.path.isdir(module_dir):
            print(f"Warning: '{module_dir}' is not a directory", file=sys.stderr)

    # 检查module-srcs路径
    for module_src in args.module_srcs:
        if not os.path.exists(module_src):
            print(f"Warning: module source directory '{module_src}' does not exist", file=sys.stderr)
        elif not os.path.isdir(module_src):
            print(f"Warning: '{module_src}' is not a directory", file=sys.stderr)

    # 检查URL格式（如果提供）
    if args.base_url:
        if not args.base_url.startswith(('http://', 'https://')):
            print(f"Warning: base-url '{args.base_url}' does not start with http:// or https://", file=sys.stderr)

    if args.module_url:
        # 检查module_url格式（支持多个--module-url参数）
        for module_url_str in args.module_url:
            # 使用与parse_module_url相同的逻辑来验证
            # 首先检查是否有冒号
            if ':' not in module_url_str:
                # 没有冒号，只有URL
                if not module_url_str.startswith(('http://', 'https://')):
                    print(f"Warning: module-url '{module_url_str}' does not start with http:// or https://", file=sys.stderr)
                continue

            # 有冒号，需要解析
            # 使用与parse_module_url相同的正则表达式
            url_pattern = r'https?://[^:,]+(?=:[^,]*,|$)'
            urls = re.findall(url_pattern, module_url_str)

            if not urls:
                # 尝试更宽松的模式
                url_pattern = r'https?://[^:,]+'
                urls = re.findall(url_pattern, module_url_str)

            for url in urls:
                url = url.strip()
                # 检查URL格式
                if not url.startswith(('http://', 'https://')):
                    print(f"Warning: URL '{url}' in module-url does not start with http:// or https://", file=sys.stderr)

    # 检查输出目录是否可写
    output_dir = os.path.dirname(args.output) or '.'
    if not os.path.exists(output_dir):
        print(f"Error: output directory '{output_dir}' does not exist", file=sys.stderr)
        sys.exit(1)
    if not os.access(output_dir, os.W_OK):
        print(f"Error: output directory '{output_dir}' is not writable", file=sys.stderr)
        sys.exit(1)

    # 检查fast和use-external互斥
    if args.fast and args.use_external:
        print("Warning: --fast and --use-external are both specified, --use-external will be ignored", file=sys.stderr)


def collect_module_dirs(args):
    """--module-dirs plus common system locations with --auto-search."""
    # 自动添加常见模块目录
    module_dirs = args.module_dirs.copy()
    if args.auto_search:
        try:
            uname_output = subprocess.check_output(['uname', '-r']).decode().strip()
            verbose_print(f"Detected kernel version: {uname_output}", args.verbose)
        except Exception as e:
            verbose_print(f"Failed to detect kernel version: {str(e)}", args.verbose)
            uname_output = ""
        
        common_dirs = [
            '/lib/modules',
            '/usr/lib/modules',
            f'/lib/modules/{uname_output}/kernel',
            f'/lib/modules/{uname_output}/extra',
            f'/lib/modules/{uname_output}/updates',
        ]
        module_dirs.extend(common_dirs)
        verbose_print(f"Added {len(common_dirs)} common module directories", args.verbose)
    return module_dirs


def find_faddr2line(args):
    """Locate faddr2line: kernel scripts/, then PATH, then bundled fastfaddr2line.py (--fast).

    Returns (faddr2line_path, cross_compile, llvm, util_prefix, util_suffix).
    """
    # 处理工具链前缀（CROSS_COMPILE 和 LLVM）
    # 借鉴内核 faddr2line 的逻辑
    # 注意：faddr2line 只存在于内核源码的 scripts 目录下，LLVM 没有这个工具
    faddr2line_path = None
    util_suffix = ""
    util_prefix = ""

    # 从环境变量读取
    cross_compile = os.environ.get('CROSS_COMPILE', '')
    llvm = os.environ.get('LLVM', '')

    if llvm == "":
        util_prefix = cross_compile
    else:
        util_prefix = "llvm-"

        if llvm.endswith("/"):
            util_prefix = llvm + util_prefix
        elif llvm.startswith("-"):
            util_suffix = llvm

    # faddr2line 只存在于内核源码中，不使用工具链前缀
    # 但我们需要记录这些信息，因为后续可能需要调用其他工具（如 readelf、addr2line）

    # 1. 尝试在 kernel source 中查找原生 faddr2line
    if args.kernel_src:
        potential_path = os.path.join(args.kernel_src, 'scripts', 'faddr2line')
        if os.path.isfile(potential_path):
            faddr2line_path = potential_path
            verbose_print(f"Found faddr2line in kernel source: {potential_path}", args.verbose)

    # 2. 尝试在 PATH 中查找原生 faddr2line
    if not faddr2line_path:
        try:
            result = subprocess.run(['which', 'faddr2line'], capture_output=True, text=True, check=True)
            faddr2line_path = result.stdout.strip()
            verbose_print(f"Found faddr2line in PATH: {faddr2line_path}", args.verbose)
        except Exception:
            pass

    # 3. 如果还是找不到，检查是否使用 fast 模式
    if not faddr2line_path:
        if args.fast:
            # fast 模式下，使用 fastfaddr2line.py
            script_dir = PROJECT_DIR
            fast_faddr2line_path = os.path.join(script_dir, 'fastfaddr2line.py')
            if os.path.exists(fast_faddr2line_path):
                faddr2line_path = fast_faddr2line_path
                verbose_print(f"Using fastfaddr2line.py at {fast_faddr2line_path}", args.verbose)
            else:
                print(f"Error: Cannot locate fastfaddr2line.py at {fast_faddr2line_path}", file=sys.stderr)
                sys.exit(1)
        else:
            print("Error: Cannot locate faddr2line tool (only available in kernel source scripts/)", file=sys.stderr)
            sys.exit(1)
    return faddr2line_path, cross_compile, llvm, util_prefix, util_suffix


def input_name(args):
    if args.uftrace:
        return os.path.normpath(args.uftrace)
    names = ['stdin' if p == '-' else p for p in args.ftrace_file]
    return names[0] if len(names) == 1 else names[0] + f' (+{len(names) - 1})'


def parse_args(argv=None):
    parser = build_parser()
    pre, _ = parser.parse_known_args(argv)
    if not pre.no_config:
        try:
            path = config.find_config(pre.config)
            if path:
                values, used = config.load(path, pre.preset)
                if pre.text_view:
                    values = {key: value for key, value in values.items()
                              if key.strip().lower().replace('_', '-') not in ('no-text-view', 'keep-source')}
                if pre.source_browser is not None and pre.base_url is None:
                    values = {key: value for key, value in values.items()
                              if key.strip().lower().replace('_', '-') != 'base-url'}
                config.apply(parser, values, path)
                if pre.verbose:
                    print(f"[INFO] config {path}: {', '.join(used)}", file=sys.stderr)
            elif pre.preset:
                raise config.ConfigError('--preset given but no config file found')
        except (config.ConfigError, OSError, configparser.Error) as e:
            print(f"Error: {e}", file=sys.stderr)
            sys.exit(1)
    args = parser.parse_args(argv)
    try:
        browser_url = source_browser_url(args.source_browser or 'github', args.source_browser_rev)
    except ValueError as error:
        parser.error(str(error))
    if args.base_url is None:
        args.source_browser = args.source_browser or 'github'
        args.base_url = browser_url
    return args


def resolve_offline_mode(args, text_rows, has_timeline):
    large_text = has_timeline and not args.no_text_view and text_rows >= LARGE_OFFLINE_TEXT_ROWS
    automatic = args.report_mode is None and large_text
    args.report_mode = args.report_mode or ('single-windowed' if automatic else 'single')
    auto_compress = args.report_mode == 'single-windowed' and large_text and args.windowed_compression is None
    args.windowed_compression = args.windowed_compression or ('gzip' if auto_compress else 'none')
    if automatic or auto_compress:
        print(f'Large offline report: single-windowed ({args.windowed_compression}; {text_rows:,} Text rows). '
              'Use --windowed-compression none for browsers without gzip support.', file=sys.stderr)


def main():
    args = parse_args()
    validate_args(args)
    show_progress = os.environ.get('FG_REPORT_PROGRESS') == '1'

    def progress(step):
        if show_progress:
            print(f'funcgraph-progress:{step}', file=sys.stderr, flush=True)

    # 检查gawk可用性并决定是否使用--list选项
    gawk_available = check_gawk_available()
    use_list = args.fast or gawk_available
    
    if args.verbose:
        print("[INFO] Verbose mode enabled", file=sys.stderr)
        print(f"[INFO] gawk available: {gawk_available}", file=sys.stderr)
        print(f"[INFO] Using faddr2line --list option: {use_list}", file=sys.stderr)
        print(f"[INFO] Using fast mode: {args.fast}", file=sys.stderr)

    module_dirs = collect_module_dirs(args)
    module_index = ModuleIndex(module_dirs, args.verbose)
    if args.vmlinux:
        faddr2line_path, cross_compile, llvm, util_prefix, util_suffix = find_faddr2line(args)
        faddr2line_path = os.path.abspath(faddr2line_path)
        vmlinux_path = os.path.abspath(args.vmlinux)
    else:
        faddr2line_path = vmlinux_path = None
        cross_compile, llvm, util_prefix, util_suffix = os.environ.get('CROSS_COMPILE', ''), os.environ.get('LLVM', ''), '', ''
        print("Note: no --vmlinux given: kernel source resolution and vmlinux BTF are skipped")

    rettype_resolver = ReturnTypeResolver(vmlinux_path, module_dirs, args, module_index=module_index)

    # 处理内核源码路径（单个）
    kernel_src_abs = os.path.abspath(args.kernel_src) if args.kernel_src else None

    # 处理多个path_prefix路径（保持原样，不转换为绝对路径）
    path_prefix = args.path_prefix if args.path_prefix else []

    # 处理多个module_srcs路径
    module_srcs_abs = []
    if args.module_srcs:
        for src in args.module_srcs:
            module_srcs_abs.append(os.path.abspath(src))

    # 显示工具链信息
    if args.verbose:
        if cross_compile:
            print(f"[INFO] CROSS_COMPILE: {cross_compile}", file=sys.stderr)
        if llvm:
            print(f"[INFO] LLVM: {llvm}", file=sys.stderr)
        if util_prefix or util_suffix:
            print(f"[INFO] Tool chain prefix/suffix: {util_prefix}*{util_suffix}", file=sys.stderr)
            print("[INFO] Note: faddr2line only exists in kernel source, not affected by toolchain", file=sys.stderr)
        print(f"[INFO] Using faddr2line: {faddr2line_path}", file=sys.stderr)
        print(f"[INFO] Using vmlinux: {vmlinux_path}", file=sys.stderr)
        if kernel_src_abs:
            print(f"[INFO] Using kernel source: {kernel_src_abs}", file=sys.stderr)
        if path_prefix:
            print(f"[INFO] Using path prefix paths: {path_prefix}", file=sys.stderr)
        if module_srcs_abs:
            print(f"[INFO] Using module source paths: {module_srcs_abs}", file=sys.stderr)
    
    # 解析ftrace文件
    start_time = time.time()
    pre = prefilter.Filter(pids=args.pid, comms=args.comm, cpus=args.cpu, time_range=args.time_range,
                           graph=args.graph, notrace=args.notrace)
    raw_pids = (pre.raw_pid_selection(inputs.raw.FOCUS_MARKER, select_wait=args.initial_raw_wait is not None)
                if len(args.ftrace_file) == 1 else None)
    progress('read')
    try:
        if args.uftrace:
            raw_lines, note = inputs.read_uftrace_directory(args.uftrace, args.uftrace_bin), None
        else:
            raw_focus = args.initial_raw_wait[:3] if args.initial_raw_wait else args.initial_raw_call
            raw_lines, note = inputs.read_lines(args.ftrace_file, args.input_format, args.raw_instance, raw_focus,
                                                raw_project=raw_pids)
    except (OSError, EOFError, lzma.LZMAError, inputs.raw.RawInputError, UftraceInputError, UnicodeError) as e:
        print(f"Error: cannot read trace input: {e}", file=sys.stderr)
        sys.exit(1)
    if note:
        print(f"Input: {note}")
    progress('parse')
    structured_data = None
    timeline_lines = None
    report_headers = None
    focus_line = None
    wait_focus = None
    if isinstance(raw_lines, inputs.UftraceInput):
        if pre.active():
            print('Error: CLI pre-filters are not supported for uftrace; use the report filters', file=sys.stderr)
            sys.exit(1)
        try:
            builder = raw_lines.build(enable_fold=args.enable_fold, verbose=args.verbose, errno_map=ERROR_CODE_MAP,
                                      include_text=not args.no_text_view or args.keep_source,
                                      rettype_resolver=rettype_resolver,
                                      overhead=parse_overhead(args.overhead))
        except UftraceInputError as error:
            print(f'Error: cannot decode uftrace input: {error}', file=sys.stderr)
            sys.exit(1)
        parsed_lines = builder.parsed
        structured_data = builder.to_data()
        if builder.mixed and not builder.aligned:
            print('Warning: uftrace clocks are not verified as shared; showing unjoined address spaces', file=sys.stderr)
        del builder, raw_lines
    else:
        focus_record = None
        wait_records = None
        if args.initial_raw_wait is not None:
            wait_records = (raw_pids.wait_records if raw_pids is not None
                            else inputs.raw.extract_wait_records(raw_lines))
        if args.initial_raw_call is not None:
            markers = [index for index, line in enumerate(raw_lines) if line == inputs.raw.FOCUS_MARKER]
            if len(markers) == 1 and markers[0] + 1 < len(raw_lines):
                focus_record = raw_lines[markers[0] + 1]
            for index in reversed(markers):
                del raw_lines[index]
        if pre.active():
            st = raw_pids.stats if raw_pids else None
            if st is None:
                raw_lines, st = prefilter.apply(raw_lines, pre, wake_context=wait_records[3] if wait_records else None)
            print(f"Pre-filter ({pre.describe()}): kept {st['out']} of {st['in']} lines")
            if not any(line and not line.startswith('#') for line in raw_lines):
                print("Warning: the pre-filter kept no trace lines (check --pid/--comm/--graph/--time-range)", file=sys.stderr)
        if focus_record is not None:
            focus_line = next((number for number, line in enumerate(raw_lines, 1) if line is focus_record), None)
        if wait_records:
            required = wait_records[:3] if args.initial_raw_wait[2] == '-' else wait_records
            if all(record is not None for record in required):
                record_ids = set(map(id, required))
                lines_by_id = {id(line): number for number, line in enumerate(raw_lines, 1) if id(line) in record_ids}
                if len(lines_by_id) == len(required):
                    wait_focus = tuple(lines_by_id[id(record)] for record in required)
        if args.timeline and args.no_text_view and not (args.keep_source or args.compare or args.export):
            parsed_lines = []
            timeline_lines = raw_lines
            headers = islice((line for line in raw_lines if line.startswith('#')), 200)
            report_headers = [FtraceLine(raw_line=line) for line in headers]
        else:
            parsed_lines = parse_ftrace_file(input_name(args), args.verbose, args.enable_fold, lines=raw_lines)
        del raw_lines
    line_count = len(timeline_lines) if timeline_lines is not None else len(parsed_lines)
    parse_time = time.time() - start_time
    verbose_print(f"File parsing completed in {parse_time:.2f} seconds", args.verbose)

    if not vmlinux_path:
        for l in parsed_lines:       # nothing to resolve: no source blocks
            l.expandable = False

    # 构建时间轴数据（可选）
    timeline_json = None
    missing_selection = None
    if args.timeline:
        progress('timeline')
        if timeline_lines is None and structured_data is None:
            timeline_lines = [line.raw_line for line in parsed_lines]
        timeline_json = build_timeline_data(timeline_lines, vmlinux_path, module_dirs, args, structured_data,
                                            module_index=module_index, rettype_resolver=rettype_resolver, wait_focus=wait_focus)
        del timeline_lines
        if args.initial_raw_call is not None:
            selected = -1
            if timeline_json is not None:
                indices = [index for index, number in enumerate(timeline_json['cols']['line']) if number == focus_line]
                selected = indices[0] if len(indices) == 1 else -1
                timeline_json['initial_call'] = selected
            if selected < 0:
                missing_selection = 'call'
                print('Warning: the selected raw call is not present in the report', file=sys.stderr)
        if args.initial_raw_wait is not None:
            wait = timeline_json.pop('initial_wait_index', -1) if timeline_json is not None else -1
            if timeline_json is not None:
                timeline_json['initial_wait'] = [wait, args.initial_raw_wait[3]]
            if wait < 0:
                missing_selection = 'wait'
                print('Warning: the selected raw wait is not present in the report', file=sys.stderr)
        if timeline_json is not None and args.initial_timeline_range is not None:
            initial_range = parse_initial_range(args.initial_timeline_range)
            if initial_range and (timeline_json['mode'] != 'abs' or not timeline_json.get('uftrace', {}).get('aligned', True)):
                print('Warning: initial Timeline range requires a shared absolute trace clock', file=sys.stderr)
                initial_range = ()
            timeline_json['initial_range'] = [time - timeline_json['t0'] for time in initial_range]
        if timeline_json is not None and args.initial_timeline_color is not None:
            timeline_json['initial_color'] = args.initial_timeline_color
        if timeline_json is not None and args.initial_timeline_cpu is not None:
            timeline_json['initial_cpu'] = args.initial_timeline_cpu
        if timeline_json is not None and args.initial_timeline_depth is not None:
            timeline_json['initial_depth'] = args.initial_timeline_depth

    if args.export:
        from . import export, timeline as tlmod
        data = timeline_json or structured_data or tlmod.build_timeline([l.raw_line for l in parsed_lines],
                                                     rettype_resolver=rettype_resolver,
                                                     errno_map=ERROR_CODE_MAP,
                                                     overhead=parse_overhead(args.overhead)).to_data()
        ex = export.write(args.export, data, ERROR_CODE_MAP, input_name(args))
        print(f"Export: {args.export} ({len(ex['functions'])} functions, {len(ex['errors'])} error chains, "
              f"{len(ex['sections'])} critical sections)")

    compare_json = None
    if args.compare:
        try:
            compare_json = build_compare_data(args, parsed_lines, timeline_json or structured_data, vmlinux_path,
                                               module_dirs, module_index=module_index, rettype_resolver=rettype_resolver)
        except (OSError, EOFError, lzma.LZMAError, inputs.raw.RawInputError, UftraceInputError, UnicodeError) as error:
            print(f"Error: cannot read comparison input: {error}", file=sys.stderr)
            sys.exit(1)

    del rettype_resolver

    # 计算统计信息
    expandable_count = sum(1 for l in parsed_lines if l['expandable'])
    module_count = sum(1 for l in parsed_lines if l['expandable'] and l['module_name'])
    kernel_count = expandable_count - module_count

    # 生成HTML
    resolve_offline_mode(args, line_count, timeline_json is not None)
    text_lines = parsed_lines
    if args.no_text_view:
        if not (timeline_json or compare_json):
            if missing_selection:
                print('Error: no Timeline data remains. Widen the export filters or include Text.', file=sys.stderr)
            else:
                print("Error: --no-text-view needs --timeline or --compare", file=sys.stderr)
            sys.exit(1)
        if timeline_json is not None:
            timeline_json['no_text'] = True
        if not args.keep_source:
            text_lines = report_headers if report_headers is not None else [
                line for line in parsed_lines if line.raw_line.startswith('#')][:200]
    elif len(parsed_lines) > 150000:
        if args.report_mode == 'single-windowed':
            print(f'Warning: Full Text may be expensive for {len(parsed_lines)} lines; '
                  'keep Windowed Text or use a pre-filter (--pid/--graph/--time-range).', file=sys.stderr)
        elif args.report_mode in ('sidecar', 'auto'):
            print(f'Warning: keeping Text for {len(parsed_lines)} lines; its first full mount may still be expensive. '
                  'Deferred Text does not remove its full mount cost; consider a pre-filter (--pid/--graph/--time-range).', file=sys.stderr)
        else:
            print(f"Warning: {len(parsed_lines)} lines make a very large text view that browsers may fail to open; "
                  "consider --no-text-view (with --timeline) or a pre-filter (--pid/--graph/--time-range)", file=sys.stderr)
    source_provider = None
    if (args.source_url or args.source_rev) and vmlinux_path:
        from . import sources
        try:
            source_provider = sources.make_provider(args, kernel_src_abs, [kernel_src_abs] + list(path_prefix))
        except ValueError as e:
            print(f"Error: {e}", file=sys.stderr)
            sys.exit(1)
    try:
        progress('render')
        report_output, vmlinux_time, module_time = write_html(
            args.output,
            text_lines,
            vmlinux_path,
            faddr2line_path,
            report_mode=args.report_mode,
            windowed_compression=args.windowed_compression,
            sidecar_threshold=args.sidecar_threshold,
            omit_text=args.no_text_view and args.keep_source,
            user_src=args.user_src,
            module_dirs=module_dirs,  # 传递原始模块目录列表（用于auto-search）
            module_index=module_index,
            base_url=args.base_url,
            module_url=args.module_url,  # 传递模块URL
            kernel_src=kernel_src_abs,  # 传递单个绝对路径
            use_list=use_list,
            verbose=args.verbose,
            fast_mode=args.fast,  # 传递fast_mode参数
            highlight_code=args.highlight_code,  # 传递highlight_code参数
            path_prefix=path_prefix,  # 传递原始路径列表
            module_src=module_srcs_abs,  # 传递处理后的绝对路径列表（用于路径清理）
            module_srcs=module_srcs_abs,  # 传递处理后的绝对路径列表（用于fastfaddr2line查找源码）
            script_args=args,  # 传递命令行参数用于显示
            enable_filter=args.filter,  # 传递过滤器开关
            parse_time=parse_time,  # 传递解析时间
            total_time=0,  # 占位符，稍后计算
            func_links=args.func_links,  # 传递函数名超链接开关
            entry_offset=args.entry_offset,  # 传递函数入口地址偏移量
            enable_fold=args.enable_fold,  # 传递折叠功能开关
            timeline_json=timeline_json,
            compare_json=compare_json,
            missing_selection=missing_selection,
            source_provider=source_provider
        )
        verbose_print(f"Output written to: {args.output} ({report_output.byte_count} bytes)", args.verbose)
    except Exception as error:
        print(f"Error writing output file: {str(error)}", file=sys.stderr)
        sys.exit(1)

    # 计算总时间

    # 输出详细的统计信息到日志
    print("\n=== Processing Statistics ===")
    print(f"Trace file parsing: {parse_time:.2f}s")
    if vmlinux_time > 0:
        print(f"Vmlinux resolution: {vmlinux_time:.2f}s")
    if module_time > 0:
        print(f"Modules resolution: {module_time:.2f}s")
    print(f"Total processing time: {parse_time + vmlinux_time + module_time:.2f}s")
    print(f"Total lines: {line_count}")
    print(f"Expandable entries: {expandable_count}")
    print("=============================\n")
    
    print(f"Generated interactive visualization: {args.output}")
    if args.report_mode == 'auto':
        print(f'Automatic report mode: {report_output.mode} '
              f'(complete HTML {report_output.single_file_bytes} bytes; threshold {args.sidecar_threshold} bytes; switches only above threshold)')
        print(f'Report entry: {report_output.entry_path}')
    if getattr(report_output, 'mode', 'single') == 'sidecar':
        print(f"Open with: fgview {shlex.quote(os.path.abspath(args.output))}")
        if not args.no_text_view:
            print('HTTP directory report: Text loads on first use; large reports use Windowed Text. '
                  'Choose Full Text or add ?text=full for whole-document browser commands.')
    elif args.report_mode == 'auto':
        print('Offline report: open index.html directly, or use fgview on the report directory.')
    elif args.report_mode == 'single-windowed':
        print('Offline windowed report: open the HTML file directly. Choose Full Text for whole-document browser commands.')
    print(f"Processed {line_count} lines, with {expandable_count} expandable entries")
    print(f"Resolved {module_count} module functions, {kernel_count} kernel functions")
    
    if args.verbose:
        print("\n[SUMMARY]")
        print(f"Total lines processed: {line_count}")
        print(f"Expandable entries: {expandable_count}")
        print(f"  - Kernel functions: {kernel_count}")
        print(f"  - Module functions: {module_count}")
        print(f"Output file: {os.path.abspath(args.output)}")
