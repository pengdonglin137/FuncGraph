"""fgcapture.sh: static checks (capturing itself needs root + tracefs; tested manually on a Pi 4)."""
import contextlib
import io
import os
from pathlib import Path
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

import helpers
from fglib import capture
from fglib.raw import MAGIC

SCRIPT = os.path.join(helpers.ROOT, 'fgcapture.sh')


class RawCaptureTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix='fg-raw-capture-')
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.instances = self.root / 'instances'
        self.instances.mkdir()
        self.output = self.root / 'trace.dat'
        for target, value in [(capture, 'tracefs_root'), (capture.os, 'geteuid'), (capture.shutil, 'which')]:
            patch = mock.patch.object(target, value)
            self.addCleanup(patch.stop)
            result = patch.start()
            if value == 'which':
                result.side_effect = lambda command: command
            else:
                result.return_value = self.root if value == 'tracefs_root' else 0

    def test_event_and_function_configuration(self):
        instance = self.instances / 'test'
        settings = {'tracing_on': '1', 'current_tracer': 'nop', 'available_tracers': 'nop function_graph',
                    'trace_clock': '[local] mono', 'set_graph_function': '', 'max_graph_depth': '0',
                    'events/sched/sched_switch/enable': '0', 'events/sched/sched_blocked_reason/enable': '0',
                    'events/kvm/kvm_entry/enable': '0', 'buffer_size_kb': '123'}
        for name, content in settings.items():
            path = instance / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        args = capture.raw_parser().parse_args(['--function-graph', '-g', 'vfs_read,foo*', '-b', '128', '-e', 'kvm:*'])
        capture.configure_raw(args, instance)
        self.assertEqual((instance / 'tracing_on').read_text(), '0\n')
        self.assertEqual((instance / 'trace_clock').read_text(), 'mono\n')
        self.assertEqual((instance / 'current_tracer').read_text(), 'function_graph\n')
        self.assertEqual((instance / 'set_graph_function').read_text(), 'vfs_read\nfoo*\n')
        self.assertEqual((instance / 'max_graph_depth').read_text(), '8\n')
        self.assertEqual((instance / 'buffer_size_kb').read_text(), '128\n')
        for name in settings:
            if name.endswith('/enable'):
                self.assertEqual((instance / name).read_text(), '1\n')
        (instance / 'set_graph_function').unlink()
        (instance / 'current_tracer').write_text('nop')
        with self.assertRaisesRegex(OSError, 'requires per-instance set_graph_function'):
            capture.configure_raw(args, instance)
        self.assertEqual((instance / 'current_tracer').read_text(), 'nop')

    def run_capture(self, *args, extractor_status=0, workload_status=0, payload=MAGIC + b'test'):
        operations = []

        def run(command):
            operations.append(command)
            self.assertEqual(len(list(self.instances.iterdir())), 1)
            if command[0] == 'trace-cmd':
                self.assertEqual(command[1:3], ['extract', '-B'])
                self.assertRegex(command[3], r'^funcgraph-[a-f0-9]{16}$')
                Path(command[-1]).write_bytes(payload)
                return extractor_status
            if isinstance(workload_status, capture.CaptureInterrupted):
                raise workload_status
            return workload_status

        original = Path.write_text

        def tracefs_write(path, value):
            if path.name != 'tracing_on':
                return original(path, value)
            self.assertEqual(path.parent.parent, self.instances)
            return len(value)

        with mock.patch.object(capture, 'configure_raw'), mock.patch.object(capture, 'run_record', side_effect=run), \
                mock.patch.object(Path, 'write_text', tracefs_write):
            result = capture.main(['--raw', '-o', str(self.output), *args])
        self.assertEqual(list(self.instances.iterdir()), [])
        self.assertEqual(list(self.root.glob('.fgcapture-*')), [])
        return result, operations

    def test_success_preserves_workload_status_and_arguments(self):
        with contextlib.redirect_stderr(io.StringIO()) as terminal:
            result, operations = self.run_capture('--', '/bin/example', 'argument; not a shell', workload_status=7)
        self.assertEqual(result, 7)
        self.assertEqual(operations[0], ['/bin/example', 'argument; not a shell'])
        self.assertEqual(self.output.read_bytes(), MAGIC + b'test')
        self.assertIn('workload exited with status 7; trace saved', terminal.getvalue())
        self.assertEqual(self.run_capture('-d', '.5'), (1, []))
        self.assertEqual(self.output.read_bytes(), MAGIC + b'test')

    def test_interrupted_workload_does_not_extract_or_publish_raw_recording(self):
        interrupted = capture.CaptureInterrupted(signal.SIGINT)
        with contextlib.redirect_stderr(io.StringIO()) as terminal:
            result, operations = self.run_capture('-d', '.5', workload_status=interrupted)
        self.assertEqual(result, 130)
        self.assertEqual(operations, [['sleep', '.5']])
        self.assertFalse(self.output.exists())
        self.assertIn('interrupted; raw output was not published', terminal.getvalue())

    def test_extractor_failure_and_invalid_magic_are_not_published(self):
        for options in [{'extractor_status': 1}, {'payload': b'not a trace.dat file'}]:
            with self.subTest(options=options):
                result, operations = self.run_capture('-d', '.5', **options)
                self.assertEqual(operations[0], ['sleep', '.5'])
                self.assertEqual(result, 1)
                self.assertFalse(self.output.exists())

    def test_documented_raw_retry_distinguishes_saved_output_from_capture_status(self):
        root = Path(helpers.ROOT)
        (english,), (chinese,) = [[block for block in helpers.shell_blocks(root / 'docs' / filename)
                                  if 'fg-raw-retry.XXXXXX' in block]
                            for filename in ('capture.md', 'capture.cn.md')]
        self.assertEqual(english, chinese)
        older = self.root / 'retry.dat'
        older.write_bytes(b'older recording')
        shim = '''
sudo() {
    if [[ $# != 7 || $1 != "$FG_TEST_LAUNCHER" || $2 != --raw || $3 != -o ||
          $5 != -- || $6 != sleep || $7 != 2 || -e $4 ]]; then
        return 99
    fi
    cat -- "$FG_TEST_LOG"
    if [ -f "$FG_TEST_TRACE" ]; then
        cp -- "$FG_TEST_TRACE" "$4"
    fi
    return "$FG_TEST_STATUS"
}
'''
        for options, status, message, saved in (
            ({'workload_status': 7}, 7, 'workload exited with status 7; trace saved', True),
            ({'extractor_status': 1}, 1, 'trace-cmd exited with status 1', False),
            ({'workload_status': capture.CaptureInterrupted(signal.SIGINT)}, 130,
             'interrupted; raw output was not published', False),
        ):
            with self.subTest(status=status):
                self.output.unlink(missing_ok=True)
                with contextlib.redirect_stderr(io.StringIO()) as terminal:
                    result, _ = self.run_capture('--', 'sleep', '2', **options)
                self.assertEqual(result, status)
                log = self.root / 'fixture.log'
                log.write_text(terminal.getvalue())
                environment = dict(os.environ, PATH=str(root) + os.pathsep + os.environ['PATH'],
                                   TMPDIR=str(self.root), FG_TEST_LAUNCHER=str(root / 'fgcapture'),
                                   FG_TEST_LOG=str(log), FG_TEST_TRACE=str(self.output), FG_TEST_STATUS=str(result))
                process = subprocess.run(['bash', '-eu', '-c', shim + english], cwd=self.root, env=environment,
                                         text=True, capture_output=True, timeout=10)
                self.assertEqual(process.returncode, status, process.stderr)
                status_line, log_line, *messages, outcome = process.stdout.splitlines()
                self.assertEqual(status_line, f'Capture exit status: {status}')
                self.assertIn(message, '\n'.join(messages))
                label, separator, path = outcome.partition(': ')
                self.assertEqual((label, separator), ('Saved recording' if saved else 'No recording published at', ': '))
                recording = Path(path)
                self.assertEqual(recording.parent.parent, self.root)
                self.assertEqual(recording.name, 'retry.dat')
                self.assertEqual(log_line, f'Log: {recording.parent / "capture.log"}')
                self.assertEqual((recording.parent / 'capture.log').read_text(), log.read_text())
                if saved:
                    self.assertEqual(recording.read_bytes(), self.output.read_bytes())
                else:
                    self.assertFalse(recording.exists())
                self.assertEqual(older.read_bytes(), b'older recording')


class RawDesktopCaptureTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(helpers.ROOT)
        self.output = Path('--trace with spaces;$.dat').absolute()
        self.arguments = ['--raw', '--open-kernelshark', '-o=' + self.output.name,
                          '--', '/bin/echo', '--open-kernelshark', 'argument; not a shell']
        for patch in (mock.patch.object(capture.os, 'geteuid', return_value=1000),
                      mock.patch.dict(os.environ, {'DISPLAY': ':42'}, clear=True),
                      mock.patch.object(capture.shutil, 'which', return_value='/usr/bin/sudo'),
                      mock.patch.object(sys, 'argv', [str(self.root / 'fgcapture')])):
            patch.start()
            self.addCleanup(patch.stop)
        check = mock.patch.object(capture.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0))
        self.check_launch = check.start()
        self.addCleanup(check.stop)

    def test_waits_for_sudo_then_opens_without_sudo_or_changing_the_workload(self):
        with mock.patch.object(capture.subprocess, 'Popen') as sudo, mock.patch.object(capture.os, 'execv') as viewer:
            child = sudo.return_value.__enter__.return_value
            launcher = str(self.root / 'fgreport')

            def start_capture(*_):
                self.check_launch.assert_called_once_with([launcher, 'kernelshark', '--check-launch'])
                return sudo.return_value

            def launch(*_):
                child.wait.assert_called_once_with()
                sudo.return_value.__exit__.assert_called_once()

            sudo.side_effect = start_capture
            child.wait.return_value = 0
            viewer.side_effect = launch
            capture.main(self.arguments)
        sudo.assert_called_once_with(['/usr/bin/sudo', '--', str(self.root / 'fgcapture'),
                                      '--raw', *self.arguments[2:]])
        viewer.assert_called_once_with(launcher, [launcher, 'kernelshark', '--', str(self.output)])

    def test_unavailable_viewer_does_not_start_sudo_or_the_workload(self):
        self.check_launch.return_value = subprocess.CompletedProcess([], 2)
        with mock.patch.object(capture.subprocess, 'Popen') as sudo, \
                mock.patch.object(capture.os, 'execv') as viewer, \
                contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(capture.main(self.arguments), 1)
            self.assertIn('omit --open-kernelshark to record only', errors.getvalue())
            sudo.assert_not_called()
            viewer.assert_not_called()

    def test_failed_or_interrupted_capture_never_opens_the_viewer(self):
        for status, expected in ((7, 7), (-15, 143), (KeyboardInterrupt(), 130)):
            with self.subTest(status=status), mock.patch.object(capture.subprocess, 'Popen') as sudo, \
                    mock.patch.object(capture.os, 'execv') as viewer:
                child = sudo.return_value.__enter__.return_value
                if isinstance(status, KeyboardInterrupt):
                    child.wait.side_effect = status
                else:
                    child.wait.return_value = status
                self.assertEqual(capture.main(self.arguments), expected)
                viewer.assert_not_called()

    def test_checks_root_headless_mode_and_raw_before_elevating(self):
        for euid, display, arguments, hint in (
                (0, ':42', self.arguments, 'without sudo'),
                (1000, '', self.arguments, 'requires a graphical session'),
                (1000, ':42', ['--open-kernelshark'], 'requires --raw')):
            with self.subTest(hint=hint), mock.patch.object(capture.os, 'geteuid', return_value=euid), \
                    mock.patch.dict(os.environ, {'DISPLAY': display}), mock.patch.object(capture.subprocess, 'Popen') as sudo, \
                    contextlib.redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(capture.main(arguments), 1)
                self.assertIn(hint, errors.getvalue())
                sudo.assert_not_called()
        self.check_launch.assert_not_called()

    def test_wayland_and_launch_failure_preserve_the_recording_path(self):
        with mock.patch.dict(os.environ, {'WAYLAND_DISPLAY': 'wayland-0'}, clear=True), \
                mock.patch.object(capture.subprocess, 'Popen') as sudo, \
                mock.patch.object(capture.os, 'execv', side_effect=OSError('Exec format error')), \
                contextlib.redirect_stderr(io.StringIO()) as errors:
            sudo.return_value.__enter__.return_value.wait.return_value = 0
            self.assertEqual(capture.main(self.arguments), 1)
        self.assertIn('recording retained at ' + str(self.output), errors.getvalue())


class FgcaptureTest(unittest.TestCase):
    def test_bash_syntax(self):
        p = subprocess.run(['bash', '-n', SCRIPT], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_help(self):
        p = subprocess.run(['bash', SCRIPT, '--help'], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0)
        for word in ('--args', '--sched', '--event', '--calibrate', 'set_graph_function', 'Examples'):
            self.assertIn(word, p.stdout)

    def test_refuses_without_root(self):
        if os.geteuid() == 0:
            self.skipTest('running as root')
        p = subprocess.run(['bash', SCRIPT, '-d', '0'], capture_output=True, text=True)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn('root', p.stderr)

    def test_help_documents_arguments_enabled_when_supported(self):
        result = subprocess.run(['bash', SCRIPT, '--help'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0)
        self.assertIn('enable function arguments when supported (default)', result.stdout)
        self.assertNotIn('probe', result.stdout)

    @unittest.skipUnless(helpers.have('shellcheck'), 'shellcheck not installed')
    def test_shellcheck(self):
        p = subprocess.run(['shellcheck', '-S', 'error', SCRIPT], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout)


class FgcaptureOptionsTest(unittest.TestCase):
    def add_event(self, name, event_filter='common_pid == 123'):
        path = self.tracefs / 'events' / name
        path.mkdir(parents=True, exist_ok=True)
        (path / 'enable').write_text('0\n')
        (path / 'filter').write_text(event_filter + '\n')
        return path

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='fg-kernel-options-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.tracefs = self.root / 'tracefs'
        self.binary = self.root / 'bin'
        self.binary.mkdir()
        self.values = {'current_tracer': 'nop', 'tracing_on': '0', 'buffer_size_kb': '1234',
                       'available_tracers': 'nop function_graph', 'trace': '',
                       'set_ftrace_pid': '', 'set_graph_function': '', 'set_graph_notrace': '',
                       'set_ftrace_filter': '', 'per_cpu/cpu0/stats': 'overrun: 0'}
        for name in ('funcgraph-abstime', 'funcgraph-proc', 'funcgraph-retval', 'funcgraph-retaddr',
                     'funcgraph-tail', 'funcgraph-args', 'funcgraph-duration', 'funcgraph-cpu',
                     'funcgraph-overhead', 'funcgraph-irqs', 'latency-format', 'function-fork'):
            self.values['options/' + name] = '1' if name == 'function-fork' else '0'
        for event in ('sched_switch', 'sched_wakeup', 'sched_waking', 'sched_process_exec', 'sched_process_exit'):
            self.values['events/sched/' + event + '/enable'] = '0'
        for name, value in self.values.items():
            path = self.tracefs / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(value + '\n')
        self.trace_reads = self.root / 'trace-reads'
        self.output = self.root / 'trace.txt'
        shims = {
            'id': '#!/bin/sh\necho 0\n',
            'cat': '''#!/bin/bash
if [ "$#" = 1 ] && [ "$1" = "$FG_TRACEFS/trace" ]; then
    printf 'read\\n' >> "$FG_TRACE_READS"
    printf 'capture args=%s retaddr=%s exec=%s exit=%s retval=%s latency=%s\\n' "$(/bin/cat "$FG_TRACEFS/options/funcgraph-args" 2>/dev/null)" "$(/bin/cat "$FG_TRACEFS/options/funcgraph-retaddr" 2>/dev/null)" "$(/bin/cat "$FG_TRACEFS/events/sched/sched_process_exec/enable")" "$(/bin/cat "$FG_TRACEFS/events/sched/sched_process_exit/enable")" "$(/bin/cat "$FG_TRACEFS/options/funcgraph-retval")" "$(/bin/cat "$FG_TRACEFS/options/latency-format")"
else
    exec /bin/cat "$@"
fi
''',
        }
        for name, content in shims.items():
            path = self.binary / name
            path.write_text(content)
            path.chmod(0o755)

    def capture_environment(self):
        return dict(os.environ, FG_TRACEFS=str(self.tracefs),
                    FG_CAPTURE_LOCK=str(self.root / 'lock'),
                    FG_TRACE_READS=str(self.trace_reads),
                    PATH=str(self.binary) + os.pathsep + os.environ['PATH'])

    def run_capture(self, *arguments):
        self.trace_reads.write_text('')
        return subprocess.run(['bash', SCRIPT, '-o', str(self.output), '-d', '0', *arguments],
                              env=self.capture_environment(), text=True, capture_output=True, timeout=10)

    def assert_restored(self):
        for name, expected in self.values.items():
            if name in ('trace', 'available_tracers'):
                continue
            self.assertEqual((self.tracefs / name).read_text().strip(), expected, name)

    def test_default_enables_supported_options_together_and_restores_state(self):
        result = self.run_capture('--sched')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('args=1 retaddr=1 exec=1 exit=1 retval=1 latency=1', self.output.read_text())
        command = result.stdout.split('generate HTML with: ')[1].strip()
        self.assertEqual(shlex.split(command), ['fgreport', str(self.output)])
        self.assertEqual(self.trace_reads.read_text().splitlines(), ['read'])
        self.assert_restored()

    @unittest.skipUnless(shutil.which('grep'), 'needs grep')
    def test_documented_loss_check_distinguishes_capture_stats_from_report_markers(self):
        root = Path(helpers.ROOT)
        recipes = [[block for block in helpers.shell_blocks(root / 'docs' / name)
                    if block.startswith("grep -nF -- 'fgcapture: WARNING: events were lost'")]
                   for name in ('capture.md', 'capture.cn.md')]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        log_check, marker_check = map(shlex.split, recipe.splitlines())
        log = self.root / 'capture.log'
        payload = self.root / 'retained.txt'
        report = self.root / 'retained.html'
        stats = self.tracefs / 'per_cpu/cpu0/stats'
        stats.write_text('overrun: 17\n', encoding='utf-8')
        (self.binary / 'cat').unlink()

        def check(command):
            return subprocess.run(command, cwd=self.root, capture_output=True, text=True, timeout=5)

        for marker in ('', '  CPU:0 [LOST ? EVENTS]\n', 'CPU:0 [LOST 7 EVENTS]\n'):
            with self.subTest(marker=marker):
                payload.write_text('# tracer: function_graph\n' + marker +
                                   '1.000000 | 0) worker-42 |  3.000 us |  work();\n', encoding='utf-8')
                captured = self.run_capture('--', 'bash', '-c', 'cat -- "$1" > "$FG_TRACEFS/trace"',
                                            'bash', str(payload))
                self.assertEqual(captured.returncode, 0, captured.stdout + captured.stderr)
                log.write_text(captured.stdout + captured.stderr, encoding='utf-8')
                warning = check(log_check)
                self.assertEqual(warning.returncode, 0, warning.stderr)
                self.assertIn(f'LOST markers: {int(bool(marker))}, ring buffer overruns: 17', warning.stdout)

                saved = check(marker_check)
                self.assertEqual(saved.returncode, 0 if marker else 1, saved.stderr)
                observed = re.fullmatch(r'(\d+):[ ]*(CPU:.*)\n', saved.stdout) if marker else None
                if marker:
                    self.assertIsNotNone(observed)
                    self.assertEqual(observed[2], marker.strip())
                else:
                    self.assertEqual(saved.stdout, '')

                generated = check([sys.executable, str(root / 'funcgraph.py'), '--no-config', '--timeline',
                                   '--output', str(report), str(self.output)])
                self.assertEqual(generated.returncode, 0, generated.stdout + generated.stderr)
                model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                self.assertEqual(model['n'], 1)
                if marker:
                    self.assertEqual(model['lost'], [[0, None if '?' in marker else 7, int(observed[1])]])
                else:
                    self.assertEqual(model['lost'], [])

        self.output.unlink()
        missing = check(marker_check)
        self.assertGreater(missing.returncode, 1)
        self.assertTrue(missing.stderr)

    def test_default_and_explicit_args_need_no_scope_or_probe(self):
        for arguments in ((), ('--args',)):
            with self.subTest(arguments=arguments):
                result = self.run_capture(*arguments)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('args=1 retaddr=1 exec=0 exit=0 retval=1 latency=1', self.output.read_text())
                self.assertEqual(self.trace_reads.read_text().splitlines(), ['read'])
                self.assertNotIn('probe', result.stdout + result.stderr)
                self.assert_restored()

    def test_arguments_do_not_require_vfs_read_or_change_selected_graphs(self):
        command = 'grep -qx vfs_write "$FG_TRACEFS/set_graph_function" && ' \
                  'grep -qx vfs_read "$FG_TRACEFS/set_graph_notrace" && ' \
                  'test -z "$(cat "$FG_TRACEFS/set_ftrace_filter")"'
        result = self.run_capture('-g', 'vfs_write', '-n', 'vfs_read', '--', '/bin/sh', '-c', command)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('command exited with 0', result.stdout)
        self.assertIn('args=1 retaddr=1', self.output.read_text())
        self.assertEqual(self.trace_reads.read_text().splitlines(), ['read'])
        self.assert_restored()

    def test_no_args_disables_only_arguments_and_restores_previous_enabled_state(self):
        self.values['options/funcgraph-args'] = '1'
        (self.tracefs / 'options/funcgraph-args').write_text('1\n')
        result = self.run_capture('--no-args')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('args=0 retaddr=1 exec=0 exit=0 retval=1 latency=1', self.output.read_text())
        self.assertEqual(self.trace_reads.read_text().splitlines(), ['read'])
        self.assert_restored()

    def test_explicit_argument_controls_preserve_last_option_wins(self):
        for arguments, expected in ((('--no-args', '--args'), '1'), (('--args', '--no-args'), '0')):
            with self.subTest(arguments=arguments):
                result = self.run_capture(*arguments)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('args=' + expected + ' retaddr=1', self.output.read_text())
                self.assert_restored()

    def test_extra_events_group_glob_and_duplicates_keep_all_functions_and_restore_filters(self):
        for name in ('kvm/kvm_entry', 'kvm/kvm_exit', 'kvm/vcpu_match_mmio'):
            self.add_event(name)
        command = 'for event in kvm_entry kvm_exit vcpu_match_mmio; do ' \
                  'test "$(cat "$FG_TRACEFS/events/kvm/$event/enable")" = 1 || exit 21; ' \
                  'test "$(cat "$FG_TRACEFS/events/kvm/$event/filter")" = 0 || exit 22; done; ' \
                  'test -z "$(cat "$FG_TRACEFS/set_graph_function")" || exit 23'
        result = self.run_capture('--no-args', '-e', 'kvm', '--event=kvm:kvm_*',
                                  '-e', 'kvm:kvm_entry', '--', '/bin/sh', '-c', command)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('command exited with 0', result.stdout)
        header = next(line for line in self.output.read_text().splitlines() if 'extra_events=' in line)
        self.assertEqual(header.count('kvm:kvm_entry'), 1)
        for name in ('kvm_entry', 'kvm_exit', 'vcpu_match_mmio'):
            self.assertEqual((self.tracefs / 'events/kvm' / name / 'enable').read_text().strip(), '0')
            self.assertEqual((self.tracefs / 'events/kvm' / name / 'filter').read_text().strip(), 'common_pid == 123')
        self.assert_restored()

    def test_explicit_scheduler_event_is_enabled_without_sched_bundle(self):
        result = self.run_capture('--no-args', '-e', 'sched:sched_switch', '--', '/bin/sh', '-c',
                                  'test "$(cat "$FG_TRACEFS/events/sched/sched_switch/enable")" = 1')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('command exited with 0', result.stdout)
        self.assert_restored()

    def test_sched_enables_supported_blocked_reason_and_restores_it(self):
        path = self.add_event('sched/sched_blocked_reason')
        result = self.run_capture('--sched', '--', '/bin/sh', '-c',
                                  'test "$(cat "$FG_TRACEFS/events/sched/sched_blocked_reason/enable")" = 1')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('command exited with 0', result.stdout)
        self.assertEqual((path / 'enable').read_text().strip(), '0')
        self.assertEqual((path / 'filter').read_text().strip(), 'common_pid == 123')
        self.assert_restored()

    def test_bad_event_selector_fails_before_mutating_tracefs(self):
        for selector in ('kvm:absent', '../kvm', 'kvm:entry@kernel', 'kvm:entry;exit', ''):
            with self.subTest(selector=selector):
                result = self.run_capture('--no-args', '--event=' + selector)
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(self.output.exists())
                self.assert_restored()

    def test_extra_event_filters_are_restored_when_output_fails(self):
        event = self.add_event('kvm/kvm_entry')
        self.output = self.root / 'missing' / 'trace.txt'
        result = self.run_capture('-e', 'kvm:kvm_entry')
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual((event / 'enable').read_text().strip(), '0')
        self.assertEqual((event / 'filter').read_text().strip(), 'common_pid == 123')
        self.assert_restored()

    def test_extra_event_state_is_restored_after_interrupt(self):
        event = self.add_event('kvm/kvm_entry')
        result = self.run_capture('-e', 'kvm:kvm_entry', '--', '/bin/sh', '-c', 'kill -TERM "$PPID"')
        self.assertEqual(result.returncode, 130, result.stderr)
        self.assertEqual((event / 'enable').read_text().strip(), '0')
        self.assertEqual((event / 'filter').read_text().strip(), 'common_pid == 123')
        self.assert_restored()

    def test_missing_retaddr_does_not_disable_supported_arguments(self):
        del self.values['options/funcgraph-retaddr']
        (self.tracefs / 'options/funcgraph-retaddr').unlink()
        result = self.run_capture()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('option funcgraph-retaddr not supported', result.stderr)
        self.assertIn('args=1 retaddr= exec=0 exit=0 retval=1 latency=1', self.output.read_text())
        self.assert_restored()

    def test_command_restores_existing_function_fork_option(self):
        result = self.run_capture('--no-args', '--', '/bin/true')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_restored()

    def test_documented_text_capture_reports_workload_failure_separately(self):
        root = Path(helpers.ROOT)
        recipes = [[block for block in helpers.shell_blocks(root / 'docs' / filename)
                    if 'fg-capture-status.XXXXXX' in block] for filename in ('capture.cn.md', 'capture.md')]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        environment = self.capture_environment()
        environment['PATH'] = str(root) + os.pathsep + environment['PATH']
        environment['TMPDIR'] = str(self.root)
        shim = 'sudo() { "$@"; }\n'
        result = subprocess.run(['bash', '-eu', '-c', shim + recipe], cwd=self.root, env=environment,
                                text=True, capture_output=True, check=True, timeout=10)
        status, location, *messages = result.stdout.splitlines()
        self.assertEqual(status, 'Capture exit status: 0')
        label, separator, path = location.partition(': ')
        self.assertEqual((label, separator), ('Output directory', ': '))
        output = Path(path)
        self.assertEqual(output.parent, self.root)
        self.assertIn('fgcapture: command exited with 7', messages)
        self.assertIn('capture args=0', (output / 'kernel.txt').read_text())
        self.assertEqual((output / 'capture.log').read_text().splitlines(), messages)
        self.assert_restored()

    def test_text_read_failure_can_leave_partial_output_at_existing_path(self):
        (self.binary / 'cat').write_text('''#!/bin/bash
if [[ $# -eq 1 && $1 == "$FG_TRACEFS/trace" ]]; then
    printf 'partial capture\\n'
    exit 1
fi
exec /bin/cat "$@"
''')
        self.output.write_text('older recording\n')
        result = self.run_capture()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(f'cannot write {self.output}', result.stderr)
        self.assertEqual(self.output.read_text(), 'partial capture\n')
        self.assert_restored()

    def test_active_capture_is_refused_without_changing_settings(self):
        self.values['tracing_on'] = '1'
        (self.tracefs / 'tracing_on').write_text('1\n')
        result = self.run_capture()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('refusing to interrupt', result.stderr)
        self.assert_restored()

    def test_missing_args_option_is_skipped_for_default_and_explicit_controls(self):
        del self.values['options/funcgraph-args']
        (self.tracefs / 'options/funcgraph-args').unlink()
        for arguments in ((), ('--args',), ('--no-args',)):
            with self.subTest(arguments=arguments):
                result = self.run_capture(*arguments)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('option funcgraph-args not supported', result.stderr)
                self.assertFalse((self.tracefs / 'options/funcgraph-args').exists())
                self.assertIn('args= retaddr=1 exec=0 exit=0 retval=1 latency=1', self.output.read_text())
                self.assertEqual(self.trace_reads.read_text().splitlines(), ['read'])
                self.assert_restored()


if __name__ == '__main__':
    unittest.main()
