import bz2
import gzip
import io
import json
import lzma
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

import helpers
from fglib import inputs, prefilter, raw, timeline
from fglib.cli import build_parser
from fglib.util import format_args_info
from raw_fixture import container
from latency_reference import DEPTH_BYTES, linux_latency


@unittest.skipUnless(shutil.which('bash'), 'bash not installed')
class RawLibraryBuildTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='fg-raw-build-')
        self.addCleanup(self.directory.cleanup)
        project = Path(self.directory.name)
        self.root = project / 'third_party'
        self.root.mkdir()
        self.build = self.root / 'build.sh'
        shutil.copyfile(Path(helpers.ROOT) / 'third_party' / 'build.sh', self.build)
        shutil.copyfile(Path(helpers.ROOT) / 'third_party' / 'check_pins.py', self.root / 'check_pins.py')
        patches = project / 'patches' / 'trace-cmd'
        patches.mkdir(parents=True)
        (patches / '0001-initialize-file-cpu-cleanup-state.patch').write_text(
            'diff --git a/trace-input.c b/trace-input.c\n--- a/trace-input.c\n+++ b/trace-input.c\n'
            '@@ -1 +1 @@\n-stock\n+fixed\n')
        (patches / '0002-reuse-forward-read-at-cursor.patch').write_text(
            'diff --git a/trace-input.c b/trace-input.c\n--- a/trace-input.c\n+++ b/trace-input.c\n'
            '@@ -1 +1 @@\n-fixed\n+fast\n')
        subprocess.run(['git', 'init', '-q', str(project)], check=True)
        pins = {}
        for library in ['libtraceevent', 'libtracefs', 'trace-cmd']:
            (self.root / library).mkdir()
            (self.root / library / 'Makefile').touch()
            repository = self.root / library
            if library == 'trace-cmd':
                (repository / 'trace-input.c').write_text('stock\n')
            subprocess.run(['git', 'init', '-q', str(repository)], check=True)
            subprocess.run(['git', '-C', str(repository), 'add', '.'], check=True)
            subprocess.run(['git', '-C', str(repository), '-c', 'user.name=Test', '-c',
                            'user.email=test@example.invalid', 'commit', '-qm', 'base'], check=True)
            pins[library] = subprocess.check_output(['git', '-C', str(repository), 'rev-parse', 'HEAD']).decode().strip()
            subprocess.run(['git', '-C', str(project), 'update-index', '--add', '--cacheinfo',
                            '160000,' + pins[library] + ',third_party/' + library], check=True)
        (self.root / 'versions.json').write_text(json.dumps(pins))
        tools = self.root / 'tools'
        tools.mkdir()
        self.log = self.root / 'calls.jsonl'
        tool = '#!' + sys.executable + '''
import json, os, pathlib, sys
with open(os.environ['BUILD_CALLS'], 'a') as stream:
    stream.write(json.dumps([pathlib.Path(sys.argv[0]).name, sys.argv[1:]]) + '\\n')
if pathlib.Path(sys.argv[0]).name == 'cc':
    sys.exit(int(os.environ.get('FAIL_HEADERS', '0')))
settings = dict(argument.split('=', 1) for argument in sys.argv[1:] if '=' in argument)
actual = settings['libdir']
source = pathlib.Path(sys.argv[2]) / 'trace-input.c'
if source.exists() and source.read_text() != 'fast\\n':
    sys.exit('trace-cmd patches were not applied in order')
metadata = actual if source.exists() else settings['prefix'] + '/' + settings.get('libdir_relative', 'lib64')
if actual != metadata:
    sys.exit('pkg-config library directory does not match installed libraries')
'''
        for name in ['cc', 'make']:
            path = tools / name
            path.write_text(tool)
            path.chmod(0o755)
        self.env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ['PATH'],
                        CC='cc', BUILD_CALLS=str(self.log), JOBS='3', EXTRA_CFLAGS='-I/custom/uapi')

    def run_build(self, prefix=None, args=(), **environment):
        return subprocess.run(['bash', str(self.build), prefix or str(self.root / 'raw prefix'), *args],
                              env=dict(self.env, **environment), capture_output=True, text=True)

    def calls(self):
        return [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []

    def test_private_lib_directory_agrees_with_pkgconfig_for_every_build_and_install(self):
        result = self.run_build()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        calls = self.calls()
        self.assertEqual(len(calls), 7)
        self.assertEqual(calls[0], ['cc', ['-I/custom/uapi', '-x', 'c', '-', '-fsyntax-only']])
        for index, (name, arguments) in enumerate(calls[1:]):
            self.assertEqual(name, 'make')
            self.assertEqual(arguments[0], '-C')
            if index < 4:
                self.assertEqual(arguments[1], str(self.root / ['libtraceevent', 'libtracefs'][index // 2]))
            else:
                self.assertEqual(arguments[1], calls[-1][1][1])
                self.assertNotEqual(arguments[1], str(self.root / 'trace-cmd'))
                self.assertFalse(Path(arguments[1]).exists())
            self.assertIn('prefix=' + str(self.root / 'raw prefix'), arguments)
            self.assertIn('libdir=' + str(self.root / 'raw prefix' / 'lib'), arguments)
            self.assertIn('libdir_relative=lib', arguments)
            self.assertIn('pkgconfig_dir=' + str(self.root / 'raw prefix' / 'lib' / 'pkgconfig'), arguments)
            self.assertIn('NO_PYTHON=1', arguments)
            self.assertEqual(arguments[-1], 'install_libs' if index % 2 else 'libs')
            self.assertIn('DESTDIR=/' if index % 2 else '-j3', arguments)
            if index % 2:
                self.assertEqual(arguments[2:4], ['-W', ['libtraceevent', 'libtracefs', 'libtracecmd'][index // 2] + '.pc.template'])
        self.assertEqual((self.root / 'trace-cmd' / 'trace-input.c').read_text(), 'stock\n')

    def test_old_headers_fail_before_building_or_installing(self):
        result = self.run_build(FAIL_HEADERS='1')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Recent Linux UAPI headers', result.stderr)
        self.assertEqual([name for name, arguments in self.calls()], ['cc'])

    def test_recorder_install_is_opt_in(self):
        result = self.run_build(args=['--with-trace-cmd'])
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('/bin/trace-cmd', result.stdout)
        name, arguments = self.calls()[-1]
        self.assertEqual(name, 'make')
        self.assertEqual(arguments[:2], self.calls()[-2][1][:2])
        self.assertEqual(arguments[-1], 'install_cmd')

    def test_dependency_drift_fails_before_compilation(self):
        lock = self.root / 'versions.json'
        pins = json.loads(lock.read_text())
        pins['libtraceevent'] = 'f' * 40
        lock.write_text(json.dumps(pins))
        result = self.run_build()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Dependency pin check failed:', result.stderr)
        self.assertEqual(self.calls(), [])

    def test_modified_dependency_fails_before_compilation(self):
        (self.root / 'libtracefs/Makefile').write_text('modified\n')
        result = self.run_build()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('tracked submodule sources are modified: libtracefs', result.stderr)
        self.assertEqual(self.calls(), [])

    def test_missing_submodule_and_relative_prefix_do_not_invoke_tools(self):
        (self.root / 'libtracefs' / 'Makefile').unlink()
        result = self.run_build()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Missing submodules', result.stderr)
        result = self.run_build(prefix='relative-prefix')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('prefix must be absolute', result.stderr)
        self.assertEqual(self.calls(), [])


class RawInputTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='fg-raw-test-')
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / 'trace.dat'

    def test_detection_by_magic_not_extension(self):
        self.path.write_bytes(raw.MAGIC + b'\0payload')
        expected = ['# tracer: function_graph', '1.000000001 |  0) task-42 |  f();']
        with mock.patch.object(raw, 'read_lines', return_value=expected) as decoder:
            self.assertIs(inputs.read_lines([str(self.path)])[0], expected)
            decoder.assert_called_once_with(str(self.path), instance=None)

    def test_raw_read_text_retains_string_api_and_empty_rows(self):
        self.path.write_bytes(raw.MAGIC + b'\0payload')
        expected = ['# tracer: function_graph', '', '# 函数调用', '1.000000001 |  0) task-42 |  f();', '']
        original = expected[:]
        with mock.patch.object(raw, 'read_lines', return_value=expected):
            self.assertEqual(inputs.read_text(str(self.path)), '\n'.join(expected) + '\n')
            self.assertIs(inputs.read_lines([str(self.path)])[0], expected)
        self.assertEqual(expected, original)

    def test_text_named_dat_needs_no_optional_libraries(self):
        self.path.write_text('# tracer: function_graph\n 0) task-42 |  root();\n')
        with mock.patch.object(raw, '_helper', side_effect=AssertionError('must not compile')):
            self.assertIn('root();', inputs.read_text(str(self.path)))

    def test_default_input_options_do_not_change_text_report_metadata(self):
        parser = build_parser()
        info = dict(format_args_info(parser.parse_args(['trace.txt'])))
        self.assertNotIn('Input Format', info)
        self.assertNotIn('Raw Instance', info)
        explicit = dict(format_args_info(parser.parse_args(
            ['trace.dat', '--input-format', 'raw', '--raw-instance', 'capture'])))
        self.assertEqual(explicit['Input Format'], 'raw')
        self.assertEqual(explicit['Raw Instance'], 'capture')

    def test_unknown_binary_and_explicit_mismatch_fail(self):
        for content, mode in [(b'\0raw page', 'auto'), (b'text trace', 'raw'),
                              (raw.MAGIC, 'text')]:
            with self.subTest(mode=mode):
                self.path.write_bytes(content)
                with self.assertRaises(raw.RawInputError):
                    inputs.read_text(str(self.path), mode)

    def test_compressed_and_stdin_raw_spool_to_real_file(self):
        data = raw.MAGIC + b'\0payload'
        expected = ['# decoded']
        temporary_paths = []
        def decode(path, instance=None):
            self.assertEqual(Path(path).read_bytes(), data)
            self.assertEqual(instance, 'named')
            temporary_paths.append(path)
            return expected
        with mock.patch.object(raw, 'read_lines', side_effect=decode):
            for suffix, compress in [('.gz', gzip.compress), ('.xz', lzma.compress), ('.lzma', lzma.compress),
                                     ('.bz2', bz2.compress)]:
                path = str(self.path) + suffix
                Path(path).write_bytes(compress(data))
                self.assertEqual(inputs.read_text(path, raw_instance='named'), '# decoded\n')
                self.assertIs(inputs.read_lines([path], raw_instance='named')[0], expected)
            for reader, result in [(inputs.read_text, '# decoded\n'),
                                   (lambda path, **options: inputs.read_lines([path], **options)[0], expected)]:
                with io.TextIOWrapper(io.BytesIO(data)) as stream:
                    with mock.patch.object(sys, 'stdin', stream):
                        actual = reader('-', raw_instance='named')
                    self.assertEqual(actual, result)
                    if isinstance(actual, list):
                        self.assertIs(actual, expected)
                    self.assertFalse(stream.closed)
        self.assertTrue(all(not Path(path).exists() for path in temporary_paths))

    def test_raw_text_merge_reuses_rows_and_preserves_ties_and_notes(self):
        self.path.write_bytes(raw.MAGIC + b'\0payload')
        expected = ['# tracer: function_graph', '1.000000101 |  0) raw-42 |  first();',
                    '# recorded note', '1.000000301 |  0) raw-42 |  tie();']
        original = expected[:]
        text = self.path.with_name('trace.txt')
        text_rows = ['1.000000200 |  1) text-43 |  between();',
                     '1.000000301 |  1) text-43 |  tie();']
        text.write_text('\n'.join(text_rows) + '\n')
        with mock.patch.object(raw, 'read_lines', return_value=expected), mock.patch.object(
                inputs, 'split_lines', wraps=inputs.split_lines) as splitter:
            lines, note = inputs.read_lines([str(self.path), str(text)])
        self.assertEqual(lines, expected[:3] + text_rows[:1] + expected[3:] + text_rows[1:])
        self.assertEqual(note, 'merged 2 inputs by timestamp')
        splitter.assert_called_once()
        self.assertEqual(expected, original)

    def test_text_representation_preserves_newlines_and_text_only_stdin(self):
        for data in [b'', b'\n', b'row', b'row\n\n', b'row\r\n\r\n', b'row\rnext\r', b'bad\xff\n']:
            with self.subTest(data=data), io.TextIOWrapper(io.BytesIO(data), errors='replace') as source:
                expected = source.read()
                self.path.write_bytes(data)
                self.assertEqual(inputs.read_text(str(self.path)), expected)
                self.assertEqual(inputs.read_lines([str(self.path)])[0], inputs.split_lines(expected))
                with mock.patch.object(sys, 'stdin', io.StringIO(expected)):
                    self.assertEqual(inputs.read_text('-'), expected)
                with mock.patch.object(sys, 'stdin', io.StringIO(expected)):
                    self.assertEqual(inputs.read_lines(['-'])[0], inputs.split_lines(expected))

    def test_missing_dependencies_actionable(self):
        with mock.patch.object(raw, '_executable', None), mock.patch.object(
                subprocess, 'run', side_effect=FileNotFoundError('pkg-config')):
            with self.assertRaisesRegex(raw.RawInputError, 'development libraries'):
                raw._helper()

    def test_decoder_failure_does_not_return_partial_lines(self):
        executable = Path(self.directory.name) / 'decode'
        executable.write_text('#!/bin/sh\nprintf "partial report\\n"\nprintf "corrupt container\\n" >&2\nexit 1\n')
        executable.chmod(0o755)
        with mock.patch.object(raw, '_helper', return_value=str(executable)):
            with self.assertRaisesRegex(raw.RawInputError, 'corrupt container'):
                raw.read_lines(str(self.path))
            for select_wait in (False, True):
                project = prefilter.Filter(pids=[42]).raw_pid_selection(raw.FOCUS_MARKER, select_wait=select_wait)
                with self.assertRaisesRegex(raw.RawInputError, 'corrupt container'):
                    raw.read_lines(str(self.path), project=project)

    def test_nanosecond_merge_and_model(self):
        self.path.write_text('1.000000100 |  0) task-42 |  root() {\n'
                             '1.000000300 |  0) task-42 |   0.200 us |  } /* root */\n')
        other = self.path.with_name('second.txt')
        other.write_text('1.000000 |  1) second-43 |   0.050 us |  child();\n')
        lines, note = inputs.read_lines([str(self.path), str(other)])
        self.assertIn('merged', note)
        self.assertTrue(lines[0].startswith('1.000000 |'))
        data = timeline.build_timeline(lines).to_data()
        self.assertEqual(data['mode'], 'abs')
        self.assertEqual(data['n'], 2)
        self.assertIn(200, data['cols']['dur'])
        self.assertEqual(prefilter.parse_time('2003249.691500001'), 2003249691500001)


class NativeRawTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            raw._helper()
        except raw.RawInputError as error:
            if os.environ.get('FG_RAW_REQUIRED'):
                raise
            raise unittest.SkipTest(str(error))

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='fg-native-raw-')
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / 'trace.dat'

    def decode(self, **options):
        self.path.write_bytes(container(**options))
        return inputs.read_lines([str(self.path)])[0]

    def test_raw_pid_projection_matches_batch_filter(self):
        for fixture in (dict(sched=True, retaddr=True, blocked_reason=True, lost=1),
                        dict(sched=True, sched_only=True, migrate_wait=True, wake_at_switch_out=True),
                        dict(kvm=True, repeated_child=True)):
            decoded = self.decode(**fixture)
            for pids in ([0], [42], [43, 57], [42, 57], [10000]):
                with self.subTest(fixture=fixture, pids=pids):
                    selection = prefilter.Filter(pids=pids)
                    projection = selection.raw_pid_selection(raw.FOCUS_MARKER)
                    expected, stats = prefilter.apply(decoded, selection)
                    actual, _ = inputs.read_lines([str(self.path)], raw_project=projection)
                    self.assertEqual(actual, expected)
                    self.assertEqual(projection.stats, stats)

    def test_raw_pid_projection_applies_to_gzip_and_binary_stdin_only(self):
        decoded = self.decode(sched=True, interleaved_task=True)
        recorded = self.path.read_bytes()
        path = self.path.with_suffix('.dat.gz')
        path.write_bytes(gzip.compress(recorded))
        selection = prefilter.Filter(pids=[42])
        expected, stats = prefilter.apply(decoded, selection)
        projection = selection.raw_pid_selection(raw.FOCUS_MARKER)
        self.assertEqual(inputs.read_lines([str(path)], raw_project=projection)[0], expected)
        self.assertEqual(projection.stats, stats)
        projection = selection.raw_pid_selection(raw.FOCUS_MARKER)
        with io.TextIOWrapper(io.BytesIO(recorded)) as stream, mock.patch.object(sys, 'stdin', stream):
            self.assertEqual(inputs.read_lines(['-'], raw_project=projection)[0], expected)
        self.assertEqual(projection.stats, stats)
        text = self.path.with_suffix('.txt')
        text.write_text('\n'.join(decoded) + '\n')
        projection = selection.raw_pid_selection(raw.FOCUS_MARKER)
        self.assertEqual(inputs.read_lines([str(text)], raw_project=projection)[0], decoded)
        self.assertIsNone(projection.stats)

    def test_streamed_wait_records_match_batch_selection(self):
        recording = container(sched=True, sched_only=True, migrate_wait=True, wake_at_switch_out=True, wait_search=True)
        self.path.write_bytes(recording)
        out, wake = len(recording) - 8192 + 16, len(recording) - 4096 + 16
        marked = raw.read_lines(str(self.path), focus=(f'0:{out}', f'1:{wake + 40}', f'1:{wake}'))
        out_marker, in_marker, wake_marker = raw.WAIT_MARKERS
        wake_index = marked.index(wake_marker)
        wake_row = marked[wake_index + 1]
        other_target = wake_row.replace('pid=42', 'pid=43')
        self.assertNotEqual(other_target, wake_row)
        identical_wake = wake_row.encode().decode()
        self.assertIsNot(identical_wake, wake_row)
        cases = {
            'migrated': marked,
            'other wake target': marked[:wake_index + 1] + [other_target] + marked[wake_index + 2:],
            'identical preceding wake': marked[:wake_index] + [identical_wake] + marked[wake_index:],
            'missing wake marker': [line for line in marked if line != wake_marker],
            'duplicate wake marker': marked + [wake_marker, identical_wake],
            'duplicate switch-out marker': marked + [out_marker],
            'missing switch-in row': [line for line in marked if line != in_marker] + [in_marker],
        }
        for case, rows in cases.items():
            for pids in ([42], [57], [42, 57], [99999]):
                with self.subTest(case=case, pids=pids):
                    selection = prefilter.Filter(pids=pids)
                    project = selection.raw_pid_selection(raw.FOCUS_MARKER, select_wait=True)
                    expected_rows = list(rows)
                    expected_records = raw.extract_wait_records(expected_rows)
                    expected, stats = prefilter.apply(expected_rows, selection)
                    actual = project(iter(rows))
                    self.assertEqual(actual, expected)
                    self.assertEqual(project.stats, stats)
                    for actual_row, expected_row in zip(actual, expected):
                        self.assertIs(actual_row, expected_row)
                    for actual_record, expected_record in zip(project.wait_records, expected_records):
                        self.assertIs(actual_record, expected_record)

    def test_tracecmd_forward_and_backward_lookups_match_sequential_reads(self):
        test_dir = Path(self.directory.name)
        executable = test_dir / 'tracecmd-seek'
        flags = shlex.split(subprocess.check_output(
            ['pkg-config', '--cflags', '--libs', 'libtracecmd', 'libtraceevent'], text=True))
        compiler = shlex.split(os.environ.get('CC', 'cc'))
        build = subprocess.run([*compiler, '-Wall', '-Wextra', str(Path(__file__).with_name('tracecmd_seek.c')),
                                '-o', str(executable), *flags], capture_output=True, text=True)
        self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
        for endian in ('<', '>'):
            with self.subTest(endian=endian):
                self.path.write_bytes(container(endian=endian, sched=True, sched_only=True,
                                                dense_wait_pages=4, dense_wait_cpus=4))
                result = subprocess.run([str(executable), str(self.path)], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_initial_timeline_range_keeps_enclosing_calls(self):
        data = timeline.build_timeline(self.decode()).to_data()
        names = [data['strings'][index] for index in data['cols']['name']]
        self.assertIn('root', names)
        child = names.index('child')
        start = sum(data['cols']['start'][:child + 1])
        stop = start + data['cols']['dur'][child]
        origin = data['t0']
        report = self.path.with_suffix('.html')
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config',
                   '--timeline', '--report-mode=single-windowed', '--output', str(report), str(self.path)]
        for scope, expected in ((f'{origin + start}ns:{origin + stop}ns', [start, stop]), ('fit', [])):
            with self.subTest(scope=scope):
                env = dict(os.environ, FG_REPORT_PROGRESS='1' if scope != 'fit' else '0')
                result = subprocess.run(command + [f'--initial-timeline-range={scope}'], env=env, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                stages = [line.split(':', 1)[1] for line in result.stderr.splitlines() if line.startswith('funcgraph-progress:')]
                self.assertEqual(stages, ['read', 'parse', 'timeline', 'render'] if scope != 'fit' else [])
                html = report.read_text()
                self.assertIn('data-default-view="timeline"', html)
                actual = helpers.json_script(html, 'tlData')
                self.assertEqual(actual['initial_range'], expected)
                self.assertEqual(actual['cols'], data['cols'])

    def test_initial_timeline_color_does_not_filter_binary_data(self):
        data = timeline.build_timeline(self.decode()).to_data()
        report = self.path.with_suffix('.html')
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config',
                   '--output', str(report), str(self.path)]
        for color in ('context', 'function', 'cpu'):
            with self.subTest(color=color):
                result = subprocess.run([*command, '--timeline', f'--initial-timeline-color={color}'],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                html = report.read_text()
                actual = helpers.json_script(html, 'tlData')
                self.assertIn('data-default-view="timeline"', html)
                self.assertEqual(actual['initial_color'], color)
                self.assertEqual(actual['cols'], data['cols'])
                self.assertEqual(actual['offcpu'], data['offcpu'])
        result = subprocess.run([*command, '--initial-timeline-color=cpu'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn('--initial-timeline-color requires --timeline', result.stderr)

    def test_initial_timeline_cpu_keeps_calls_from_all_entry_cpus(self):
        self.path.write_bytes(container(repeated_child=True))
        report = self.path.with_suffix('.html')
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config', '--timeline',
                   '--output', str(report), str(self.path)]
        subprocess.run(command, check=True, capture_output=True)
        baseline = helpers.json_script(report.read_text(), 'tlData')
        self.assertEqual(set(baseline['cols']['cpu']), {0, 1})
        subprocess.run([*command, '--initial-timeline-cpu=1'], check=True, capture_output=True)
        html = report.read_text()
        actual = helpers.json_script(html, 'tlData')
        self.assertIn('data-default-view="timeline"', html)
        self.assertEqual(actual.pop('initial_cpu'), 1)
        for model in (actual, baseline):
            model['stats'].pop('build_time')
        self.assertEqual(actual, baseline)
        invalid = subprocess.run([*command, '--initial-timeline-cpu=-1'], capture_output=True, text=True)
        self.assertEqual(invalid.returncode, 1)
        self.assertIn('nonnegative CPU number', invalid.stderr)

    def test_initial_timeline_depth_keeps_deeper_calls_and_waits(self):
        self.path.write_bytes(container(sched=True, blocked_reason=True))
        report = self.path.with_suffix('.html')
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config', '--timeline',
                   '--output', str(report), str(self.path)]
        subprocess.run(command, check=True, capture_output=True)
        baseline = helpers.json_script(report.read_text(), 'tlData')
        self.assertGreater(max(baseline['cols']['depth']), 0)
        self.assertTrue(baseline['offcpu'])
        subprocess.run([*command, '--initial-timeline-depth=0'], check=True, capture_output=True)
        html = report.read_text()
        actual = helpers.json_script(html, 'tlData')
        self.assertIn('data-default-view="timeline"', html)
        self.assertEqual(actual.pop('initial_depth'), 0)
        for model in (actual, baseline):
            model['stats'].pop('build_time')
        self.assertEqual(actual, baseline)

    def test_initial_raw_call_distinguishes_identical_entries_and_respects_filters(self):
        recording = container(tied_child_calls=3)
        self.path.write_bytes(recording)
        offset = len(recording) - 4096 + 16 + 44 + 2 * (44 + 52)
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config', '--timeline',
                   f'--initial-raw-call=0:{offset}', str(self.path)]
        report = self.path.with_suffix('.html')
        for flags in (['--report-mode=single-windowed'], ['--no-text-view'], ['--pid=42'], ['--notrace=^child$']):
            with self.subTest(flags=flags):
                result = subprocess.run([*command, '--output', str(report), *flags], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                html = report.read_text()
                self.assertIn('data-default-view="timeline"', html)
                self.assertNotIn(raw.FOCUS_MARKER, html)
                data = helpers.json_script(html, 'tlData')
                names = [data['strings'][index] for index in data['cols']['name']]
                if flags[0].startswith('--notrace'):
                    self.assertEqual(names, ['root', 'boundary'])
                    self.assertEqual(data['initial_call'], -1)
                    self.assertIn('selected raw call is not present', result.stderr)
                    self.assertIn('Selected call not included', html)
                else:
                    self.assertEqual(names, ['root', 'child', 'boundary', 'child'])
                    self.assertEqual(data['initial_call'], 3)
                    self.assertNotIn('id="fgSelectionNotice"', html)

    def test_initial_raw_wait_matches_exact_phase_after_cpu_migration(self):
        recording = container(sched=True, sched_only=True, migrate_wait=True, wake_at_switch_out=True, wait_search=True)
        self.path.write_bytes(recording)
        out, wake = len(recording) - 8192 + 16, len(recording) - 4096 + 16
        resume = wake + 40
        later_resume = out + 2 * 68
        report = self.path.with_suffix('.html')
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config', '--timeline', '--pid=42',
                   '--output', str(report), str(self.path)]
        for expected, selection, flags in (
                (0, f'0:{out},1:{resume},1:{wake},runnable', ['--report-mode=single-windowed']),
                (0, f'0:{out},1:{resume},1:{wake},off-cpu', ['--no-text-view']),
                (1, f'0:{out + 68},0:{later_resume},-,off-cpu', []),
                (-1, f'0:{out},1:{resume},1:{wake},runnable', ['--cpu=0']),
                (-1, f'0:{out},1:{resume},1:{wake},off-cpu', ['--time-range=1000000400ns:']),
                (-1, f'0:{out},0:{later_resume},1:{wake},runnable', []),
                (-1, f'0:{out},1:{resume},1:{wake + 4},runnable', [])):
            with self.subTest(selection=selection, flags=flags):
                result = subprocess.run([*command, f'--initial-raw-wait={selection}', *flags], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                html = report.read_text()
                self.assertTrue('data-default-view="timeline"' in html)
                self.assertFalse(any(marker in html for marker in raw.WAIT_MARKERS))
                data = helpers.json_script(html, 'tlData')
                self.assertEqual(data['initial_wait'], [expected, selection.rsplit(',', 1)[1]])
                self.assertEqual('selected raw wait is not present' in result.stderr, expected < 0)
                self.assertEqual('id="fgSelectionNotice"' in html, expected < 0)
                if expected == 0:
                    self.assertEqual(data['offcpu'][expected][6:8], [0, 1])
                    self.assertEqual(data['wake_ready'][0], [data['offcpu'][expected][1], data['offcpu'][expected][0], expected])
                    self.assertEqual(data['wakeups'], [])
                if expected == 1:
                    self.assertFalse(any(wake[-1] == expected for wake in data['wakeups']))

    def test_missing_selection_notice_survives_when_no_timeline_remains(self):
        self.path.write_bytes(container(sched=True, sched_only=True))
        report = self.path.with_suffix('.html')
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config', '--timeline',
                   '--pid=99999', '--output', str(report), str(self.path)]
        for option, label in (('--initial-raw-call=0:4112', 'call'),
                              ('--initial-raw-wait=0:4112,0:4220,0:4180,runnable', 'wait phase')):
            with self.subTest(option=option):
                result = subprocess.run([*command, option, '--report-mode=single-windowed'], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                html = report.read_text()
                self.assertIn(f'Selected {label} not included', html)
                self.assertNotIn('id="tlData"', html)
                result = subprocess.run([*command, option, '--no-text-view'], capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('Widen the export filters or include Text', result.stderr)
                self.assertEqual(report.read_text(), html)

    def test_timeline_only_keeps_the_model_without_parsing_text_rows(self):
        self.path.write_bytes(container(sched=True, retaddr=True, lost=2, blocked_reason=True))
        report = self.path.with_suffix('.html')
        command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config', '--timeline',
                   '--enable-fold', '--pid=42', '--initial-timeline-range=fit', '--output', str(report), str(self.path)]
        models = []
        for mode in ('--text-view', '--no-text-view'):
            result = subprocess.run([*command, mode], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            html = report.read_text()
            data = helpers.json_script(html, 'tlData')
            self.assertEqual(bool(data.pop('no_text', False)), mode == '--no-text-view')
            self.assertEqual('<span>Text omitted</span>' in html, mode == '--no-text-view')
            data['stats'].pop('build_time', None)
            models.append(data)
        self.assertEqual(models[0], models[1])

    def test_preempt_baselines_are_inferred_per_graph_record_kind(self):
        for endian in ('<', '>'):
            for width in (4, 8):
                for exit_depth in (0, 1):
                    with self.subTest(endian=endian, width=width, exit_depth=exit_depth):
                        lines = self.decode(endian=endian, width=width, exit_preempt=exit_depth,
                                            sched=True, wakeup_preempt=0)
                        data = timeline.build_timeline(lines).to_data()
                        self.assertEqual((data['preempt_base'], data['preempt_exit_base']), (1, exit_depth))
                        self.assertEqual([(flags >> timeline.F_PREEMPT_SHIFT) & 15
                                          for flags in data['cols']['flags']], [1, 1])
                        self.assertFalse(any(section[1] == timeline.SEC_PREEMPT for section in data['sections']))

    def test_raw_android_blocked_reason_preserves_symbol_and_io_wait(self):
        for width in (4, 8):
            with self.subTest(width=width):
                lines = self.decode(sched=True, blocked_reason=True, width=width)
                self.assertTrue(any('sched_blocked_reason: pid=42 iowait=1 caller=child' in line for line in lines), lines)
                data = timeline.build_timeline(lines).to_data()
                record = data['offcpu'][0]
                self.assertEqual(data['tasks'][record[0]]['pid'], 42)
                self.assertEqual(record[2] - record[1], 50)
                self.assertEqual(record[11], 1)
                self.assertTrue(data['strings'][record[10]].startswith('child'))

    def test_all_flag_bytes_and_depth_nibbles_match_linux_without_library_formatting(self):
        cases = [(flags, preempt) for flags in range(256) for preempt in DEPTH_BYTES]
        for endian in ('<', '>'):
            for width in (4, 8):
                for offset in range(0, len(cases), 32):
                    with self.subTest(endian=endian, width=width, offset=offset):
                        batch = cases[offset:offset + 32]
                        lines = self.decode(endian=endian, width=width, release='7.4.0-rc2',
                                            flag_cases=batch, args=False)
                        expected = [linux_latency(flags, preempt) for flags, preempt in batch]
                        actual = [match[1] for line in lines if (match := timeline.RE_LAT.search(line))]
                        self.assertEqual(actual, [latency for latency in expected for _ in range(2)])
                        data = timeline.build_timeline(lines).to_data()
                        self.assertEqual(data['n'], len(batch))
                        for flags, latency in zip(data['cols']['flags'], expected):
                            decoded, context = timeline.TimelineBuilder._lat_flags(latency)
                            self.assertEqual(flags & ~(timeline.F_LEAF | timeline.F_NULL_RET), decoded)
                            self.assertEqual(flags & timeline.F_CTX_MASK, context)

    def test_recorded_release_disambiguates_lazy_from_legacy_irq_support(self):
        for release, lazy in (('6.12.99', False), ('6.13.0-rc1', True),
                              ('6.18.56-v8-MY_CUSTOM_KERNEL+', True), ('7.4.0-rc2', True)):
            with self.subTest(release=release):
                cases = [(0x02, 0), (0x22, 0x42), (0xff, 0xff)]
                lines = self.decode(release=release, flag_cases=cases)
                self.assertEqual([match[1] for line in lines if (match := timeline.RE_LAT.search(line))],
                                 [linux_latency(flags, preempt, lazy) for flags, preempt in cases for _ in range(2)])

    def test_ambiguous_flag_bit_without_kernel_release_fails_instead_of_guessing(self):
        for release in (None, 'unknown'):
            with self.subTest(release=release):
                with self.assertRaisesRegex(raw.RawInputError, 'bit 0x02 without a recorded kernel release'):
                    self.decode(release=release, flag_cases=[(0x02, 0)])

    def test_raw_sidecar_preserves_the_single_file_timeline(self):
        self.path.write_bytes(container(sched=True, retaddr=True))
        single = Path(self.directory.name) / 'single.html'
        sidecar = Path(self.directory.name) / 'sidecar'
        offline = Path(self.directory.name) / 'auto-offline'
        automatic = Path(self.directory.name) / 'auto-sidecar'
        for output, mode, extra in [(single, 'single', []), (sidecar, 'sidecar', []),
                                    (offline, 'auto', ['--sidecar-threshold', '1000000000']),
                                    (automatic, 'auto', ['--sidecar-threshold', '0'])]:
            result = subprocess.run([sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config',
                                     '--timeline', '--report-mode', mode, *extra, '--output', str(output), str(self.path)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        descriptor = helpers.json_script((sidecar / 'index.html').read_text(), 'fgDataManifest')
        manifest_path = sidecar / descriptor['manifest']['file']
        manifest = json.loads(manifest_path.read_text())
        resource = manifest_path.parent / manifest['resources']['tlData']['file']
        actual = json.loads(resource.read_text())
        expected = helpers.json_script(single.read_text(), 'tlData')
        actual['stats'].pop('build_time', None)
        expected['stats'].pop('build_time', None)
        self.assertEqual(actual, expected)
        self.assertIn('fgText', manifest['resources'])

        for output in [sidecar, automatic]:
            with self.subTest(source_metadata=output.name):
                report = (output / 'index.html').read_text()
                descriptor = helpers.json_script(report, 'fgDataManifest')
                manifest_path = output / descriptor['manifest']['file']
                manifest = json.loads(manifest_path.read_text())
                index = json.loads((manifest_path.parent / manifest['resources']['fgTextIndex']['file']).read_text())
                self.assertEqual(index['version'], 5)
                self.assertTrue(all(len(row) == len(index['fields']) + 3 for row in index['rows']))
                sources = {str(row[0]): row[-1] for row in index['rows'] if row[-1] is not None}
                self.assertEqual(sources, {})
                self.assertEqual(sources, helpers.json_script(report, 'fgSrcLines'))
                self.assertIsNone(helpers.json_script(report, 'fgSrc'))
                self.assertEqual(helpers.json_script(report, 'fgSourceChunks'),
                                 {'version': 1, 'count': 0, 'chunk_size': 64})
                self.assertEqual(manifest['capabilities']['sources'], 'chunks-v1')
        embedded = helpers.json_script((offline / 'index.html').read_text(), 'tlData')
        embedded['stats'].pop('build_time', None)
        self.assertEqual(embedded, expected)
        descriptor = helpers.json_script((automatic / 'index.html').read_text(), 'fgDataManifest')
        manifest_path = automatic / descriptor['manifest']['file']
        manifest = json.loads(manifest_path.read_text())
        resource = manifest_path.parent / manifest['resources']['tlData']['file']
        actual = json.loads(resource.read_text())
        actual['stats'].pop('build_time', None)
        self.assertEqual(actual, expected)
        self.assertIn('fgText', manifest['resources'])

    def test_raw_source_index_preserves_resolved_source_pool_identities(self):
        self.path.write_bytes(container(sched=True, retaddr=True))
        kernel = helpers.FakeKernel()
        self.addCleanup(kernel.close)
        report, _ = kernel.run(str(self.path), '--timeline', '--func-links', '--report-mode', 'sidecar', out='resolved')
        output = Path(kernel.dir) / 'resolved'
        descriptor = helpers.json_script(report, 'fgDataManifest')
        manifest_path = output / descriptor['manifest']['file']
        manifest = json.loads(manifest_path.read_text())
        index = json.loads((manifest_path.parent / manifest['resources']['fgTextIndex']['file']).read_text())
        self.assertEqual(index['version'], 5)
        sources = {str(row[0]): row[-1] for row in index['rows'] if row[-1] is not None}
        self.assertTrue(sources)
        self.assertIn(0, sources.values())
        self.assertEqual(sources, helpers.json_script(report, 'fgSrcLines'))
        self.assertIsNone(helpers.json_script(report, 'fgSrc'))
        catalog = helpers.json_script(report, 'fgSourceChunks')
        pool = []
        for first in range(0, catalog['count'], catalog['chunk_size']):
            resource = manifest['resources']['fgSrc' + str(first)]
            pool.extend(json.loads((manifest_path.parent / resource['file']).read_text()))
        self.assertEqual(len(pool), catalog['count'])
        self.assertTrue(all(isinstance(pool[source], str) for source in sources.values()))
        embedded, _ = kernel.run(str(self.path), '--timeline', '--func-links', out='resolved.html')
        self.assertEqual(pool, helpers.json_script(embedded, 'fgSrc'))

    def test_endian_and_word_size(self):
        for endian in ('<', '>'):
            for width in (4, 8):
                with self.subTest(endian=endian, width=width):
                    lines = self.decode(endian=endian, width=width)
                    data = timeline.build_timeline(lines).to_data()
                    self.assertEqual(data['n'], 2)
                    self.assertEqual(data['cols']['dur'], [513, 209])
                    self.assertTrue(data['caps']['args'])
                    self.assertTrue(data['caps']['retval'])
                    self.assertIn('arg0=0x123, arg1=0x456', '\n'.join(lines))
                    self.assertIn('ret=0x' + format((1 << (width * 8)) - 2, 'x'), '\n'.join(lines))

    def test_raw_retaddr_variant(self):
        lines = self.decode(retaddr=True)
        self.assertIn('/* <-root+0x8/0x100 */', '\n'.join(lines))
        self.assertTrue(timeline.build_timeline(lines).to_data()['caps']['retaddr'])

    def test_module_symbol_ownership(self):
        lines = self.decode(module=True)
        self.assertIn('child [demo_mod](', '\n'.join(lines))
        data = timeline.build_timeline(lines).to_data()
        self.assertIn('demo_mod', data['strings'])

    def test_old_kernel_without_args_or_retval(self):
        data = timeline.build_timeline(self.decode(args=False, retval=False)).to_data()
        self.assertEqual(data['n'], 2)
        self.assertFalse(data['caps']['args'])
        self.assertFalse(data['caps']['retval'])

    def test_dynamic_argument_arrays(self):
        for width in (4, 8):
            with self.subTest(width=width):
                lines = self.decode(width=width, dynamic_args=True)
                self.assertIn('arg0=0x123, arg1=0x456', '\n'.join(lines))

    def test_scheduling_uses_exact_switch_and_wakeup_times(self):
        for endian in ('<', '>'):
            with self.subTest(endian=endian):
                data = timeline.build_timeline(self.decode(sched=True, endian=endian)).to_data()
                self.assertTrue(data['caps']['sched_events'])
                self.assertEqual(data['n'], 2)
                self.assertTrue(any(record[1:3] == [200, 250] for record in data['offcpu']))
                self.assertEqual(data['wakeups'], [])
                self.assertEqual(len(data['wake_ready']), 1)
                self.assertEqual(data['wake_ready'][0][0], 225)
                self.assertIn('D', data['strings'])

    def test_kvm_only_and_mixed_raw_keep_exact_events_and_separate_windows(self):
        for endian in ('<', '>'):
            for width in (4, 8):
                for only in (False, True):
                    with self.subTest(endian=endian, width=width, only=only):
                        lines = self.decode(kvm=True, kvm_only=only, endian=endian, width=width)
                        data = timeline.build_timeline(lines).to_data()
                        self.assertEqual(data['n'], 0 if only else 2)
                        self.assertEqual(len(data['kvm']['events']), 4)
                        self.assertEqual([record[3] for record in data['kvm']['intervals']], [0, 1, 0, 1])
                        self.assertEqual([record[2] - record[1] for record in data['kvm']['intervals'][:3]], [100] * 3)
                        self.assertEqual(data['kvm']['issues'], [])
                        self.assertIn('vcpu 4 reason CPUID rip 0x5678', data['strings'])

    def test_kvm_only_raw_cli_single_sidecar_and_no_text(self):
        self.path.write_bytes(container(kvm_only=True))
        for mode in ('single', 'sidecar'):
            for no_text in (False, True):
                with self.subTest(mode=mode, no_text=no_text):
                    destination = Path(self.directory.name) / f'kvm-{mode}-{no_text}'
                    command = [sys.executable, str(Path(helpers.ROOT) / 'funcgraph.py'), '--no-config',
                               str(self.path), '--timeline', '--no-btf', '--report-mode', mode,
                               '--output', str(destination)]
                    if no_text:
                        command.append('--no-text-view')
                    result = subprocess.run(command, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertIn('KVM: 4 events', result.stdout)
                    report = destination / 'index.html' if mode == 'sidecar' else destination
                    self.assertIn('id="timelineView"', report.read_text())

    def test_prefilter_balances_nanosecond_call_window(self):
        lines = self.decode()
        filtered, _ = prefilter.apply(lines, prefilter.Filter(
            pids=[42], graph=['child'], time_range='1.000000000:1.000000200'))
        data = timeline.build_timeline(filtered).to_data()
        self.assertEqual(data['n'], 1)
        self.assertEqual(data['cols']['dur'], [209])
        self.assertEqual(data['stats']['truncated'], 0)

    def test_loss_counts_and_unknown(self):
        for count in (3, -1):
            with self.subTest(count=count):
                data = timeline.build_timeline(self.decode(lost=count)).to_data()
                self.assertTrue(data['lost'])
                self.assertEqual(data['lost'][0][1], 3 if count == 3 else None)

    def test_unresolved_symbols_still_visible(self):
        lines = self.decode(symbols=False, args=False)
        self.assertIn('unresolved_0x1000() {', '\n'.join(lines))
        self.assertEqual(timeline.build_timeline(lines).to_data()['n'], 2)

    def test_bad_clock_and_depth_rejected(self):
        for options, message in [({'clock': 'counter'}, 'clock'),
                                 ({'bad_depth': True}, 'event fields')]:
            with self.subTest(options=options):
                with self.assertRaisesRegex(raw.RawInputError, message):
                    self.decode(**options)

    def test_truncated_container_rejected(self):
        self.path.write_bytes(container()[:-4000])
        with self.assertRaises(raw.RawInputError):
            raw.read_lines(str(self.path))

    def test_named_instance_missing_is_actionable(self):
        self.path.write_bytes(container())
        with self.assertRaisesRegex(raw.RawInputError, 'raw instance not found: absent'):
            inputs.read_lines([str(self.path)], raw_instance='absent')

    def test_only_recognized_instance_is_selected_automatically_when_top_is_empty(self):
        name = 'funcgraph-0123456789abcdef'
        baseline = self.decode()
        instance_lines = self.decode(instance=name, empty_top=True)
        self.assertNotEqual(instance_lines, baseline)
        self.assertEqual(self.decode(instance=name), baseline)
        self.assertEqual(raw.read_lines(str(self.path), instance=name), instance_lines)
        self.path.write_bytes(container(instance='other', empty_top=True))
        with self.assertRaisesRegex(raw.RawInputError, 'available --raw-instance other'):
            raw.read_lines(str(self.path))
        self.assertEqual(raw.read_lines(str(self.path), instance='other'), instance_lines)

    def test_actual_compressed_container_and_stdin(self):
        original = container()
        expected = None
        for suffix, compress in [('.gz', gzip.compress), ('.xz', lzma.compress),
                                 ('.bz2', bz2.compress)]:
            path = str(self.path) + suffix
            Path(path).write_bytes(compress(original))
            lines = inputs.read_lines([path])[0]
            if expected is None:
                expected = lines
            self.assertEqual(lines, expected)
        with mock.patch.object(sys, 'stdin', io.TextIOWrapper(io.BytesIO(original))):
            self.assertEqual(inputs.read_lines(['-'])[0], expected)

    def test_cli_decode_error_preserves_old_report(self):
        valid = self.path.with_name('valid.dat')
        valid.write_bytes(container())
        self.path.write_bytes(container()[:-4000])
        output = self.path.with_suffix('.html')
        for arguments in [[str(self.path)], [str(valid), '--compare', str(self.path)]]:
            with self.subTest(arguments=arguments):
                output.write_text('previous valid report')
                result = subprocess.run([sys.executable, os.path.join(helpers.ROOT, 'funcgraph.py'),
                                         '--no-config', '--timeline', '--output', str(output)] + arguments,
                                        capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('Error: cannot read', result.stderr)
                self.assertNotIn('Traceback', result.stderr)
                self.assertEqual(output.read_text(), 'previous valid report')

    def test_cli_raw_compare_and_export(self):
        self.path.write_bytes(container())
        output = self.path.with_suffix('.html')
        exported = self.path.with_suffix('.json')
        result = subprocess.run([sys.executable, os.path.join(helpers.ROOT, 'funcgraph.py'),
                                 '--no-config', '--timeline', '--enable-fold', '--compare', str(self.path),
                                 '--export', str(exported), '--output', str(output), str(self.path)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        report = output.read_text()
        self.assertEqual(helpers.json_script(report, 'tlData')['n'], 2)
        self.assertEqual(len(helpers.json_script(report, 'cmpData')['rows']), 2)
        self.assertTrue(exported.is_file())
