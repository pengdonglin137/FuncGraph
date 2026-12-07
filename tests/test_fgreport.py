"""fgreport: presets, the composed funcgraph.py command, output naming, big-trace switch, real run."""
import errno
import gzip
import io
import json
import os
from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
import venv
from unittest import mock

import helpers

SCRIPT = os.path.join(helpers.ROOT, 'fgreport')


class FgreportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.env = dict(os.environ, FG_CONFIG=os.path.join(self.tmp.name, 'config.ini'))
        self.env.pop('FG_PRESET', None)

    def tearDown(self):
        self.tmp.cleanup()

    def run_fg(self, *args, check=True):
        p = subprocess.run([sys.executable, SCRIPT] + list(args), capture_output=True, text=True, env=self.env)
        if check:
            self.assertEqual(p.returncode, 0, p.stderr)
        return p

    def command(self, *args):
        """funcgraph.py arguments fgreport would run (dry run)."""
        line = [x for x in self.run_fg('-n', *args).stderr.splitlines() if 'funcgraph.py' in x][0]
        return shlex.split(line.split('funcgraph.py ', 1)[1])

    def test_resolver_defaults_follow_parsed_source_options(self):
        loader = SourceFileLoader('fgreport_resolver_test', SCRIPT)
        module = module_from_spec(spec_from_loader(loader.name, loader))
        loader.exec_module(module)
        vmlinux = os.path.join(self.tmp.name, 'vmlinux')
        split = ['--vmlinux', vmlinux, '--kernel-src', self.tmp.name]
        joined = [f'--vmlinux={vmlinux}', f'--kernel-src={self.tmp.name}']
        cases = (
            ('split', [], split, True, True, True),
            ('joined', [], joined, True, True, True),
            ('external', [], split + ['--use-external'], False, True, True),
            ('explicit fast', [], joined + ['--fast'], True, True, True),
            ('lite', ['--lite'], joined, False, False, False),
            ('no vmlinux', [], [], False, False, False),
        )
        with mock.patch.dict(os.environ, self.env, clear=True), \
                mock.patch.object(module, 'have', return_value=True), \
                mock.patch.object(module.subprocess, 'call', return_value=0) as launch, \
                mock.patch('sys.stderr'):
            for name, flags, source_options, fast, links, highlight in cases:
                with self.subTest(name=name):
                    self.assertEqual(module.cmd_report(['-P', *flags, 't.txt', '--', *source_options]), 0)
                    command = launch.call_args.args[0]
                    self.assertEqual(command.count('--fast'), int(fast))
                    self.assertEqual('--func-links' in command, links)
                    self.assertEqual('--highlight-code' in command, highlight)

    def test_init_presets_and_default(self):
        vml = os.path.join(self.tmp.name, 'vmlinux')
        open(vml, 'w').close()
        self.run_fg('init', 'a', '--vmlinux', vml, '--kernel-src', self.tmp.name, '--source-rev', 'HEAD', '--default')
        self.run_fg('init', 'b', '--vmlinux', vml, '--cross-compile', 'aarch64-linux-gnu-')
        out = self.run_fg('presets').stdout
        self.assertIn('* a', out)
        self.assertIn('  b', out)
        c = self.command('t.txt')
        self.assertEqual(c[c.index('--preset') + 1], 'a')          # default preset
        self.assertIn('--func-links', c)
        self.assertEqual(c[c.index('--output') + 1], 't.html')
        c = self.command('-p', 'b', 'dir/t.txt.gz')
        self.assertEqual(c[c.index('--preset') + 1], 'b')
        self.assertEqual(c[c.index('--output') + 1], 'dir/t.html')
        self.assertNotIn('--highlight-code', c)                     # preset b has no sources
        c = self.command('-P', '--lite', 't.txt')
        self.assertNotIn('--preset', c)
        self.assertNotIn('--func-links', c)
        p = self.run_fg('-p', 'zz', 't.txt', check=False)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("no preset 'zz'", p.stderr)

    def test_kernelshark_preset_service(self):
        with open(self.env['FG_CONFIG'], 'w', encoding='utf-8') as output:
            output.write('[fgreport]\npreset = alpha\n[default]\nno-btf = true\n'
                         '[preset alpha]\n[preset beta]\nvmlinux = /missing/vmlinux\n')
        inspect = {'op': 'inspect', 'function': 'child', 'return_site': 'root+0x8/0x100'}
        requests = [{'id': 0, 'op': 'presets'}, {'id': 1, **inspect},
                    {'id': 2, **inspect, 'preset': 'beta'}, {'id': 3, **inspect, 'preset': 'unknown'},
                    {'id': 4, **inspect, 'preset': ''}, {'id': 5, 'op': 'presets', 'capabilities': True}]
        process = subprocess.run([sys.executable, SCRIPT, '_kernelshark'], env=dict(self.env, FG_PRESET='beta'),
                                 input=''.join(json.dumps(request) + '\n' for request in requests),
                                 capture_output=True, text=True, timeout=10, check=True)
        catalog, default, selected, unknown, no_preset, extended = map(json.loads, process.stdout.splitlines())
        self.assertEqual(catalog, {'id': 0, 'presets': ['alpha', 'beta'], 'default': 'beta', 'config_path': self.env['FG_CONFIG']})
        self.assertEqual(default, {'id': 1, 'source': [], 'caller_source': []})
        self.assertEqual(selected, {'id': 2, 'source': [], 'caller_source': []})
        self.assertIn("preset 'unknown'", unknown['error'])
        self.assertEqual(no_preset, {'id': 4, 'source': [], 'caller_source': []})
        self.assertEqual(extended, {**catalog, 'id': 5, 'inline_sites': True})

    def test_kernelshark_inline_sites_validate_and_deduplicate(self):
        from fglib import kernelshark

        metadata = kernelshark.Metadata(self.env['FG_CONFIG'], None)
        self.addCleanup(metadata.close)
        first, second = 'caller+0x7/0x10', 'other+0x8/0x20'
        outer, inner = {'function': 'caller', 'inlined_by': False}, {'function': 'inlined', 'inlined_by': True}
        with mock.patch.object(metadata, 'lookup_source', side_effect=[[outer, inner], [outer]]) as lookup, \
                mock.patch.object(metadata, '_inspect_arguments') as btf:
            for invalid in [None, [], first, [0], [first, 'bad'], [first] * 17]:
                with self.subTest(sites=invalid), self.assertRaises(ValueError):
                    metadata.inline_sites({'sites': invalid})
            lookup.assert_not_called()
            self.assertEqual(metadata.inline_sites({'sites': [first, second, first]}),
                             {'sites': {first: [outer, inner], second: []}})
            self.assertEqual(lookup.call_args_list, [mock.call(first, include_code=False), mock.call(second, include_code=False)])
            btf.assert_not_called()

    def test_kernelshark_inline_sites_skip_source_code_and_retry_lookup_errors(self):
        try:
            import fastfaddr2line as resolver
        except ImportError:
            self.skipTest('pyelftools is not installed')
        from fglib import kernelshark

        image = Path(self.tmp.name) / 'vmlinux'
        image.touch()
        Path(self.env['FG_CONFIG']).write_text(f'[default]\nvmlinux = {image}\n', encoding='utf-8')
        metadata = kernelshark.Metadata(self.env['FG_CONFIG'], None)
        self.addCleanup(metadata.close)
        broken, healthy = mock.Mock(), mock.Mock()
        broken.query.side_effect = OSError('fixture resolver failed')
        healthy.query.return_value = ['inlined at inlined.h:9', '(inlined by) caller at caller.c:13']
        site = 'caller+0x2/0x10'
        with mock.patch.object(resolver, 'Addr2Line', side_effect=[broken, healthy]), \
                mock.patch.object(resolver, 'load_elf_data', return_value=({}, {}, None)), \
                mock.patch.object(resolver, 'find_matching_symbol', return_value=(32, '.text', 34)), \
                mock.patch.object(resolver, 'print_source_code') as print_source:
            failed = metadata.inline_sites({'sites': [site]})
            self.assertEqual(failed['sites'], {})
            self.assertIn('fixture resolver failed', failed['error'])
            frames = metadata.inline_sites({'sites': [site]})['sites'][site]
            self.assertEqual([frame['function'] for frame in frames], ['inlined', 'caller'])
            self.assertTrue(all(not frame['code'] for frame in frames))
            print_source.assert_not_called()
            self.assertEqual(metadata.lookup_source(site), [])
            print_source.assert_called_once()
            self.assertEqual(healthy.query.call_count, 2)

    def test_kernelshark_argument_progress(self):
        from fglib import kernelshark

        request = {'op': 'inspect', 'function': 'child', 'arguments': 1}
        requests = [{'id': 1, **request}, {'id': 2, 'progress': True, **request},
                    {'id': 3, 'progress': True, **request}]
        arguments = {'prototype': 'int child(int fd)', 'argument_names': ['fd'], 'argument_count': 1}
        source = [{'location': 'child at child.c:42', 'line': 42}]
        output = io.StringIO()
        snapshots = []

        def lookup(*_args):
            snapshots.append([json.loads(line) for line in output.getvalue().splitlines()])
            if len(snapshots) == 3:
                raise OSError('source resolver failed')
            return source

        with mock.patch('sys.stdin', [json.dumps(item) for item in requests]), mock.patch('sys.stdout', output), \
                mock.patch.object(kernelshark.Metadata, '_inspect_arguments', return_value=arguments), \
                mock.patch.object(kernelshark.Metadata, 'lookup_source', side_effect=lookup):
            kernelshark.serve(lambda: self.env['FG_CONFIG'], lambda: None)

        final = {'source': source, **arguments}
        first = {'id': 1, **final}
        early = {'id': 2, 'phase': 'arguments', **arguments}
        second = {'id': 2, **final}
        early_failure = {'id': 3, 'phase': 'arguments', **arguments}
        self.assertEqual(snapshots, [[], [first, early], [first, early, second, early_failure]])
        self.assertEqual([json.loads(line) for line in output.getvalue().splitlines()],
                         [first, early, second, early_failure, {'id': 3, 'error': 'source resolver failed'}])

    def test_kernelshark_arguments_without_source(self):
        from fglib import kernelshark

        request = {'id': 1, 'op': 'inspect', 'function': 'child', 'arguments': 1,
                   'call_site': 'root+0x8/0x100', 'progress': True, 'include_source': False}
        arguments = {'prototype': 'int child(int fd)', 'argument_names': ['fd']}
        output = io.StringIO()
        with mock.patch('sys.stdin', [json.dumps(request)]), mock.patch('sys.stdout', output), \
                mock.patch.object(kernelshark.Metadata, '_inspect_arguments', return_value=arguments), \
                mock.patch.object(kernelshark.Metadata, 'lookup_source') as source:
            kernelshark.serve(lambda: self.env['FG_CONFIG'], lambda: None)
        source.assert_not_called()
        self.assertEqual([json.loads(line) for line in output.getvalue().splitlines()],
                         [{'id': 1, 'source_deferred': True, **arguments}])

    def test_kernelshark_definition_without_cached_caller_source(self):
        from fglib import kernelshark

        request = {'op': 'inspect', 'function': 'child', 'call_site': 'root+0x7/0x100'}
        requests = [{'id': 1, 'include_caller_source': False, **request}, {'id': 2, **request}]
        definition = [{'location': 'child at child.c:42', 'line': 42}]
        caller = [{'location': 'helper at root.c:10', 'line': 10}]
        output = io.StringIO()
        with mock.patch('sys.stdin', [json.dumps(item) for item in requests]), mock.patch('sys.stdout', output), \
                mock.patch.object(kernelshark.Metadata, '_inspect_arguments', return_value={}), \
                mock.patch.object(kernelshark.Metadata, 'lookup_source', side_effect=[definition, definition, caller]) as source:
            kernelshark.serve(lambda: self.env['FG_CONFIG'], lambda: None)
        self.assertEqual(source.call_args_list, [mock.call('child+0x0/0x1', True),
                                                mock.call('child+0x0/0x1', True), mock.call(request['call_site'])])
        self.assertEqual([json.loads(line) for line in output.getvalue().splitlines()],
                         [{'id': 1, 'source': definition}, {'id': 2, 'source': definition, 'caller_source': caller}])

    def test_kernelshark_source_frames(self):
        from fglib.kernelshark import source_frames

        frames = source_frames('f+0x0/0x12:\nf at file.c:52\n 51 \t\tint x;\n'
                               '>52<\t\treturn x < 2;\n(inlined by) main at root.c:3\n')
        self.assertEqual([frame['line'] for frame in frames], [52, 3])
        self.assertEqual([frame['file'] for frame in frames], ['file.c', 'root.c'])
        self.assertIn('return</span> x &lt;', frames[0]['code'][1][1])
        self.assertTrue(frames[0]['code'][0][1].startswith('    '))
        self.assertEqual(frames[1]['code'], [])

        listing = '\n'.join(f'{">" if line == 13 else " "}{line}{"<" if line == 13 else " "}\tline {line}'
                            for line in range(1, 26))
        frames = source_frames('caller at fs/read write.c:13\n' + listing +
                               '\nroot at /unknown/root.c:25\nother at kernel/other.c:0\n',
                               'https://github.com/torvalds/linux/blob/v6.18')
        self.assertEqual(frames[0]['url'], 'https://github.com/torvalds/linux/blob/v6.18/fs/read%20write.c#L13')
        self.assertEqual(frames[0]['file'], 'fs/read write.c')
        self.assertEqual([line[0] for line in frames[0]['code']], list(range(1, 26)))
        self.assertNotIn('url', frames[1])
        self.assertNotIn('url', frames[2])

    def test_kernelshark_source_browser_matches_report_preset(self):
        from fglib.cli import parse_args
        from fglib.kernelshark import Metadata, source_frames

        path = self.env['FG_CONFIG']
        with open(path, 'w', encoding='utf-8') as output:
            output.write('[preset github]\nsource-browser-rev = v6.18\n'
                         '[preset elixir]\nsource-browser = elixir\nsource-browser-rev = v6.18\n'
                         '[preset vendor]\nsource-browser = elixir\n'
                         'base-url = https://github.com/vendor/linux/blob/trace-build\n')
        for preset, prefix in (
            ('github', 'https://github.com/torvalds/linux/blob/v6.18'),
            ('elixir', 'https://elixir.bootlin.com/linux/v6.18/source'),
            ('vendor', 'https://github.com/vendor/linux/blob/trace-build'),
        ):
            with self.subTest(preset=preset):
                metadata = Metadata(path, preset)
                self.addCleanup(metadata.close)
                report = parse_args(['--config', path, '--preset', preset, 'trace.dat'])
                self.assertEqual(metadata.base_url, report.base_url)
                frame, = source_frames('caller at fs/read write.c:18\n', metadata.base_url)
                self.assertEqual(frame['url'], prefix + '/fs/read%20write.c#L18')
                self.assertEqual(frame['code'], [])

    def test_kernelshark_reuses_symbols_and_recovers_source_worker(self):
        try:
            import fastfaddr2line as resolver
        except ImportError:
            self.skipTest('pyelftools is not installed')
        from fglib import kernelshark

        image = os.path.join(self.tmp.name, 'vmlinux')
        with open(image, 'w'), open(self.env['FG_CONFIG'], 'w', encoding='utf-8') as config_file:
            config_file.write(f'[preset test]\nvmlinux = {image}\nkernel-src = {self.tmp.name}\n'
                              'path-prefix = /build/kernel\nentry-offset = 4\nno-btf = true\nsource-browser-rev = v6.18\n')
        with open(os.path.join(self.tmp.name, 'fixture.c'), 'w', encoding='utf-8') as source:
            source.write('int caller(void) {\n    return 1;\n}\n')
        old, replacement, after_idle = mock.Mock(), mock.Mock(), mock.Mock()
        old.query.side_effect = [['child at /build/kernel/fixture.c:1'], TimeoutError()]
        replacement.query.return_value = ['caller at /build/kernel/fixture.c:2']
        after_idle.query.return_value = ['other at /build/kernel/fixture.c:3']
        with mock.patch.object(resolver, 'Addr2Line', side_effect=[old, replacement, after_idle]) as start, \
                mock.patch.object(resolver, 'load_elf_data', return_value=({}, {}, None)) as load, \
                mock.patch.object(resolver, 'find_matching_symbol', side_effect=[(16, '.text', 20), (32, '.text', 40),
                                                                                (32, '.text', 40), (48, '.text', 52)]) as match, \
                mock.patch.object(kernelshark, 'Timer') as timer, \
                mock.patch.object(kernelshark.time, 'monotonic', return_value=800.0) as clock:
            metadata = kernelshark.Metadata(self.env['FG_CONFIG'], 'test')
            self.addCleanup(metadata.close)
            request = {'function': 'child', 'call_site': 'caller+0x7/0x10', 'return_site': 'caller+0x8/0x10'}
            first = metadata.inspect(request)
            self.assertEqual(first['source'][0]['location'], 'child at fixture.c:1')
            self.assertEqual(first['caller_source'], [])
            self.assertIn('timed out', first['error'])
            self.assertEqual([call.args[0] for call in old.query.call_args_list], [20, 40])
            old.close.assert_called_once()
            second = metadata.inspect(request)
            self.assertNotIn('error', second)
            self.assertEqual(second['source'], first['source'])
            caller = second['caller_source'][0]
            self.assertEqual(caller['location'], 'caller at fixture.c:2')
            self.assertEqual(caller['url'], 'https://github.com/torvalds/linux/blob/v6.18/fixture.c#L2')
            self.assertIn('return</span>', caller['code'][1][1])
            self.assertEqual([call.kwargs['entry_offset'] for call in match.call_args_list], [4, 0, 0])
            self.assertEqual([call.args[1] for call in match.call_args_list], [0, 7, 7])
            self.assertEqual(start.call_count, 2)
            replacement.query.assert_called_once_with(40)
            interval, expire, args = timer.call_args.args
            clock.return_value += interval + 0.1
            expire(*args)
            replacement.close.assert_called_once()
            self.assertEqual(metadata.inspect(request), second)
            self.assertEqual(start.call_count, 2)
            self.assertEqual(metadata.inspect({'function': 'other'})['source'][0]['line'], 3)
            self.assertEqual(start.call_count, 3)
            load.assert_called_once_with(image)
            metadata.close()
            after_idle.close.assert_called_once()

    def test_kernelshark_missing_preset_symbolizer_can_be_retried(self):
        import fastfaddr2line as resolver
        from fglib.kernelshark import Metadata

        image = Path(self.tmp.name) / 'vmlinux'
        image.touch()
        path = Path(self.env['FG_CONFIG'])
        path.write_text(f'[preset test]\nvmlinux = {image}\nllvm = -20\n', encoding='utf-8')
        replacement = mock.Mock()
        replacement.query.return_value = ['child at /build/child.c:2']
        unavailable = FileNotFoundError(errno.ENOENT, 'not installed', 'llvm-addr2line-20')
        with mock.patch.dict(os.environ, self.env, clear=True), \
                mock.patch.object(resolver, 'Addr2Line', side_effect=[unavailable, replacement]) as start, \
                mock.patch.object(resolver, 'load_elf_data', return_value=({}, {}, None)), \
                mock.patch.object(resolver, 'find_matching_symbol', return_value=(16, '.text', 16)), \
                mock.patch.object(Metadata, '_inspect_arguments', return_value={'prototype': 'int child(void)'}):
            metadata = Metadata(str(path), 'test')
            try:
                self.assertEqual(metadata.environment['LLVM'], self.env.get('LLVM', '-20'))
                result = metadata.inspect({'function': 'child'})
                self.assertIn('llvm-addr2line-20', result['error'])
                self.assertEqual(result['prototype'], 'int child(void)')
                self.assertEqual(result['source'], [])
                result = metadata.inspect({'function': 'child'})
                self.assertNotIn('error', result)
                self.assertEqual(result['source'][0]['line'], 2)
                self.assertEqual(start.call_count, 2)
            finally:
                metadata.close()

    def test_kernelshark_closes_each_preset_session(self):
        from fglib import kernelshark

        requests = [{'id': index, 'op': 'inspect', 'preset': preset}
                    for index, preset in enumerate(('one', 'one', 'two'))]
        stdin = ''.join(json.dumps(request) + '\n' for request in requests)
        sessions = [mock.Mock(), mock.Mock()]
        for session in sessions:
            session.inspect.return_value = {}
        with mock.patch.object(kernelshark, 'Metadata', side_effect=sessions) as metadata, \
                mock.patch('sys.stdin', stdin.splitlines()), mock.patch('sys.stdout'):
            kernelshark.serve(lambda: self.env['FG_CONFIG'], lambda: None)
        self.assertEqual([call.args[1] for call in metadata.call_args_list], ['one', 'two'])
        self.assertEqual([session.inspect.call_count for session in sessions], [2, 1])
        for session in sessions:
            session.close.assert_called_once()

    def test_passthrough_and_large_offline_default(self):
        command = self.command('t.txt', '--', '--pid', '7')
        self.assertEqual(command[-4:], ['--pid', '7', '--', 't.txt'])
        big = os.path.join(self.tmp.name, 'big.txt')
        with open(big, 'w') as output:
            output.write('x\n' * 150001)
        command = self.command(big)
        self.assertNotIn('--no-text-view', command)
        self.assertNotIn('--report-mode', command)
        self.assertNotIn('--no-text-view', self.command(big, '--text'))
        self.assertIn('--no-text-view', self.command(big, '--', '--no-text-view'))

    def test_large_trace_legacy_guard_requires_explicit_single_mode(self):
        trace = os.path.join(self.tmp.name, 'big.txt')
        with open(trace, 'w') as output:
            output.write('x\n' * 150001)
        for options in [('--report-mode', 'single'), ('--', '--report-mode', 'single')]:
            with self.subTest(options=options):
                self.assertIn('--no-text-view', self.command(trace, *options))
                self.assertNotIn('--no-text-view', self.command('--text', trace, *options))
        command = self.command(trace, '--report-mode', 'single', '--', '--text-view')
        self.assertIn('--text-view', command)
        self.assertNotIn('--no-text-view', command)

    def test_cli_text_view_overrides_source_only_preset(self):
        from fglib.cli import parse_args, validate_args

        with open(self.env['FG_CONFIG'], 'w', encoding='utf-8') as output:
            output.write('[preset alpha]\nno_text_view = true\nkeep-source = true\n')
        trace = os.path.join(self.tmp.name, 'trace.dat')
        with open(trace, 'wb'):
            pass
        argv = ['--config', self.env['FG_CONFIG'], '--preset', 'alpha', '--timeline', trace]
        configured = parse_args(argv)
        self.assertTrue(configured.no_text_view and configured.keep_source)
        args = parse_args([*argv, '--report-mode=single-windowed', '--text-view'])
        validate_args(args)
        self.assertFalse(args.no_text_view or args.keep_source)

    def test_directory_modes_preserve_text_and_choose_stable_output_names(self):
        big = os.path.join(self.tmp.name, 'big.txt')
        with open(big, 'w') as output:
            output.write('x\n' * 150001)
        for mode in ['auto', 'sidecar']:
            for options in [('--report-mode', mode, '--sidecar-threshold', '100'),
                            ('--', '--report-mode', mode, '--sidecar-threshold', '100')]:
                with self.subTest(mode=mode, options=options):
                    command = self.command(big, *options)
                    self.assertEqual(command[command.index('--output') + 1], os.path.splitext(big)[0] + '.report')
                    self.assertNotIn('--no-text-view', command)
                    self.assertIn('--sidecar-threshold', command)
        command = self.command('--report-mode', 'auto', '--sidecar-threshold', '100', '-')
        self.assertEqual(command[command.index('--output') + 1], 'stdin.report')

    def test_directory_mode_preset_and_explicit_single_override(self):
        self.run_fg('init', 'auto', '--report-mode', 'auto', '--sidecar-threshold', '100', '--default')
        command = self.command('t.txt')
        self.assertEqual(command[command.index('--output') + 1], 't.report')
        command = self.command('t.txt', '--report-mode', 'single')
        self.assertEqual(command[command.index('--output') + 1], 't.html')
        command = self.command('t.txt', '--report-mode', 'sidecar', '--', '--report-mode', 'single')
        self.assertEqual(command[command.index('--output') + 1], 't.html')
        command = self.command('t.txt', '--', '--no-config')
        self.assertEqual(command[command.index('--output') + 1], 't.html')
        alternate = os.path.join(self.tmp.name, 'alternate.ini')
        with open(alternate, 'w') as output:
            output.write('[default]\nreport-mode = single\n[preset auto]\nreport-mode = sidecar\n')
        command = self.command('t.txt', '--', '--config', alternate)
        self.assertEqual(command[command.index('--output') + 1], 't.report')
        command = self.command('-P', 't.txt', '--', '--config', alternate)
        self.assertEqual(command[command.index('--output') + 1], 't.html')

    def test_single_windowed_preserves_text_and_defaults_to_html(self):
        trace = os.path.join(self.tmp.name, 'big.txt')
        with open(trace, 'w') as output:
            output.write('x\n' * 150001)
        command = self.command(trace, '--report-mode', 'single-windowed')
        self.assertEqual(command[command.index('--output') + 1], os.path.splitext(trace)[0] + '.html')
        self.assertNotIn('--no-text-view', command)

    def test_single_windowed_gzip_flag_is_forwarded_without_changing_output_mode(self):
        command = self.command('-P', 't.txt', '--report-mode', 'single-windowed', '--windowed-compression', 'gzip')
        self.assertEqual(command[command.index('--windowed-compression') + 1], 'gzip')
        self.assertEqual(command[command.index('--output') + 1], 't.html')

    def test_gzip_flag_rejected_for_non_windowed_mode(self):
        trace = os.path.join(self.tmp.name, 'trace.txt')
        with open(trace, 'w') as output:
            output.write('# tracer: function_graph\n 0) 1.000 us | leaf();\n')
        result = self.run_fg('-P', trace, '--windowed-compression', 'gzip', check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('gzip with --report-mode single-windowed', result.stderr)

    def test_directory_open_runs_loopback_viewer_instead_of_file_url(self):
        loader = SourceFileLoader('fgreport_test', SCRIPT)
        module = module_from_spec(spec_from_loader(loader.name, loader))
        loader.exec_module(module)
        for mode in ['sidecar', 'auto']:
            with self.subTest(mode=mode), mock.patch.dict(os.environ, self.env, clear=True), \
                    mock.patch.object(module.subprocess, 'call', return_value=0), \
                    mock.patch.object(module.webbrowser, 'open') as offline, \
                    mock.patch('fglib.viewer.main', return_value=0) as viewer:
                result = module.cmd_report(['-P', '--open', 't.txt', '--', '--report-mode', mode,
                                            '--sidecar-threshold', '0', '--output', 'actual report'])
                self.assertEqual(result, 0)
                viewer.assert_called_once_with(['actual report', '--open'])
                offline.assert_not_called()

    def test_real_auto_report_can_keep_text_or_defer_it(self):
        for threshold, external in [('0', True), ('1000000000', False)]:
            with self.subTest(threshold=threshold):
                output = os.path.join(self.tmp.name, 'auto-' + threshold)
                result = self.run_fg('-P', '--report-mode', 'auto', '--sidecar-threshold', threshold,
                                     '-o', output, helpers.fixture('pi4_sched'))
                with open(os.path.join(output, 'index.html'), encoding='utf-8') as entry:
                    html = entry.read()
                self.assertEqual('id="fgDataManifest"' in html, external)
                self.assertIn('Automatic report mode: ' + ('sidecar' if external else 'single'), result.stdout)

    def test_source_browser_preset_and_passthrough(self):
        self.run_fg('init', 'links', '--base-url', 'https://legacy.test/src')
        self.run_fg('init', 'links', '--source-browser', 'github', '--source-browser-rev', 'v7.2', '--default')
        config_path = self.env['FG_CONFIG']
        with open(config_path, encoding='utf-8') as source:
            preset = source.read()
        self.assertIn('source-browser = github', preset)
        self.assertIn('source-browser-rev = v7.2', preset)
        self.assertNotIn('base-url', preset)
        command = self.command('t.txt', '--', '--source-browser', 'elixir', '--source-browser-rev', 'v6.18')
        self.assertEqual(command[command.index('--source-browser') + 1], 'elixir')
        self.assertEqual(command[command.index('--source-browser-rev') + 1], 'v6.18')

    def test_forwarded_path_lists_end_before_trace_inputs(self):
        from fglib.cli import parse_args

        modules = str(Path(self.tmp.name) / 'module dir with spaces')
        traces = ['first trace.txt', 'second trace.txt']
        for flag, attribute in (('--module-dirs', 'module_dirs'), ('--module-srcs', 'module_srcs'),
                                ('--path-prefix', 'path_prefix'), ('--btf', 'btf')):
            for separator in ([], ['--']):
                with self.subTest(flag=flag, separator=separator):
                    command = self.command('-P', *traces, '--', '--no-config', flag, modules, *separator)
                    parsed = parse_args(command)
                    self.assertEqual(getattr(parsed, attribute), [modules])
                    self.assertEqual(parsed.ftrace_file, traces)

    def test_forwarded_path_list_keeps_stdin_and_generates_report(self):
        modules = Path(self.tmp.name) / 'module dir with spaces'
        modules.mkdir()
        report = Path(self.tmp.name) / 'stdin report.html'
        with open(helpers.fixture('pi4_sched'), 'rb') as trace:
            result = subprocess.run([sys.executable, SCRIPT, '-P', '-o', str(report), '-', '--',
                                     '--no-config', '--module-dirs', str(modules)], stdin=trace,
                                    capture_output=True, text=True, env=self.env, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('id="tlData"', report.read_text(encoding='utf-8'))

    def test_raw_binary_is_not_counted_as_text_lines(self):
        path = os.path.join(self.tmp.name, 'trace.dat')
        with open(path, 'wb') as output:
            output.write(b'\x17\x08Dtracing' + b'\n' * 150001)
        command = self.command(path, '--', '--input-format', 'raw')
        self.assertNotIn('--no-text-view', command)
        self.assertIn('--input-format', command)

    def test_uftrace_directory_does_not_need_positional_trace_or_executable(self):
        capture = os.path.join(self.tmp.name, 'recording.data')
        os.mkdir(capture)
        command = self.command('-P', '--uftrace', capture)
        self.assertEqual(command[command.index('--uftrace') + 1], capture)
        self.assertEqual(command[command.index('--output') + 1], capture + '.html')
        self.assertNotIn('--uftrace-bin', command)
        self.assertNotIn('--no-text-view', command)
        command = self.command('-P', '--uftrace', capture, '--uftrace-bin', '/custom/uftrace')
        self.assertEqual(command[command.index('--uftrace-bin') + 1], '/custom/uftrace')
        for arguments in [[], ['--uftrace', capture, 'trace.txt']]:
            with self.subTest(arguments=arguments):
                result = self.run_fg(*arguments, check=False)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('supply trace file(s) or --uftrace', result.stderr)

    def test_real_report(self):
        out = os.path.join(self.tmp.name, 'r.html')
        self.run_fg('-P', '-o', out, helpers.fixture('pi4_sched'))
        with open(out, encoding='utf-8') as f:
            html = f.read()
        self.assertIn('id="tlData"', html)
        self.assertIn('id="filterInput"', html)

    def test_installed_report_does_not_shadow_stdlib_pathlib(self):
        workspace = Path(self.tmp.name)
        environment = {key: value for key, value in self.env.items()
                       if key not in ('PYTHONHOME', 'PYTHONPATH', 'PYTHONSAFEPATH')}
        virtualenv = workspace / 'venv'
        venv.create(virtualenv, symlinks=True)
        python = virtualenv / 'bin' / 'python'
        site_packages = Path(subprocess.check_output(
            [str(python), '-I', '-c', 'import sysconfig; print(sysconfig.get_path("purelib"))'],
            text=True).strip())
        root = Path(helpers.ROOT)
        for name in ('fglib', 'assets'):
            (site_packages / name).symlink_to(root / name, target_is_directory=True)
        shutil.copy2(root / 'funcgraph.py', site_packages)
        launcher = virtualenv / 'bin' / 'fgreport'
        shutil.copy2(SCRIPT, launcher)
        (site_packages / 'pathlib.py').write_text(
            'raise ImportError("legacy pathlib backport shadowed the standard library")\n', encoding='utf-8')

        result = subprocess.run([str(python), str(launcher), '-P', helpers.fixture('pi4_sched'), '-o', 'report.html'],
                                cwd=workspace, env=environment, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('id="tlData"', (workspace / 'report.html').read_text(encoding='utf-8'))


class KernelSharkLaunchTest(unittest.TestCase):
    desktop_id = 'io.github.pengdonglin137.FuncGraph.KernelShark'
    trace_mime = 'application/x-funcgraph-trace-cmd'

    def setUp(self):
        from fglib.raw import MAGIC

        temporary = tempfile.TemporaryDirectory(prefix='funcgraph launch ')
        self.addCleanup(temporary.cleanup)
        self.home = Path(temporary.name)
        self.checkout = self.home / 'FuncGraph tree'
        self.source = self.checkout / 'build/kernelshark'
        self.program = self.source / 'bin/kernelshark'
        self.program.parent.mkdir(parents=True)
        self.program.write_text(
            '#!/usr/bin/env python3\n'
            'import json, os, sys\n'
            'keys = ("FG_CONFIG", "FG_PRESET", "FUNCGRAPH_KERNELSHARK_NO_PRESET", "FUNCGRAPH_FGREPORT",\n'
            '        "FUNCGRAPH_KERNELSHARK_PRESET_OVERRIDE", "LD_LIBRARY_PATH", "QT_PLUGIN_PATH",\n'
            '        "QT_QPA_PLATFORM_PLUGIN_PATH", "QT_QPA_PLATFORM")\n'
            'print(json.dumps([sys.argv[1:], {key: os.getenv(key) for key in keys}]))\n',
            encoding='utf-8')
        self.program.chmod(0o755)
        self.plugin = self.source / 'lib/plugin-funcgraph.so'
        self.plugin.parent.mkdir()
        self.plugin.touch()
        self.launcher = self.checkout / 'fgreport'
        self.launcher.touch()
        self.trace = self.home / '-capture with spaces.bin'
        self.trace.write_bytes(MAGIC)
        self.config = self.home / 'presets.ini'
        self.config.touch()
        self.env = dict(os.environ, FG_CONFIG=self.config.name, FG_PRESET='from-env')
        self.env.pop('FUNCGRAPH_KERNELSHARK_NO_PRESET', None)
        self.env.pop('FUNCGRAPH_KERNELSHARK_PRESET_OVERRIDE', None)
        self.env.pop('FUNCGRAPH_FGREPORT', None)
        self.data_home = self.home / 'desktop data'
        self.env['XDG_DATA_HOME'] = str(self.data_home)
        self.env['XDG_CONFIG_HOME'] = str(self.home / 'desktop config')

    def use_fake_desktop_tools(self, mime_status=0, include_desktop=True):
        tools = self.home / 'desktop tools'
        tools.mkdir()
        (tools / 'python3').symlink_to(sys.executable)
        for name, status in [('update-mime-database', mime_status), ('update-desktop-database', 0)]:
            if not include_desktop and name == 'update-desktop-database':
                continue
            tool = tools / name
            tool.write_text(f'#!/bin/sh\nexit {status}\n', encoding='utf-8')
            tool.chmod(0o755)
        self.env['PATH'] = str(tools)

    def run_launch(self, *args):
        return subprocess.run(
            [sys.executable, SCRIPT, 'kernelshark', '--checkout', str(self.checkout), *args],
            cwd=self.home, env=self.env, capture_output=True, text=True)

    def launched(self, *args):
        process = self.run_launch(*args)
        self.assertEqual(process.returncode, 0, process.stderr)
        return json.loads(process.stdout)

    def installed_launcher(self, name='installed'):
        location = self.home / name
        location.mkdir(parents=True)
        (location / 'fglib').mkdir()
        for name in ('fgreport', 'fglib/__init__.py', 'fglib/constants.py', 'fglib/raw.py'):
            shutil.copyfile(Path(helpers.ROOT) / name, location / name)

        def launch(*args):
            return subprocess.run([sys.executable, '-E', str(location / 'fgreport'), 'kernelshark', *args],
                                  cwd=self.home, env=self.env, capture_output=True, text=True)

        return launch, location

    def test_opens_binary_trace_and_passes_absolute_config_and_preset(self):
        self.env['FUNCGRAPH_KERNELSHARK_NO_PRESET'] = '1'
        selected = self.home / 'other config.ini'
        selected.touch()
        args, env = self.launched('-p', 'latest', '--config', selected.name, '--', self.trace.name)
        self.assertEqual(args, ['-i', str(self.trace)])
        self.assertEqual(env['FG_CONFIG'], str(selected))
        self.assertEqual(env['FG_PRESET'], 'latest')
        self.assertIsNone(env['FUNCGRAPH_KERNELSHARK_NO_PRESET'])
        self.assertEqual(env['FUNCGRAPH_KERNELSHARK_PRESET_OVERRIDE'], '1')
        self.assertEqual(env['FUNCGRAPH_FGREPORT'], str(self.checkout / 'fgreport'))

    def test_empty_launch_keeps_environment_and_no_preset_overrides_it(self):
        (self.home / 'trace.dat').write_bytes(self.trace.read_bytes())
        args, env = self.launched()
        self.assertEqual(args, ['--start-page'])
        self.assertEqual(env['FG_PRESET'], 'from-env')
        self.assertEqual(env['FG_CONFIG'], str(self.config))
        self.assertIsNone(env['FUNCGRAPH_KERNELSHARK_PRESET_OVERRIDE'])
        self.env['FUNCGRAPH_FGREPORT'] = '/custom/fgreport'
        self.env['FUNCGRAPH_KERNELSHARK_PRESET_OVERRIDE'] = '1'
        args, env = self.launched('-P')
        self.assertEqual(args, ['--start-page'])
        self.assertIsNone(env['FG_PRESET'])
        self.assertEqual(env['FUNCGRAPH_KERNELSHARK_NO_PRESET'], '1')
        self.assertIsNone(env['FUNCGRAPH_KERNELSHARK_PRESET_OVERRIDE'])
        self.assertEqual(env['FUNCGRAPH_FGREPORT'], '/custom/fgreport')

    def test_restore_session_is_an_explicit_launch_action(self):
        (self.home / 'trace.dat').write_bytes(self.trace.read_bytes())
        args, env = self.launched('--restore-last-session', '--no-preset')
        self.assertEqual(args, ['-l'])
        self.assertEqual(env['FUNCGRAPH_KERNELSHARK_NO_PRESET'], '1')
        for other, message in [((self.trace.name,), 'does not take a trace file'),
                               (('--install-desktop',), 'not allowed with argument'),
                               (('--uninstall-desktop',), 'not allowed with argument')]:
            with self.subTest(other=other):
                process = self.run_launch('--restore-last-session', *other)
                self.assertEqual(process.returncode, 2, process.stderr)
                self.assertIn(message, process.stderr)

    def test_opens_named_session_with_explicit_preset(self):
        session = self.home / '内核 workspace.json'
        session.write_text('{}', encoding='utf-8')
        args, env = self.launched('--session', session.name, '--preset', 'my kernel')
        self.assertEqual(args, ['-s', str(session)])
        self.assertEqual(env['FG_PRESET'], 'my kernel')
        self.assertEqual(env['FUNCGRAPH_KERNELSHARK_PRESET_OVERRIDE'], '1')
        for extra, message in [((self.trace.name,), 'does not take a trace file'),
                               (('--restore-last-session',), 'not allowed with argument'),
                               (('--install-desktop',), 'not allowed with argument'),
                               (('--uninstall-desktop',), 'not allowed with argument')]:
            with self.subTest(extra=extra):
                process = self.run_launch('--session', session.name, *extra)
                self.assertEqual(process.returncode, 2, process.stderr)
                self.assertIn(message, process.stderr)

    def test_invalid_input_gives_actionable_error_without_launching(self):
        text = self.home / 'trace.txt'
        text.write_text('not a binary trace', encoding='utf-8')
        for args, message in [((text.name,), 'Use fgreport --open'),
                              (('missing.dat',), 'Not a trace file'),
                              (('--session', 'missing.json'), 'Cannot read KernelShark session'),
                              (('--session', '.'), 'Cannot read KernelShark session'),
                              (('--config', 'missing.ini'), 'Cannot read config'),
                              (('-p', 'latest', '-P'), 'not allowed with argument')]:
            with self.subTest(args=args):
                process = self.run_launch(*args)
                self.assertEqual(process.returncode, 2, process.stderr)
                self.assertEqual(process.stdout, '')
                self.assertIn(message, process.stderr)

    def test_missing_bundle_points_to_checkout_or_build(self):
        self.plugin.unlink()
        process = self.run_launch()
        self.assertEqual(process.returncode, 2)
        self.assertIn('pass --checkout DIR', process.stderr)
        self.assertIn('FuncGraph-Desktop-Preview-linux-x86_64.tar.gz', process.stderr)
        self.assertIn('./start TRACE.dat', process.stderr)
        self.assertIn('./start --app --install-desktop', process.stderr)
        build = self.checkout / 'integrations/kernelshark/build.sh'
        build.parent.mkdir(parents=True)
        build.touch()
        process = self.run_launch()
        self.assertEqual(process.returncode, 2)
        self.assertIn('Build it first: bash', process.stderr)
        self.assertIn(str(build), process.stderr)

    def test_capture_preflight_validates_bundle_and_config_without_starting_the_gui(self):
        process = self.run_launch('--check-launch')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(process.stdout, '')
        process = self.run_launch('--check-launch', '--config', 'missing.ini')
        self.assertEqual(process.returncode, 2)
        self.assertIn('Cannot read config', process.stderr)
        self.plugin.unlink()
        process = self.run_launch('--check-launch')
        self.assertEqual(process.returncode, 2)
        self.assertIn('Bundled KernelShark is unavailable', process.stderr)

    @unittest.skipUnless(sys.platform.startswith('linux'), 'needs Linux execve behavior')
    def test_preflight_separates_missing_execute_permission_from_invalid_executable_format(self):
        self.program.chmod(0o644)
        process = self.run_launch('--check-launch')
        self.assertEqual(process.returncode, 2)
        self.assertIn('Bundled KernelShark is unavailable', process.stderr)
        self.assertTrue(self.program.is_file())
        self.program.write_bytes(b'Not an executable\x00')
        self.program.chmod(0o755)
        process = self.run_launch('--check-launch')
        self.assertEqual((process.returncode, process.stdout, process.stderr), (0, '', ''))
        process = self.run_launch()
        self.assertEqual(process.returncode, 2)
        self.assertIn('Cannot start KernelShark: [Errno 8]', process.stderr)

    def test_migration_requires_rebuilding_instead_of_using_the_old_patch_build(self):
        old_bundle = self.checkout / 'build/kernelshark-upstream/current/source'
        old_bundle.parent.mkdir(parents=True)
        self.source.rename(old_bundle)
        build = self.checkout / 'integrations/kernelshark/build.sh'
        build.parent.mkdir(parents=True)
        build.touch()

        process = self.run_launch('--check-launch')
        self.assertEqual(process.returncode, 2)
        self.assertIn('Build it first: bash', process.stderr)
        self.assertIn(str(build), process.stderr)

        shutil.copytree(old_bundle, self.source)
        process = self.run_launch('--check-launch')
        self.assertEqual(process.returncode, 0, process.stderr)

    def test_desktop_registration_enables_installed_launcher_from_any_directory(self):
        self.use_fake_desktop_tools(include_desktop=False)
        launch, _ = self.installed_launcher()
        missing = launch()
        self.assertEqual(missing.returncode, 2, missing.stderr)
        self.assertIn('--install-desktop', missing.stderr)

        process = self.run_launch('--install-desktop', '--no-preset')
        self.assertEqual(process.returncode, 0, process.stderr)
        process = launch('--check-launch')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(process.stdout, '')
        process = launch('--', self.trace.name)
        self.assertEqual(process.returncode, 0, process.stderr)
        args, env = json.loads(process.stdout)
        self.assertEqual(args, ['-i', str(self.trace)])
        self.assertEqual(env['FUNCGRAPH_FGREPORT'], str(self.launcher))
        self.assertEqual(env['FG_PRESET'], 'from-env')
        self.assertIsNone(env['FUNCGRAPH_KERNELSHARK_NO_PRESET'])

        process = launch('--uninstall-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        missing = launch()
        self.assertEqual(missing.returncode, 2, missing.stderr)
        self.assertNotIn('registered checkout (', missing.stderr)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'mktemp', 'rmdir', 'env')),
                         'needs Bash, mktemp, rmdir and env')
    def test_documented_installed_check_excludes_registered_desktop(self):
        reference = Path(helpers.ROOT) / 'integrations/kernelshark/README.md'
        recipe, = [block for block in helpers.shell_blocks(reference) if 'XDG_DATA_HOME="$data_home"' in block]
        launch, location = self.installed_launcher('clean venv/bin')
        (location / 'fgreport').chmod(0o755)
        (location / 'python3').symlink_to(sys.executable)
        env = dict(self.env, VIRTUAL_ENV=str(location.parent),
                   PATH=str(location) + os.pathsep + os.environ.get('PATH', ''),
                   FG_CONFIG=str(self.home / 'missing.ini'))
        registration = self.data_home / 'funcgraph/kernelshark-checkout'
        registration.parent.mkdir(parents=True)
        registered = str(self.checkout) + '\n'
        registration.write_text(registered, encoding='utf-8')

        ordinary = launch('--check-launch')
        self.assertEqual(ordinary.returncode, 0, ordinary.stderr)
        self.assertEqual(ordinary.stdout, '')

        def verify(status, stdout='', error=''):
            result = subprocess.run(['bash', '-c', recipe], cwd=self.home, env=env, text=True,
                                    capture_output=True, timeout=5)
            self.assertEqual(result.returncode, status, result.stdout + result.stderr)
            self.assertEqual(result.stdout.strip(), stdout)
            if error:
                self.assertIn(error, result.stderr)
            self.assertEqual(registration.read_text(encoding='utf-8'), registered)

        verify(2, error='The Python wheel does not include KernelShark')
        runtime = location / 'fglib/_native/kernelshark'
        shutil.copytree(self.source, runtime)
        verify(0, stdout='Found KernelShark launch files in this installation')
        (runtime / 'lib/plugin-funcgraph.so').unlink()
        verify(2, error='its KernelShark runtime is incomplete')
        incomplete = launch('--check-launch')
        self.assertEqual(incomplete.returncode, 2, incomplete.stderr)
        self.assertIn('its KernelShark runtime is incomplete', incomplete.stderr)
        explicit = launch('--checkout', str(self.checkout), '--check-launch')
        self.assertEqual(explicit.returncode, 0, explicit.stderr)
        self.assertEqual(registration.read_text(encoding='utf-8'), registered)

    def test_checkout_precedence_and_recovery_from_a_moved_registration(self):
        self.use_fake_desktop_tools()
        launch, location = self.installed_launcher()
        process = self.run_launch('--install-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        moved = self.home / 'moved checkout'
        self.checkout.rename(moved)

        missing = launch()
        self.assertEqual(missing.returncode, 2, missing.stderr)
        self.assertIn(f'The registered checkout ({self.checkout}) is missing', missing.stderr)
        self.assertIn('./start --app --install-desktop', missing.stderr)
        explicit = launch('--checkout', str(moved), '--restore-last-session')
        self.assertEqual(explicit.returncode, 0, explicit.stderr)
        self.assertEqual(json.loads(explicit.stdout)[0], ['-l'])

        build = location / 'integrations/kernelshark/build.sh'
        build.parent.mkdir(parents=True)
        build.touch()
        (location / 'build').symlink_to(moved / 'build', target_is_directory=True)
        local = launch()
        self.assertEqual(local.returncode, 0, local.stderr)
        self.assertEqual(json.loads(local.stdout)[1]['FUNCGRAPH_FGREPORT'], str(location / 'fgreport'))

        process = launch('--checkout', str(moved), '--install-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        build.unlink()
        process = launch()
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(json.loads(process.stdout)[1]['FUNCGRAPH_FGREPORT'], str(moved / 'fgreport'))

    def test_malformed_registered_checkout_does_not_resolve_a_relative_path(self):
        launch, _ = self.installed_launcher()
        registration = self.data_home / 'funcgraph/kernelshark-checkout'
        registration.parent.mkdir(parents=True)
        for value in (self.checkout.name, str(self.checkout) + '\nextra', ''):
            with self.subTest(value=value):
                registration.write_text(value + '\n', encoding='utf-8')
                process = launch()
                self.assertEqual(process.returncode, 2, process.stderr)
                self.assertIn('expected one absolute path', process.stderr)
                self.assertIn('--install-desktop', process.stderr)

    def test_desktop_troubleshooting_matches_launcher_errors_before_trace_read(self):
        launch, location = self.installed_launcher()
        reference = Path(helpers.ROOT) / 'integrations/kernelshark'
        headings = {
            'preview-guide.en.md': 'Read the installed fgreport error',
            'preview-guide.md': '按已安装的 fgreport 报错排查',
        }
        sections = {guide: (reference / guide).read_text(encoding='utf-8')
                    .split(f'\n### {heading}\n', 1)[1].split('\n### ', 1)[0]
                    for guide, heading in headings.items()}
        missing_trace = self.home / 'missing recording.dat'
        missing_checkout = self.home / 'moved desktop archive'

        def verify(fragment, *args):
            with self.subTest(fragment=fragment):
                result = launch(*args, str(missing_trace))
                self.assertEqual((result.returncode, result.stdout), (2, ''), result.stderr)
                self.assertNotIn('Not a trace file', result.stderr)
                self.assertIn(fragment, result.stderr.replace(f'({missing_checkout})', '(…)'))
                for guide, section in sections.items():
                    self.assertIn(f'`{fragment}`', section, guide)

        verify('The Python wheel does not include KernelShark')
        registration = self.data_home / 'funcgraph/kernelshark-checkout'
        registration.parent.mkdir(parents=True)
        registration.write_text(f'{missing_checkout}\n', encoding='utf-8')
        verify('The registered checkout (…) is missing or incomplete')
        registration.write_text('relative path\n', encoding='utf-8')
        verify('Cannot read registered KernelShark checkout:')
        (location / 'fglib/_native/kernelshark').mkdir(parents=True)
        verify('its KernelShark runtime is incomplete')
        build = self.checkout / 'integrations/kernelshark/build.sh'
        build.parent.mkdir(parents=True)
        build.touch()
        self.plugin.unlink()
        verify('Build it first:', '--checkout', str(self.checkout))

    def test_extracted_desktop_bundle_ignores_stale_registration_and_host_qt_paths(self):
        launch, location = self.installed_launcher()
        registration = self.data_home / 'funcgraph/kernelshark-checkout'
        registration.parent.mkdir(parents=True)
        registration.write_text(str(self.home / 'missing checkout') + '\n', encoding='utf-8')
        shutil.copytree(self.checkout / 'build', location / 'build')
        (location / 'build/kernelshark/bin/qt.conf').touch()
        host_paths = ('LD_LIBRARY_PATH', 'QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH')
        self.env.update({variable: str(self.home / 'host qt') for variable in host_paths}, QT_QPA_PLATFORM='xcb')
        process = launch(self.trace.name)
        self.assertEqual(process.returncode, 0, process.stderr)
        args, env = json.loads(process.stdout)
        self.assertEqual(args, ['-i', str(self.trace)])
        self.assertEqual(env['FUNCGRAPH_FGREPORT'], str(location / 'fgreport'))
        self.assertEqual(env['QT_QPA_PLATFORM'], 'xcb')
        for variable in host_paths:
            self.assertIsNone(env[variable], variable)
        _, env = self.launched(self.trace.name)
        for variable in host_paths:
            self.assertEqual(env[variable], self.env[variable], variable)

    def test_native_wheel_opens_trace_without_registration(self):
        launch, location = self.installed_launcher()
        registration = self.data_home / 'funcgraph/kernelshark-checkout'
        registration.parent.mkdir(parents=True)
        registration.write_text('broken registration\n', encoding='utf-8')
        runtime = location / 'fglib/_native/kernelshark'
        shutil.copytree(self.source, runtime)
        (runtime / 'bin/qt.conf').touch()
        self.use_fake_desktop_tools()

        process = launch(self.trace.name)
        self.assertEqual(process.returncode, 0, process.stderr)
        args, env = json.loads(process.stdout)
        self.assertEqual(args, ['-i', str(self.trace)])
        self.assertEqual(env['FUNCGRAPH_FGREPORT'], str(location / 'fgreport'))

        process = launch('--install-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        entry = self.data_home / 'applications' / f'{self.desktop_id}.desktop'
        self.assertNotIn('--checkout', entry.read_text())
        self.assertEqual(registration.read_text(), 'broken registration\n')

        process = launch('--checkout', str(self.checkout), self.trace.name)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(json.loads(process.stdout)[1]['FUNCGRAPH_FGREPORT'], str(self.checkout / 'fgreport'))

    def extracted_desktop(self):
        _, package = self.installed_launcher('FuncGraph-Desktop-Preview')
        shutil.copytree(self.checkout / 'build', package / 'build')
        (package / 'build/kernelshark/bin/qt.conf').touch()
        start = package / 'start'
        integration = Path(helpers.ROOT) / 'integrations/kernelshark'
        shutil.copyfile(integration / 'preview-start.sh', start)
        start.chmod(0o755)
        env = self.env.copy()
        env.pop('FG_CONFIG', None)
        return package, integration, env

    def test_documented_archive_opens_relative_trace_from_another_directory(self):
        from helpers import shell_blocks

        package, integration, env = self.extracted_desktop()
        package = package.rename(self.home / 'Extracted desktop with spaces')
        recordings = self.home / 'Saved recordings'
        recordings.mkdir()
        stale = str(self.home / 'missing desktop archive') + '\n'
        registration = self.data_home / 'funcgraph/kernelshark-checkout'
        registration.parent.mkdir(parents=True)
        registration.write_text(stale, encoding='utf-8')
        for guide in ('preview-guide.md', 'preview-guide.en.md'):
            recipe, = [block for block in shell_blocks(integration / guide)
                       if block.startswith('"/path/to/FuncGraph-Desktop-Preview/start"')]
            for name in ('trace with spaces.dat', '-trace with spaces.dat'):
                with self.subTest(guide=guide, name=name):
                    trace = recordings / name
                    trace.write_bytes(self.trace.read_bytes())
                    command = recipe.replace('/path/to/FuncGraph-Desktop-Preview', str(package))
                    command = command.replace('trace with spaces.dat', name)
                    result = subprocess.run(['bash', '-eu', '-c', command], cwd=recordings, env=env,
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    args, launch_env = json.loads(result.stdout)
                    self.assertEqual(args, ['-i', str(trace)])
                    self.assertEqual(launch_env['FUNCGRAPH_FGREPORT'], str(package / 'fgreport'))
                    self.assertEqual(launch_env['FUNCGRAPH_KERNELSHARK_NO_PRESET'], '1')
        self.assertEqual(registration.read_text(encoding='utf-8'), stale)

    def test_documented_archive_registration_recovers_after_moving_bundle(self):
        from helpers import shell_blocks

        package, integration, env = self.extracted_desktop()
        launch, _ = self.installed_launcher()
        register = ['./start', '--app', '--install-desktop']
        command = ['fgreport', 'kernelshark', '/path/to/trace.dat', '--no-preset']
        for guide in ('preview-guide.md', 'preview-guide.en.md'):
            recipes = [shlex.split(block) for block in shell_blocks(integration / guide)
                       if block.startswith(('fgreport kernelshark ', './start --app --install-desktop'))]
            self.assertIn(register, recipes, guide)
            self.assertIn(command, recipes, guide)

        args = [str(self.trace), command[-1]]
        missing = launch(*args)
        self.assertEqual(missing.returncode, 2, missing.stderr)
        self.assertIn('The Python wheel does not include KernelShark', missing.stderr)

        def verify_registration(directory):
            process = subprocess.run(register, cwd=directory, env=env, text=True, capture_output=True, timeout=5)
            self.assertEqual(process.returncode, 0, process.stderr)
            registration = self.data_home / 'funcgraph/kernelshark-checkout'
            self.assertEqual(registration.read_text().strip(), str(directory))
            entry = self.data_home / 'applications' / (self.desktop_id + '.desktop')
            shortcut = entry.read_text(encoding='utf-8')
            self.assertIn(str(directory / 'fgreport'), shortcut)
            self.assertIn(f'--checkout={directory}', shortcut)
            process = launch(*args)
            self.assertEqual(process.returncode, 0, process.stderr)
            launch_args, launch_env = json.loads(process.stdout)
            self.assertEqual(launch_args, ['-i', str(self.trace)])
            self.assertEqual(launch_env['FUNCGRAPH_FGREPORT'], str(directory / 'fgreport'))
            self.assertEqual(launch_env['FUNCGRAPH_KERNELSHARK_NO_PRESET'], '1')
            return registration, entry

        verify_registration(package)
        moved = package.rename(self.home / 'Moved desktop archive')
        stale = launch(*args)
        self.assertEqual(stale.returncode, 2, stale.stderr)
        self.assertIn(str(package), stale.stderr)
        registration, entry = verify_registration(moved)
        process = launch('--uninstall-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertFalse(registration.exists())
        self.assertFalse(entry.exists())
        self.assertTrue((moved / 'start').exists())
        self.assertTrue(self.trace.exists())

    def test_documented_archive_checkout_overrides_registration_for_one_launch(self):
        from helpers import shell_blocks

        package, integration, _ = self.extracted_desktop()
        package = package.rename(self.home / 'Extracted desktop with spaces')
        launch, _ = self.installed_launcher()
        registration = self.data_home / 'funcgraph/kernelshark-checkout'
        registration.parent.mkdir(parents=True)
        registered = str(self.home / 'missing desktop archive') + '\n'
        registration.write_text(registered, encoding='utf-8')
        for guide in ('preview-guide.md', 'preview-guide.en.md'):
            recipe, = [block for block in shell_blocks(integration / guide)
                       if block.startswith('fgreport kernelshark --checkout ')]
            command = shlex.split(recipe.replace('\\\n', ''))
            self.assertEqual(command[:2], ['fgreport', 'kernelshark'])
            substitutions = {'/path/to/FuncGraph-Desktop-Preview': str(package),
                             '/path/to/trace.dat': self.trace.name}
            result = launch(*(substitutions.get(argument, argument) for argument in command[2:]))
            self.assertEqual(result.returncode, 0, result.stderr)
            args, launch_env = json.loads(result.stdout)
            self.assertEqual(args, ['-i', str(self.trace)])
            self.assertEqual(launch_env['FUNCGRAPH_FGREPORT'], str(package / 'fgreport'))
            self.assertEqual(registration.read_text(encoding='utf-8'), registered)

    def test_documented_desktop_checks_separate_launcher_from_recording(self):
        from helpers import shell_blocks

        package, integration, env = self.extracted_desktop()
        trace = package / 'Demo/trace.dat'
        trace.parent.mkdir()
        recipe, = [block for block in shell_blocks(integration / 'preview-guide.md')
                   if block.startswith('./start --app --check-launch &&\n')]
        check, open_demo = map(shlex.split, recipe.split('&&'))

        def run(command):
            return subprocess.run(command, cwd=package, env=env, text=True, capture_output=True, timeout=5)

        plugin = package / 'build/kernelshark/lib/plugin-funcgraph.so'
        plugin.unlink()
        result = run(['bash', '-c', recipe])
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stderr.count('Bundled KernelShark is unavailable'), 1)
        self.assertNotIn('Not a trace file', result.stderr)
        plugin.touch()
        result = run(check)
        self.assertEqual((result.returncode, result.stdout, result.stderr), (0, '', ''))
        result = run(open_demo)
        self.assertEqual(result.returncode, 2)
        self.assertIn('Not a trace file', result.stderr)
        trace.write_text('Not a trace-cmd container', encoding='utf-8')
        result = run(open_demo)
        self.assertEqual(result.returncode, 2)
        self.assertIn('Not a binary trace-cmd recording', result.stderr)
        trace.write_bytes(self.trace.read_bytes())
        result = run(['bash', '-c', recipe])
        self.assertEqual(result.returncode, 0, result.stderr)
        args, launch_env = json.loads(result.stdout)
        self.assertEqual(args, ['-i', str(trace)])
        self.assertEqual(launch_env['FUNCGRAPH_KERNELSHARK_NO_PRESET'], '1')

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'mktemp', 'tee')),
                         'needs Bash, mktemp and tee')
    def test_documented_desktop_startup_log_keeps_the_failed_stage_and_exit_status(self):
        from helpers import shell_blocks

        package, integration, env = self.extracted_desktop()
        output = self.home / 'startup logs'
        output.mkdir()
        env.update(TMPDIR=str(output), QT_DEBUG_PLUGINS='0')
        trace = package / 'Demo/trace.dat'
        trace.parent.mkdir()
        trace.write_bytes(self.trace.read_bytes())
        program = package / 'build/kernelshark/bin/kernelshark'
        program.write_text('#!/bin/sh\n'
                           '[ "$QT_DEBUG_PLUGINS" = 1 ] || exit 99\n'
                           'printf "%s\\n" "simulated Qt plugin failure" >&2\nexit 23\n', encoding='utf-8')
        plugin = package / 'build/kernelshark/lib/plugin-funcgraph.so'
        for guide in ('preview-guide.md', 'preview-guide.en.md'):
            recipe, = [block for block in shell_blocks(integration / guide) if 'funcgraph-startup.XXXXXX' in block]
            for stage in ('launcher', 'runtime'):
                with self.subTest(guide=guide, stage=stage):
                    if stage == 'launcher':
                        plugin.unlink()
                    else:
                        plugin.touch()
                    result = subprocess.run(['bash', '-c', recipe], cwd=package, env=env, text=True,
                                            capture_output=True, timeout=5)
                    header, *messages = result.stdout.splitlines()
                    self.assertTrue(header.startswith('Startup log: '), result.stdout + result.stderr)
                    log = Path(header.partition(': ')[2])
                    self.assertEqual(log.parent, output)
                    self.assertEqual(log.read_text(encoding='utf-8').splitlines(), messages)
                    self.assertEqual(messages[0], 'Checking launcher files')
                    if stage == 'launcher':
                        self.assertEqual(result.returncode, 2)
                        self.assertIn('Bundled KernelShark is unavailable', '\n'.join(messages))
                        self.assertNotIn('Starting bundled demo', messages)
                    else:
                        self.assertEqual(result.returncode, 23)
                        self.assertEqual(messages[1:], ['Starting bundled demo', 'simulated Qt plugin failure'])
        self.assertEqual(len(list(output.glob('funcgraph-startup.*'))), 4)

    def test_documented_desktop_config_retry_leaves_user_config_untouched(self):
        from helpers import shell_blocks

        package, integration, env = self.extracted_desktop()
        temp_dir = self.home / 'temporary config'
        temp_dir.mkdir()
        original = 'broken config contents\n'
        self.config.write_text(original, encoding='utf-8')
        env.update(FG_CONFIG=str(self.config), TMPDIR=str(temp_dir))
        demo = package / 'Demo/trace.dat'
        demo.parent.mkdir()
        for guide in ('preview-guide.md', 'preview-guide.en.md'):
            recipe, = [block for block in shell_blocks(integration / guide) if 'temp_config=$(mktemp)' in block]
            demo.write_bytes(self.trace.read_bytes())
            result = subprocess.run(['bash', '-eu', '-c', recipe], cwd=package, env=env,
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
            args, launch_env = json.loads(result.stdout)
            self.assertEqual(args, ['-i', str(demo)])
            self.assertEqual(Path(launch_env['FG_CONFIG']).parent, temp_dir)
            self.assertEqual(launch_env['FUNCGRAPH_KERNELSHARK_NO_PRESET'], '1')
            self.assertEqual(list(temp_dir.iterdir()), [])
            demo.unlink()
            result = subprocess.run(['bash', '-eu', '-c', recipe], cwd=package, env=env,
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn('Not a trace file', result.stderr)
            self.assertEqual(list(temp_dir.iterdir()), [])
            self.assertEqual(self.config.read_text(encoding='utf-8'), original)

    @unittest.skipUnless(shutil.which('gzip'), 'needs gzip')
    def test_documented_gzip_desktop_open_does_not_replace_or_open_partial_recordings(self):
        from helpers import shell_blocks

        package, integration, env = self.extracted_desktop()
        recipe, = [block for block in shell_blocks(integration / 'preview-guide.en.md')
                   if block.startswith('mkdir -- unpacked-trace &&')]
        compressed = self.home / 'recording with spaces.dat.gz'
        payload = self.trace.read_bytes() + b'recording contents'
        complete = gzip.compress(payload)
        recipe = recipe.replace('"/path/to/trace.dat.gz"', shlex.quote(str(compressed)))
        destination = package / 'unpacked-trace' / 'trace.dat'

        def run():
            return subprocess.run(['bash', '-xc', recipe], cwd=package, env=env,
                                  text=True, capture_output=True, timeout=5)

        compressed.write_bytes(complete)
        result = run()
        self.assertEqual(result.returncode, 0, result.stderr)
        args, launch_env = json.loads(result.stdout)
        self.assertEqual(args, ['-i', str(destination)])
        self.assertEqual(launch_env['FUNCGRAPH_KERNELSHARK_NO_PRESET'], '1')
        self.assertEqual(destination.read_bytes(), payload)
        self.assertEqual(compressed.read_bytes(), complete)

        compressed.write_bytes(gzip.compress(payload + b'new contents'))
        result = run()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn('+ gzip', result.stderr)
        self.assertEqual(destination.read_bytes(), payload)

        destination.parent.rename(package / 'previous-recording')
        compressed.write_bytes(complete[:-5])
        result = run()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn('+ ./start', result.stderr)
        self.assertFalse(destination.exists())
        self.assertTrue(destination.with_suffix('.dat.part').exists())

    def test_registers_menu_entry_without_launching_or_capturing_shell_defaults(self):
        self.use_fake_desktop_tools()
        process = self.run_launch('--install-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertIn('Added KernelShark (FuncGraph)', process.stdout)
        self.assertIn('In the file manager', process.stdout)
        entry = self.data_home / 'applications' / (self.desktop_id + '.desktop')
        package = self.data_home / 'mime/packages' / (self.desktop_id + '.xml')
        content = entry.read_text(encoding='utf-8')
        self.assertIn('Name=KernelShark (FuncGraph)', content)
        self.assertIn(f'"{self.launcher}" "kernelshark" "--checkout={self.checkout}" -- %f\n', content)
        self.assertIn(f'MimeType={self.trace_mime};\n', content)
        self.assertNotIn('--preset', content)
        self.assertNotIn('--config', content)
        mime_xml = package.read_text(encoding='utf-8')
        self.assertIn(r'\x17\x08\x44\x74\x72\x61\x63\x69\x6e\x67', mime_xml)
        self.assertNotIn('<glob', mime_xml)

        process = self.run_launch('--install-desktop', '--config', self.config.name, '-p', 'my %f kernel')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(list(entry.parent.iterdir()), [entry])
        content = entry.read_text(encoding='utf-8')
        self.assertIn(f'"--config={self.config}" "--preset=my %%f kernel" -- %f\n', content)
        primary, action = content.split('\n[Desktop Action RestoreLastSession]\n')
        self.assertIn('Actions=RestoreLastSession;\n', primary)
        self.assertIn('Name=Restore Last Session\n', action)
        self.assertIn(f'"--config={self.config}" "--preset=my %%f kernel" --restore-last-session\n', action)
        self.assertNotIn(' -- %f', action)

        unrelated = [entry.with_name('other.desktop'), package.with_name('other.xml')]
        for path in unrelated:
            path.touch()
        self.program.unlink()
        for _ in range(2):
            process = self.run_launch('--uninstall-desktop')
            self.assertEqual(process.returncode, 0, process.stderr)
            self.assertFalse(entry.exists())
            self.assertFalse(package.exists())
            self.assertTrue(all(path.exists() for path in unrelated))

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('gio', 'update-mime-database', 'update-desktop-database')),
                         'requires GLib and the desktop database tools')
    def test_desktop_registers_trace_content_without_changing_generic_dat(self):
        genuine = [self.home / filename for filename in ('binary file.dat', 'binary file.data', 'no suffix')]
        for path in genuine:
            path.write_bytes(self.trace.read_bytes() + b'\0'*16)
        ordinary = self.home / 'ordinary.dat'
        ordinary.write_bytes(bytes(range(128)))

        def content_type(path):
            result = subprocess.check_output(['gio', 'info', '-a', 'standard::content-type', str(path)],
                                             env=self.env, text=True)
            return result.split('standard::content-type: ', 1)[1].strip()

        generic = content_type(ordinary)
        process = self.run_launch('--install-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        for path in genuine:
            self.assertEqual(content_type(path), self.trace_mime)
        self.assertEqual(content_type(ordinary), generic)
        registered = subprocess.check_output(['gio', 'mime', self.trace_mime], env=self.env, text=True)
        self.assertIn(self.desktop_id + '.desktop', registered)
        self.assertFalse((Path(self.env['XDG_CONFIG_HOME']) / 'mimeapps.list').exists())

        process = self.run_launch('--uninstall-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertNotEqual(content_type(genuine[0]), self.trace_mime)
        registered = subprocess.check_output(['gio', 'mime', self.trace_mime], env=self.env, text=True)
        self.assertNotIn(self.desktop_id + '.desktop', registered)

    def test_failed_mime_update_keeps_menu_entry_without_association(self):
        self.use_fake_desktop_tools(mime_status=7)
        process = self.run_launch('--install-desktop')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertIn('could not refresh desktop file associations', process.stderr)
        entry, = (self.data_home / 'applications').glob('*.desktop')
        self.assertNotIn('MimeType=', entry.read_text(encoding='utf-8'))

    def test_desktop_registration_uses_default_for_relative_xdg_path(self):
        self.use_fake_desktop_tools(include_desktop=False)
        self.env.update(HOME=str(self.home), XDG_DATA_HOME='not-an-absolute-path')
        process = self.run_launch('--install-desktop', '-P')
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertIn('file-manager integration needs', process.stderr)
        entry, = (self.home / '.local/share/applications').glob('*.desktop')
        content = entry.read_text(encoding='utf-8')
        self.assertIn('"--no-preset"', content)
        self.assertIn('"--no-preset" --restore-last-session\n', content)
        self.assertNotIn('MimeType=', content)
        self.assertFalse((self.home / '.local/share/mime').exists())
        self.assertFalse((self.home / 'not-an-absolute-path').exists())
        launch, _ = self.installed_launcher()
        process = launch()
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(json.loads(process.stdout)[0], ['--start-page'])

    def test_invalid_desktop_options_do_not_write_an_entry(self):
        for args, message in [
            (('--install-desktop', '--uninstall-desktop'), 'not allowed with argument'),
            (('--install-desktop', '--', self.trace.name), 'does not take a trace file'),
            (('--uninstall-desktop', '-p', 'latest'), 'does not take config or preset options'),
            (('--install-desktop', '--config', 'missing.ini'), 'Cannot read config'),
            (('--install-desktop', '-p', 'two\nlines'), 'cannot contain control characters'),
        ]:
            with self.subTest(args=args):
                process = self.run_launch(*args)
                self.assertEqual(process.returncode, 2, process.stderr)
                self.assertIn(message, process.stderr)
        self.assertFalse(self.data_home.exists())


if __name__ == '__main__':
    unittest.main()
