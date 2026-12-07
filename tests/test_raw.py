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
from test_capture_examples import shell_blocks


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
            options = arguments[2:]
            if index < 2:
                self.assertTrue(options[0].startswith('O='))
                self.assertEqual(options[0], calls[1][1][2])
                options = options[1:]
            if index % 2:
                self.assertEqual(options[:2], ['-W', ['libtraceevent', 'libtracefs', 'libtracecmd'][index // 2] + '.pc.template'])
        self.assertEqual((self.root / 'trace-cmd' / 'trace-input.c').read_text(), 'stock\n')

    def test_old_headers_fail_before_building_or_installing(self):
        result = self.run_build(FAIL_HEADERS='1')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Recent Linux UAPI headers', result.stderr)
        calls = self.calls()
        self.assertEqual(calls[0], ['cc', ['-I/custom/uapi', '-x', 'c', '-', '-fsyntax-only']])
        host_has_hwe = any(Path('/usr/src').glob('linux-hwe-*-headers-*/include/uapi/linux/btf.h'))
        self.assertEqual(len(calls), 2 if host_has_hwe else 1)
        if host_has_hwe:
            name, arguments = calls[1]
            self.assertEqual(name, 'cc')
            self.assertRegex(arguments[0], r'^-I.*/funcgraph-trace-cmd\.[^/]+/uapi$')
            self.assertEqual(arguments[1:], calls[0][1])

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

    @unittest.skipUnless(shutil.which('bash') and shutil.which('pkg-config'), 'bash or pkg-config not installed')
    def test_documented_decoder_check_rejects_missing_or_old_metadata(self):
        guide = Path(helpers.ROOT) / 'docs/raw-input.md'
        recipe, = [block for block in shell_blocks(guide) if 'pkg-config --print-errors' in block]
        environment = dict(os.environ, PKG_CONFIG_PATH='', PKG_CONFIG_LIBDIR=str(self.path.parent))

        def metadata(library, version):
            self.path.with_name(f'{library}.pc').write_text(
                f'Name: {library}\nDescription: Test library\nVersion: {version}\n', encoding='utf-8')

        def run():
            return subprocess.run(['bash', '-eu', '-c', recipe], env=environment,
                                  capture_output=True, text=True, timeout=10)

        metadata('libtracecmd', '1.4.0')
        metadata('libtraceevent', '1.9.0')
        metadata('libtracefs', '1.8.3')
        result = run()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('libtracecmd', result.stderr)

        metadata('libtracecmd', '1.5.0')
        self.path.with_name('libtracefs.pc').unlink()
        result = run()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('libtracefs', result.stderr)

        metadata('libtracefs', '1.8.3')
        result = run()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), ['1.5.0', '1.9.0', '1.8.3'])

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
                lines = self.decode(sched=True, endian=endian)
                data = timeline.build_timeline(lines).to_data()
                self.assertTrue(data['caps']['sched_events'])
                self.assertEqual(data['n'], 2)
                self.assertTrue(any(record[1:3] == [200, 250] for record in data['offcpu']))
                self.assertEqual(data['wakeups'], [])
                self.assertEqual(len(data['wake_ready']), 1)
                self.assertEqual(data['wake_ready'][0][0], 225)
                self.assertIn('D', data['strings'])
                wait = next(index for index, record in enumerate(data['offcpu']) if record[1:3] == [200, 250])
                _, switch_out, request, ready, resume = next(row for row in data['wait_evidence'] if row[0] == wait)
                self.assertEqual(request, 0)
                self.assertIn('prev_pid=42', lines[switch_out - 1])
                self.assertIn('sched_wakeup:', lines[ready - 1])
                self.assertIn('next_pid=42', lines[resume - 1])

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

    def test_context_event_alone_is_not_an_empty_recording_or_a_report(self):
        self.path.write_bytes(container(sched=True, blocked_reason=True, sched_only=True,
                                        blocked_reason_only=True))
        result = subprocess.run([raw._helper(), str(self.path)], capture_output=True, text=True, timeout=5)
        self.assertIn('sched_blocked_reason: pid=42', result.stdout)
        self.assertNotIn('sched_switch:', result.stdout)
        self.assertEqual(result.returncode, 1)
        self.assertIn('no function_graph or scheduling events or KVM events in selected buffer', result.stderr)

    def test_documented_clock_check_preserves_saved_clock_or_reports_rejection(self):
        root = Path(helpers.ROOT)
        recipe, = [block for block in shell_blocks(root / 'docs/raw-input.md') if '--output clock-check.html' in block]
        command, *args = shlex.split(recipe.replace('\\\n', ''))
        self.assertEqual(command, 'funcgraph')
        output = self.path.with_name('clock-check.html')
        for clock in ('mono', 'local', 'x86-tsc'):
            with self.subTest(clock=clock):
                self.path.write_bytes(container(clock=clock))
                result = subprocess.run([sys.executable, str(root / 'funcgraph.py'), *args], cwd=self.path.parent,
                                        capture_output=True, text=True, timeout=20)
                if clock == 'x86-tsc':
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn('unsupported raw trace clock: x86-tsc', result.stderr)
                    self.assertFalse(output.exists())
                else:
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    html = output.read_text(encoding='utf-8')
                    self.assertIn(f'clock={clock}</span>', html)
                    self.assertEqual(helpers.json_script(html, 'tlData')['n'], 2)
                    output.unlink()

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

    def test_documented_raw_recipes_open_a_recording_and_retry_a_named_buffer(self):
        root = Path(helpers.ROOT)
        recipes = [shlex.split(block) for block in shell_blocks(root / 'docs/raw-input.md')
                   if block.startswith('funcgraph ') and '--input-format raw' in block]
        convert, = [arguments[1:] for arguments in recipes if 'trace.html' in arguments]
        select, = [arguments[1:] for arguments in recipes if 'workload.html' in arguments]
        config = self.path.with_name('broken.ini')
        config.write_text('invalid INI\n', encoding='utf-8')
        env = dict(os.environ, FG_CONFIG=str(config), FG_PRESET='missing-target')

        def run(arguments):
            return subprocess.run([sys.executable, str(root / 'funcgraph.py'), *arguments],
                                  cwd=self.path.parent, env=env, capture_output=True, text=True, timeout=20)

        self.path.write_bytes(container(sched=True))
        result = run(convert)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        report = self.path.with_suffix('.html')
        alternate_report = self.path.with_name('workload.html')
        data = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
        self.assertEqual(data['n'], 2)
        self.assertTrue(data['offcpu'])

        self.path.write_bytes(container(sched=True, sched_only=True, instance='workload', empty_top=True))
        report.unlink()
        result = run(convert)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('no function_graph or scheduling events or KVM events in selected buffer', result.stderr)
        self.assertIn('available --raw-instance workload', result.stderr)
        self.assertFalse(report.exists())

        result = run(select[:-1] + ['absent'])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('raw instance not found: absent', result.stderr)
        self.assertNotIn('available --raw-instance', result.stderr)
        self.assertFalse(alternate_report.exists())

        result = run(select)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        data = helpers.json_script(alternate_report.read_text(encoding='utf-8'), 'tlData')
        self.assertEqual(data['n'], 0)
        self.assertTrue(data['offcpu'])

        self.path.write_bytes(container(sched=True, sched_in_instance=True, instance='workload'))
        result = run(convert)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        original = report.read_text(encoding='utf-8')
        data = helpers.json_script(original, 'tlData')
        self.assertEqual(data['n'], 2)
        self.assertFalse(data['offcpu'])
        self.assertNotIn('sched_switch:', original)
        result = run(select)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        selected = alternate_report.read_text(encoding='utf-8')
        self.assertEqual(report.read_text(encoding='utf-8'), original)
        self.assertIn('sched_switch:', selected)
        self.assertTrue(helpers.json_script(selected, 'tlData')['offcpu'])

    def test_documented_raw_auto_selection_overrides_only_the_configured_buffer(self):
        root = Path(helpers.ROOT)
        recipes = [[shlex.split(block) for block in shell_blocks(root / 'docs' / name)
                    if block.startswith('fgreport -o auto-buffer.html ')]
                   for name in ('raw-input.md', 'raw-input.cn.md')]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        self.path.write_bytes(container(sched=True, sched_in_instance=True, instance='workload'))
        config = self.path.with_name('config.ini')
        config.write_text('[fgreport]\npreset = same-trace\n[preset same-trace]\n'
                          'raw-instance = workload\ninitial-timeline-color = cpu\n', encoding='utf-8')
        env = dict(os.environ, FG_CONFIG=str(config), FG_PRESET='same-trace')
        for args, slices, sched in ((recipe[:-1], 0, True), (recipe, 2, False)):
            with self.subTest(args=args):
                result = subprocess.run([sys.executable, str(root / args[0]), *args[1:]], cwd=self.path.parent,
                                        env=env, capture_output=True, text=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                model = helpers.json_script(self.path.with_name('auto-buffer.html').read_text(encoding='utf-8'), 'tlData')
                self.assertEqual(model['n'], slices)
                self.assertEqual(bool(model['offcpu']), sched)
                self.assertEqual(model['initial_color'], 'cpu')

    def test_documented_raw_check_ignores_broken_config_and_retains_selected_events(self):
        root = Path(helpers.ROOT)
        reports = ('raw-check.html', 'raw-workload-check.html')
        recipes = [[shlex.split(block.replace('\\\n', '')) for block in shell_blocks(root / 'docs' / name)
                    if any(f'--output {report}' in block for report in reports)]
                   for name in ('raw-input.md', 'raw-input.cn.md')]
        self.assertEqual(*recipes)
        default, explicit = recipes[0]
        self.path.write_bytes(container(sched=True, sched_in_instance=True, instance='workload'))
        config = self.path.with_name('broken.ini')
        config.write_text('broken config contents\n', encoding='utf-8')
        env = dict(os.environ, FG_CONFIG=str(config))

        def generate(recipe, output, expected_slices):
            self.assertEqual(recipe[0], 'funcgraph')
            result = subprocess.run([sys.executable, str(root / 'funcgraph.py'), *recipe[1:]],
                                    cwd=self.path.parent, env=env, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn(f'Timeline: {expected_slices} slices', result.stdout)
            return self.path.with_name(output).read_text(encoding='utf-8')

        top = generate(default, reports[0], expected_slices=2)
        self.assertNotIn('data-event="sched_switch"', top)
        top_model = helpers.json_script(top, 'tlData')
        self.assertEqual(top_model['n'], 2)
        self.assertFalse(top_model['offcpu'])
        named = generate(explicit, reports[1], expected_slices=0)
        self.assertIn('data-event="sched_switch"', named)
        named_model = helpers.json_script(named, 'tlData')
        self.assertEqual(named_model['n'], 0)
        self.assertTrue(named_model['offcpu'])
        self.assertEqual(self.path.with_name('raw-check.html').read_text(encoding='utf-8'), top)
        self.assertEqual(config.read_text(encoding='utf-8'), 'broken config contents\n')

        self.assertNotIn('data-event="sched_wakeup"', top)
        self.assertIn('data-event="sched_wakeup"', named)
        without_wakeup = container(sched=True, sched_in_instance=True, instance='workload', record_wakeup=False)
        self.assertIn(b'name: sched_wakeup\n', without_wakeup)
        self.path.write_bytes(without_wakeup)
        top = generate(default, reports[0], expected_slices=2)
        named = generate(explicit, reports[1], expected_slices=0)
        self.assertIn('data-event="sched_switch"', named)
        self.assertNotIn('data-event="sched_wakeup"', top)
        self.assertNotIn('data-event="sched_wakeup"', named)
        self.assertEqual(self.path.read_bytes(), without_wakeup)

    def test_documented_raw_compare_selects_a_buffer_in_each_input(self):
        root = Path(helpers.ROOT)
        recipes = [[shlex.split(block.replace('\\\n', '')) for block in shell_blocks(root / 'docs' / name)
                    if block.startswith('funcgraph ') and '--compare before.dat' in block]
                   for name in ('raw-input.md', 'raw-input.cn.md')]
        self.assertEqual(*recipes)
        automatic, explicit = recipes[0]
        directory = self.path.parent
        baseline = directory / 'before.dat'
        current = directory / 'after.dat'
        config = directory / 'funcgraph.ini'
        config.write_text('not a valid INI file\n', encoding='utf-8')
        env = dict(os.environ, FG_CONFIG=str(config))

        def run(recipe):
            self.assertEqual(recipe[0], 'funcgraph')
            return subprocess.run([sys.executable, str(root / 'funcgraph.py'), *recipe[1:]], cwd=directory,
                                  env=env, capture_output=True, text=True, timeout=20)

        def report_path(recipe):
            return directory / recipe[recipe.index('--output') + 1]

        for recipe, base_name, current_name in (
            (automatic, 'funcgraph-0123456789abcdef', 'funcgraph-abcdef0123456789'),
            (explicit, 'workload', 'workload'),
        ):
            with self.subTest(base_name=base_name, current_name=current_name):
                baseline.write_bytes(container(instance=base_name, empty_top=True, child_duration=209))
                current.write_bytes(container(instance=current_name, empty_top=True, child_duration=339))
                result = run(recipe)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                report = report_path(recipe).read_text(encoding='utf-8')
                compare = helpers.json_script(report, 'cmpData')
                self.assertEqual(compare['names'], ['before.dat', 'after.dat'])
                self.assertEqual(helpers.json_script(report, 'tlData')['n'], 2)
                child, = [row for row in compare['rows'] if row[0] == 'child']
                self.assertEqual((child[1], child[2], child[6], child[7]), (1, 209, 1, 339))

        previous = report_path(explicit).read_bytes()
        baseline.write_bytes(container(instance='other-workload'))
        result = run(explicit)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('cannot read comparison input', result.stderr)
        self.assertIn('raw instance not found: workload', result.stderr)
        self.assertEqual(report_path(explicit).read_bytes(), previous)

        for recording in (baseline, current):
            recording.write_bytes(container(sched=True, sched_only=True))
        result = run(automatic)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        report = report_path(automatic).read_text(encoding='utf-8')
        self.assertTrue(helpers.json_script(report, 'tlData')['offcpu'])
        self.assertEqual(helpers.json_script(report, 'cmpData')['rows'], [])

    @unittest.skipUnless(shutil.which('bash') and shutil.which('mktemp'), 'needs Bash and mktemp')
    def test_documented_compare_checks_each_container_as_a_primary_input(self):
        root = Path(helpers.ROOT)
        recipes = [[block for block in shell_blocks(root / 'docs' / name) if 'Checking Base:' in block]
                   for name in ('raw-input.md', 'raw-input.cn.md')]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        work = self.path.parent / 'recordings with spaces'
        work.mkdir()
        (work / 'funcgraph').symlink_to(root / 'funcgraph.py')
        config = work / 'funcgraph.ini'
        broken = 'not a valid INI file\n'
        config.write_text(broken, encoding='utf-8')
        baseline = work / 'before.dat'
        current = work / 'after.dat'
        text = b'# tracer: function_graph\n1.000000 | 0) worker-42 |  3.000 us |  text_only();\n'
        base_raw = container(child_duration=209)
        current_raw = container(child_duration=339)
        env = dict(os.environ, PATH=os.pathsep.join((str(work), str(root), os.environ.get('PATH', ''))),
                   FG_CONFIG=str(config))

        def run(script):
            return subprocess.run(['bash', '-c', script], cwd=work, env=env,
                                  text=True, capture_output=True, timeout=30)

        baseline.write_bytes(text)
        current.write_bytes(current_raw)
        result = run('funcgraph --no-config --timeline --input-format raw '
                     '--compare before.dat --output mixed.html after.dat')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        mixed = helpers.json_script((work / 'mixed.html').read_text(encoding='utf-8'), 'cmpData')
        self.assertIn('text_only', {row[0] for row in mixed['rows']})

        for base_bytes, current_bytes, failed_side in ((text, current_raw, 'Base'), (base_raw, text, 'Current'),
                                                       (base_raw, current_raw, None)):
            with self.subTest(failed_side=failed_side):
                baseline.write_bytes(base_bytes)
                current.write_bytes(current_bytes)
                previous = set(work.glob('raw-compare.*'))
                result = run(recipe)
                directory, = set(work.glob('raw-compare.*')) - previous
                report = directory / 'compare.html'
                self.assertEqual(config.read_text(encoding='utf-8'), broken)
                self.assertEqual(baseline.read_bytes(), base_bytes)
                self.assertEqual(current.read_bytes(), current_bytes)
                if failed_side:
                    self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                    self.assertIn('raw input must be a trace-cmd trace.dat container', result.stderr)
                    checkpoint = [line for line in result.stdout.splitlines() if line.startswith('Checking ')]
                    self.assertTrue(checkpoint[-1].startswith(f'Checking {failed_side}: '), result.stdout)
                    self.assertFalse(report.exists())
                    continue
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn(f'Compare report: {report}', result.stdout)
                compare = helpers.json_script(report.read_text(encoding='utf-8'), 'cmpData')
                self.assertEqual(compare['names'], ['before.dat', 'after.dat'])
                child, = [row for row in compare['rows'] if row[0] == 'child']
                self.assertEqual((child[1], child[2], child[6], child[7]), (1, 209, 1, 339))
                for name, duration in (('base.html', 209), ('current.html', 339), ('compare.html', 339)):
                    data = helpers.json_script((directory / name).read_text(encoding='utf-8'), 'tlData')
                    self.assertIn(duration, data['cols']['dur'])

    @unittest.skipUnless(shutil.which('trace-cmd'), 'trace-cmd not installed')
    def test_documented_dump_command_lists_named_buffers_in_the_recording(self):
        root = Path(helpers.ROOT)
        command, = [shlex.split(block) for block in shell_blocks(root / 'docs/raw-input.md')
                    if block.startswith('trace-cmd dump --options ')]
        recording = container(instance='workload', sched=True, sched_in_instance=True)
        self.path.write_bytes(recording)
        result = subprocess.run(command, cwd=self.path.parent, capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('Option BUFFER', result.stdout)
        self.assertIn('"workload" [name]', result.stdout)
        self.assertEqual(self.path.read_bytes(), recording)

    def test_documented_scheduling_capture_can_be_reported_without_function_graph(self):
        root = Path(helpers.ROOT)
        recipe, = [shlex.split(block) for block in shell_blocks(root / 'docs/raw-input.md')
                   if block.startswith('fgreport ') and 'sched.html' in block]
        self.assertEqual(recipe[0], 'fgreport')
        recording = self.path.with_name('sched.dat')
        recording.write_bytes(container(sched=True, sched_only=True, waking_flags=0,
                                       instance='funcgraph-0123456789abcdef', empty_top=True))
        result = subprocess.run([sys.executable, str(root / recipe[0]), *recipe[1:]], cwd=recording.parent,
                                capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        html = recording.with_suffix('.html').read_text(encoding='utf-8')
        model = helpers.json_script(html, 'tlData')
        self.assertEqual(model['n'], 0)
        self.assertTrue(model['offcpu'])
        for event in ('sched_switch', 'sched_waking', 'sched_wakeup'):
            self.assertTrue(f'{event}:' in html, f'{event} missing from the rendered trace')

    def test_documented_pid_focus_preserves_cross_cpu_wait_evidence(self):
        root = Path(helpers.ROOT)
        recipes = [[block for block in shell_blocks(root / 'docs' / name) if 'sched-task.html' in block]
                   for name in ('raw-input.md', 'raw-input.cn.md')]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        full_command, focused_command = [shlex.split(line) for line in recipe.splitlines()]
        original = container(sched=True, sched_only=True, blocked_reason=True, sched_scale=1000,
                             migrate_wait=True, waking_flags=0)
        recording = self.path.with_name('sched.dat')
        recording.write_bytes(original)

        def render(command, *extra_flags):
            self.assertEqual(command[0], 'funcgraph')
            result = subprocess.run([sys.executable, str(root / 'funcgraph.py'), *command[1:], *extra_flags],
                                    cwd=recording.parent, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            destination = command[command.index('--output') + 1]
            html = recording.with_name(destination).read_text(encoding='utf-8')
            return html, helpers.json_script(html, 'tlData')

        def target_wait(model):
            wait, = (row for row in model['offcpu'] if model['tasks'][row[0]]['pid'] == 42)
            return wait

        _, full = render(full_command)
        html, focused = render(focused_command)
        wait = target_wait(focused)
        self.assertEqual(wait, target_wait(full))
        self.assertEqual(focused['t0'], full['t0'])
        self.assertEqual(wait[2] - wait[1], 50000)
        self.assertEqual(wait[6:8], [0, 1])
        ready, = focused['wake_ready']
        self.assertEqual(wait[2] - ready[0], 25000)
        for event, emitter in (('sched_waking', 43), ('sched_wakeup', 57)):
            row, = (line for line in html.split('<div class="line-container"')[1:]
                    if f'data-event="{event}"' in line)
            self.assertIn(f'data-pid="{emitter}"', row)
            self.assertIn(f'{event}: comm=worker pid=42', row)

        _, cut = render(focused_command, '--cpu', '0')
        self.assertIsNone(target_wait(cut)[2])
        self.assertEqual(cut['wake_ready'], [])
        _, viewport = render(focused_command, '--initial-timeline-cpu', '0')
        self.assertEqual(viewport['initial_cpu'], 0)
        self.assertEqual(target_wait(viewport), wait)
        self.assertEqual(viewport['wake_ready'], focused['wake_ready'])
        self.assertEqual(recording.read_bytes(), original)

    def test_documented_desktop_event_can_be_found_in_html(self):
        root = Path(helpers.ROOT)
        guides = root / 'integrations/kernelshark'
        demo = self.path.parent / 'Demo'
        demo.mkdir()
        (demo / 'wake-flow.dat').write_bytes(container(
            sched=True, sched_only=True, blocked_reason=True, sched_scale=1000,
            migrate_wait=True, waking_flags=0))
        recipes = []
        for guide in (guides / 'preview-guide.en.md', guides / 'preview-guide.md'):
            recipe, = [shlex.split(block) for block in shell_blocks(guide)
                       if 'copied-event.html' in block]
            recipes.append(recipe)
        self.assertEqual(*recipes)
        interpreter, script, *args = recipes[0]
        self.assertEqual((interpreter, script), ('python3', './funcgraph.py'))
        result = subprocess.run([sys.executable, str(root / script), *args], cwd=self.path.parent,
                                capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        html = (self.path.parent / 'copied-event.html').read_text(encoding='utf-8')
        model = helpers.json_script(html, 'tlData')
        self.assertEqual((model['mode'], model['t0']), ('abs', 1000200000))
        row, = [row for row in html.split('<div class="line-container"')[1:]
                if 'data-event="sched_waking"' in row and '>1.000222000</span>' in row]
        for field in ('data-cpu="0"', 'data-pid="43"', 'worker-43', 'sched_waking: comm=worker pid=42'):
            self.assertIn(field, row)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'mktemp', 'ln')), 'needs Bash and mktemp/ln')
    def test_documented_gzip_alias_preserves_the_original_and_rejects_truncation(self):
        root = Path(helpers.ROOT)
        guide = root / 'docs/raw-input.md'
        recipes = shell_blocks(guide)
        header, = [block for block in recipes if block.startswith('python3 - "recording.dat.gz"')]
        recipe, = [block for block in recipes if 'recording-checked.html' in block]
        source = self.path.with_name('received recording.dat')
        output = self.path.with_name('recording-checked.html')
        temporary = self.path.with_name('temporary files')
        temporary.mkdir()
        env = dict(os.environ, TMPDIR=str(temporary), FG_CONFIG=str(self.path.with_name('unused.ini')))
        launcher = shlex.join([sys.executable, str(root / 'fgreport')])
        command = recipe.replace('$PWD/recording.dat', f'$PWD/{source.name}').replace('fgreport ', launcher + ' ')
        check_header = header.replace('recording.dat.gz', source.name).replace('python3', shlex.quote(sys.executable), 1)

        def run(payload):
            source.write_bytes(payload)
            observed = subprocess.run(['bash', '-c', check_header], cwd=source.parent, env=env,
                                      capture_output=True, text=True, timeout=5)
            self.assertEqual(observed.returncode, 0, observed.stderr)
            self.assertEqual(observed.stdout.strip(), raw.MAGIC.hex(' '))
            result = subprocess.run(['bash', '-c', command], cwd=source.parent, env=env,
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(source.read_bytes(), payload)
            self.assertFalse(source.is_symlink())
            self.assertEqual(list(temporary.iterdir()), [])
            return result

        compressed = gzip.compress(container())
        result = run(compressed)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        previous = output.read_bytes()
        model = helpers.json_script(previous.decode('utf-8'), 'tlData')
        self.assertEqual([model['strings'][index] for index in model['cols']['name']], ['root', 'child'])

        result = run(compressed[:-8])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Compressed file ended', result.stderr)
        self.assertEqual(output.read_bytes(), previous)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'gzip')), 'needs Bash and gzip')
    def test_documented_diagnostic_distinguishes_gzip_container_and_capture_loss(self):
        root = Path(helpers.ROOT)
        reports = [[block for block in shell_blocks(root / 'docs' / name)
                    if 'recording-diagnostic.html' in block] for name in ('raw-input.cn.md', 'raw-input.md')]
        self.assertEqual(*reports)
        recipe, = reports[0]
        source = self.path.with_name('recording.dat.gz')
        output = self.path.with_name('recording-diagnostic.html')
        config = self.path.with_name('funcgraph.ini')
        config.write_text('broken = outside INI section\n', encoding='utf-8')
        env = dict(os.environ, FG_CONFIG=str(config), LC_ALL='C')
        launch = shlex.join([sys.executable, str(root / 'funcgraph.py')])
        command = f'funcgraph() {{ printf "converter invoked\\n"; {launch} "$@"; }}\n' + recipe
        recording = container(lost=3)
        compressed = gzip.compress(recording)
        cases = (
            ('truncated gzip', compressed[:-8], False, 'unexpected end of file'),
            ('truncated container', gzip.compress(recording[:128]), True,
             'invalid or unsupported trace-cmd container'),
            ('capture loss', compressed, True, None),
        )
        for label, payload, converted, error in cases:
            with self.subTest(label=label):
                source.write_bytes(payload)
                result = subprocess.run(['bash', '-c', command], cwd=source.parent, env=env,
                                        capture_output=True, text=True, timeout=20)
                self.assertEqual('converter invoked' in result.stdout, converted, result.stderr)
                self.assertEqual(source.read_bytes(), payload)
                if error:
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(error, result.stderr)
                    self.assertFalse(output.exists())
                else:
                    self.assertEqual(result.returncode, 0, result.stderr)
                    html = output.read_text(encoding='utf-8')
                    model = helpers.json_script(html, 'tlData')
                    (cpu, count, line_number), = model['lost']
                    self.assertEqual((cpu, count), (0, 3))
                    row, = [line for line in html.splitlines() if f'data-line-number="{line_number}"' in line]
                    self.assertIn('LOST 3 EVENTS', row)

    def test_actual_compressed_container_and_stdin(self):
        instance = 'workload'
        original = container(instance=instance, empty_top=True)
        self.path.write_bytes(original)
        expected = inputs.read_lines([str(self.path)], raw_instance=instance)[0]
        compressed_inputs = {'.gz': gzip.compress(original), '.xz': lzma.compress(original),
                             '.lzma': lzma.compress(original, format=lzma.FORMAT_ALONE),
                             '.bz2': bz2.compress(original)}
        for suffix, compressed in compressed_inputs.items():
            with self.subTest(suffix=suffix):
                path = str(self.path) + suffix
                Path(path).write_bytes(compressed)
                self.assertEqual(inputs.read_lines([path], raw_instance=instance)[0], expected)
        with io.TextIOWrapper(io.BytesIO(original)) as stdin, mock.patch.object(sys, 'stdin', stdin):
            self.assertEqual(inputs.read_lines(['-'], raw_instance=instance)[0], expected)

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
