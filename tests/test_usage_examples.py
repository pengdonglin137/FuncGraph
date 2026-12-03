"""Execute the bilingual offline recipes without a recorder or kernel image."""
import hashlib
from importlib.util import find_spec
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
import unicodedata
import unittest
from unittest.mock import patch
from urllib.parse import unquote, urljoin, urlsplit
from urllib.request import urlopen

import helpers
from fglib import capture, cli, viewer
from test_capture_examples import shell_blocks
from test_timeline import invariant_errors


ROOT = Path(helpers.ROOT)
GUIDES = (ROOT / 'docs/examples.cn.md', ROOT / 'docs/examples.md')
READMES = (ROOT / 'README.cn.md', ROOT / 'README.md')
CLI_DOCS = (ROOT / 'docs/cli.cn.md', ROOT / 'docs/cli.md')
USER_GUIDES = (ROOT / 'docs/guide.cn.md', ROOT / 'docs/guide.en.md')
VIEWER_GUIDES = (ROOT / 'docs/viewer.cn.md', ROOT / 'docs/viewer.md')
DESKTOP_GUIDES = (ROOT / 'integrations/kernelshark/preview-guide.md',
                  ROOT / 'integrations/kernelshark/preview-guide.en.md')
OPTION = re.compile(r'(?<![\w-])--?[a-zA-Z][\w-]*')


def heading_anchor(heading):
    return ''.join(character for character in heading.lower()
                   if character in '-_ ' or unicodedata.category(character)[0] not in 'PS').replace(' ', '-')


class UsageExamplesTest(unittest.TestCase):
    def test_bilingual_shell_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(GUIDES[0]), shell_blocks(GUIDES[1]))

    def test_bilingual_readme_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(READMES[0]), shell_blocks(READMES[1]))

    def test_bilingual_desktop_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(DESKTOP_GUIDES[0]), shell_blocks(DESKTOP_GUIDES[1]))

    def test_troubleshooting_recipe_ignores_preset_and_restores_report_scope(self):
        recipes = []
        for document in USER_GUIDES:
            faq = re.split(r'^## 1[01]\. .+$', document.read_text(encoding='utf-8'), flags=re.M)[1]
            recipes.append(re.search(r'^```bash\n(.*?)^```', faq, re.M | re.S).group(1).splitlines())
        self.assertEqual(recipes[0], recipes[1])
        dry_run, generate = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-docs-diagnostic-') as directory:
            root = Path(directory)
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'trace.txt')
            config = root / 'config.ini'
            config.write_text('[default]\ngraph = ^__x64_sys_read$\n', encoding='utf-8')
            environment = dict(os.environ, FG_CONFIG=str(config), FG_PRESET='missing-target')

            def run(arguments):
                result = subprocess.run([sys.executable, str(ROOT / 'fgreport'), *arguments], cwd=root,
                                        env=environment, text=True, capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            run(['-P', '-o', 'filtered.html', 'trace.txt'])
            filtered = helpers.json_script((root / 'filtered.html').read_text(encoding='utf-8'), 'tlData')
            report = root / 'diagnostic.html'
            run(shlex.split(dry_run)[1:])
            self.assertFalse(report.exists())
            run(shlex.split(generate)[1:])
            diagnostic = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
            filtered_names = {filtered['strings'][name] for name in filtered['cols']['name']}
            diagnostic_names = {diagnostic['strings'][name] for name in diagnostic['cols']['name']}
            self.assertIn('__x64_sys_read', filtered_names)
            self.assertNotIn('__x64_sys_sendto', filtered_names)
            self.assertIn('__x64_sys_sendto', diagnostic_names)
            self.assertGreater(diagnostic['n'], filtered['n'])
            self.assertEqual(invariant_errors(diagnostic), [])

    def test_shell_blocks_have_valid_syntax(self):
        for document in GUIDES + READMES + USER_GUIDES + DESKTOP_GUIDES + VIEWER_GUIDES:
            for index, block in enumerate(shell_blocks(document)):
                with self.subTest(document=document.name, block=index):
                    result = subprocess.run(['bash', '-n'], input=block, text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_local_links_and_section_anchors_resolve(self):
        documents = GUIDES + READMES + CLI_DOCS + USER_GUIDES + DESKTOP_GUIDES + VIEWER_GUIDES
        for document in documents + (ROOT / 'docs/capture.cn.md',):
            targets = re.findall(r'\[[^\]\n]+\]\(([^)\s]+)\)', document.read_text(encoding='utf-8'))
            for target in targets:
                parsed = urlsplit(target)
                if parsed.scheme:
                    continue
                destination = document.parent / unquote(parsed.path) if parsed.path else document
                with self.subTest(document=document.name, target=target):
                    self.assertTrue(destination.is_file())
                    if parsed.fragment:
                        headings = re.findall(r'^#{1,6} (.+)$', destination.read_text(encoding='utf-8'), re.M)
                        self.assertIn(unquote(parsed.fragment), [heading_anchor(heading) for heading in headings])

    def test_cli_reference_covers_help_options(self):
        commands = {
            'fgreport': (('fgreport',), ('fgreport', 'init'), ('fgreport', 'kernelshark')),
            'fgcapture': (('fgcapture',), ('fgcapture', '--raw'), ('fgcapture.sh',)),
            'funcgraph': (('funcgraph.py',),),
            'fgview': (('fgview',),),
        }
        if find_spec('elftools') is not None:
            commands['fastfaddr2line'] = (('fastfaddr2line.py',),)
        for name, invocations in commands.items():
            expected = set()
            for script, *arguments in invocations:
                interpreter = 'bash' if script.endswith('.sh') else sys.executable
                result = subprocess.run([interpreter, str(ROOT / script), *arguments, '--help'],
                                        cwd=ROOT, text=True, capture_output=True, timeout=20, check=True)
                if arguments and OPTION.fullmatch(arguments[0]):
                    self.assertIn(arguments[0], result.stdout.splitlines()[0].split())
                    expected.add(arguments[0])
                for line in result.stdout.splitlines():
                    if line.startswith('  -'):
                        declaration = re.split(r'\s{2,}', line[2:], maxsplit=1)[0]
                        expected.update(OPTION.findall(declaration))
            self.assertTrue(expected)
            for document in CLI_DOCS:
                with self.subTest(document=document.name, command=name):
                    section = document.read_text(encoding='utf-8').split(f'\n## {name}\n', 1)[1].split('\n## ', 1)[0]
                    flags = set()
                    for column in re.findall(r'^\| ([^|]+) \|', section, re.M):
                        for spelling in re.findall(r'`([^`]+)`', column):
                            flags.update(OPTION.findall(spelling))
                    self.assertEqual(flags, expected)

    def test_readme_report_and_capture_commands_match_actual_parsers(self):
        for document in READMES:
            configuration = tempfile.TemporaryDirectory(prefix='fg-readme-config-')
            self.addCleanup(configuration.cleanup)
            environment = dict(os.environ, FG_CONFIG=str(Path(configuration.name) / 'config.ini'), FG_PRESET='')
            counts = {'fgreport': 0, 'init': 0, 'kernel': 0}
            for block in shell_blocks(document):
                for line in block.replace('\\\n', '').splitlines():
                    with self.subTest(document=document.name, command=line):
                        if line.startswith('fgreport ') and not line.startswith('fgreport --help'):
                            arguments = shlex.split(line)[1:]
                            is_init = arguments[0] == 'init'
                            if not is_init and '-n' not in arguments and '--dry-run' not in arguments:
                                arguments.insert(0, '-n')
                            result = subprocess.run([sys.executable, str(ROOT / 'fgreport'), *arguments],
                                                    cwd=ROOT, env=environment, text=True, capture_output=True, timeout=20)
                            self.assertEqual(result.returncode, 0, result.stderr)
                            if is_init:
                                counts['init'] += 1
                                continue
                            prefix, _, invocation = result.stderr.splitlines()[0].partition(': ')
                            self.assertEqual(prefix, 'fgreport')
                            parsed = cli.build_parser().parse_args(shlex.split(invocation)[1:])
                            self.assertTrue(parsed.timeline and parsed.enable_fold and parsed.filter)
                            self.assertTrue(parsed.output)
                            counts['fgreport'] += 1
                        match = re.match(r'^(?:fgcapture|sudo "\$\(command -v fgcapture\)") (.*)$', line)
                        if match:
                            arguments = shlex.split(match[1])
                            parsed = capture.parser().parse_args(arguments)
                            self.assertEqual(parsed.command[0], '--')
                            self.assertTrue(parsed.output)
                            self.assertFalse(parsed.kernel or parsed.user or parsed.mixed)
                            with patch.object(capture, 'kernel_command', return_value=0) as kernel_command:
                                self.assertEqual(capture.main(arguments), 0)
                                kernel_command.assert_called_once_with(arguments)
                            counts['kernel'] += 1
            self.assertEqual(counts, {'fgreport': 9, 'init': 1, 'kernel': 1})

    def test_readme_offline_replay_keeps_mixed_arguments_callers_and_sources(self):
        with tempfile.TemporaryDirectory(prefix='fg-readme-') as directory:
            root = Path(directory) / 'checkout with spaces'
            samples = root / 'samples'
            samples.mkdir(parents=True)
            for filename in ('sample_io.txt', 'sample_mixed.jsonl', 'demo_mixed.c'):
                shutil.copyfile(ROOT / 'samples' / filename, samples / filename)
            configuration = root / 'unrelated.ini'
            configuration.write_text('[default]\nvmlinux = /missing/kernel\n', encoding='utf-8')
            environment = dict(os.environ, FG_CONFIG=str(configuration), FG_PRESET='unrelated-kernel')
            launcher = shlex.quote(sys.executable) + ' ' + shlex.quote(str(ROOT / 'fgreport'))
            recipes = [line.replace('fgreport', launcher, 1) for block in shell_blocks(READMES[1])
                       for line in block.replace('\\\n', '').splitlines()
                       if line.startswith(('mkdir ', 'fgreport ')) and 'build/examples' in line]
            self.assertEqual(len(recipes), 5)
            result = subprocess.run(['bash', '-eu', '-c', '\n'.join(recipes)], cwd=root,
                                    env=environment, text=True, capture_output=True, timeout=90)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            reports = root / 'build/examples'
            kernel = helpers.json_script((reports / 'kernel.html').read_text(encoding='utf-8'), 'tlData')
            task = helpers.json_script((reports / 'task.html').read_text(encoding='utf-8'), 'tlData')
            mixed_html = (reports / 'mixed.html').read_text(encoding='utf-8')
            mixed = helpers.json_script(mixed_html, 'tlData')
            for model in (kernel, mixed, task):
                self.assertGreater(model['n'], 0)
                self.assertEqual(invariant_errors(model), [])
            self.assertLess(task['n'], kernel['n'])
            self.assertEqual({task['tasks'][index]['pid'] for index in task['cols']['task']}, {613})
            self.assertEqual(set(task['cols']['cpu']), {6})
            self.assertEqual(mixed['uftrace']['spaces'], ['kernel', 'user'])
            self.assertNotIn('kernel_types', mixed['uftrace'])
            names = [mixed['strings'][index] for index in mixed['cols']['name']]
            line = str(mixed['cols']['line'][names.index('dispatch_datagram')])
            detail = mixed['uftrace']['user_details'][line]
            self.assertEqual(detail['arg_names'], ['fd', 'buffer', 'length', 'peer', 'peer_size'])
            caller = detail['callsite']
            self.assertEqual(caller['name'], 'send_frame')
            self.assertGreaterEqual(caller['symbol']['offset'], 0)
            self.assertLess(caller['symbol']['offset'], caller['symbol']['size'])
            pool = helpers.json_script(mixed_html, 'fgSrc')
            self.assertTrue(any('demo_mixed.c:' in snippet for snippet in pool))
            self.assertTrue(all('github.com/torvalds/linux' not in snippet for snippet in pool))

    def test_offline_recipes_preserve_models_sources_and_sidecar_resources(self):
        with tempfile.TemporaryDirectory(prefix='fg-usage-examples-') as directory:
            root = Path(directory) / 'checkout with spaces'
            samples = root / 'samples'
            samples.mkdir(parents=True)
            for filename in ('sample_io.txt', 'sample_io_slow.txt', 'sample_mixed.jsonl', 'demo_mixed.c'):
                shutil.copyfile(ROOT / 'samples' / filename, samples / filename)
            commands = root / 'bin'
            commands.mkdir()
            for name, script in (('funcgraph', 'funcgraph.py'), ('fgreport', 'fgreport')):
                launcher = commands / name
                launcher.write_text('#!/bin/sh\nexec {} {} "$@"\n'.format(
                    shlex.quote(sys.executable), shlex.quote(str(ROOT / script))), encoding='utf-8')
                launcher.chmod(0o755)
            config = root / 'config.ini'
            config.write_text('[default]\nvmlinux = /missing/unrelated-vmlinux\n'
                              '[fgreport]\npreset = unrelated-kernel\n', encoding='utf-8')
            environment = dict(os.environ, PATH=str(commands) + os.pathsep + os.environ.get('PATH', ''),
                               FG_CONFIG=str(config), FG_PRESET='unrelated-kernel')
            recipes = [line for block in shell_blocks(GUIDES[1])
                       for line in block.replace('\\\n', '').splitlines()
                       if line.startswith(('mkdir ', 'funcgraph ', 'fgreport ')) and 'build/examples' in line]
            self.assertEqual(len(recipes), 7)
            completed = subprocess.run(['bash', '-eu', '-c', '\n'.join(recipes)], cwd=root,
                                       env=environment, text=True, capture_output=True, timeout=90)
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            output = root / 'build/examples'
            kernel = helpers.json_script((output / 'kernel.html').read_text(encoding='utf-8'), 'tlData')
            mixed_html = (output / 'mixed.html').read_text(encoding='utf-8')
            mixed = helpers.json_script(mixed_html, 'tlData')
            wrapped = helpers.json_script((output / 'mixed-wrapper.html').read_text(encoding='utf-8'), 'tlData')
            self.assert_models_equal(mixed, wrapped)
            for model in (kernel, mixed):
                self.assertGreater(model['n'], 0)
                self.assertEqual(invariant_errors(model), [])
            self.assertEqual(mixed['uftrace']['spaces'], ['kernel', 'user'])
            self.assertNotIn('kernel_types', mixed['uftrace'])
            names = [mixed['strings'][index] for index in mixed['cols']['name']]
            line = str(mixed['cols']['line'][names.index('dispatch_datagram')])
            detail = mixed['uftrace']['user_details'][line]
            self.assertEqual(detail['arg_names'], ['fd', 'buffer', 'length', 'peer', 'peer_size'])
            self.assertIn('length=512', detail['args'])
            self.assertEqual(detail['callsite']['name'], 'send_frame')
            symbol = detail['callsite']['symbol']
            self.assertGreaterEqual(symbol['offset'], 0)
            self.assertLess(symbol['offset'], symbol['size'])
            self.assertEqual(int(symbol['address'], 16) + symbol['offset'],
                             int(detail['callsite']['retaddr'], 16) - 1)
            sources = mixed['sources']
            receives = [str(mixed['cols']['line'][index]) for index, name in enumerate(names)
                        if name == 'receive_frame']
            self.assertEqual([sources['user_positions'][sources['user_callsites'][line]][1]
                              for line in receives], [47, 49])
            pool = helpers.json_script(mixed_html, 'fgSrc')
            source_lines = helpers.json_script(mixed_html, 'fgSrcLines')
            for line, number in zip(receives, (47, 49)):
                self.assertIn('demo_mixed.c:' + str(number), pool[source_lines[line]])
                self.assertNotIn('github.com/torvalds/linux', pool[source_lines[line]])
            self.assertEqual(len(re.findall(r'<div class="line-container [^>]+data-boundary="user-kernel"',
                                            mixed_html)), 5)
            comparison = helpers.json_script((output / 'compare.html').read_text(encoding='utf-8'), 'cmpData')
            self.assertTrue(comparison['rows'])
            pack, unpack = [line for block in shell_blocks(GUIDES[1]) for line in block.splitlines()
                            if line.startswith('tar ')]
            receiver = Path(directory) / 'receiver with spaces'
            receiver.mkdir()
            for recipe, working_directory in ((pack, root), (unpack, receiver)):
                result = subprocess.run(shlex.split(recipe), cwd=working_directory, text=True,
                                        capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                if working_directory == root:
                    shutil.copyfile(root / 'mixed.report.tar.gz', receiver / 'mixed.report.tar.gz')
            resources = self.read_shared_sidecar(receiver / 'mixed.report')
            self.assert_models_equal(json.loads(resources['tlData']), mixed)
            sidecar_pool = [source for name, payload in resources.items()
                            if re.fullmatch(r'fgSrc\d+', name) for source in json.loads(payload)]
            self.assertEqual(sidecar_pool, pool)
            automatic = (output / 'kernel-auto.report/index.html').read_text(encoding='utf-8')
            self.assertIsNone(helpers.json_script(automatic, 'fgDataManifest'))
            self.assert_models_equal(helpers.json_script(automatic, 'tlData'), kernel)

    def read_shared_sidecar(self, bundle):
        with viewer.create_server(bundle) as server:
            worker = threading.Thread(target=server.serve_forever, kwargs={'poll_interval': .02})
            worker.start()
            try:
                def fetch(relative=''):
                    with urlopen(urljoin(server.url, relative), timeout=5) as response:
                        return response.read()

                def verified(path, descriptor):
                    payload = fetch(path.as_posix())
                    self.assertEqual(len(payload), descriptor['bytes'])
                    self.assertEqual(hashlib.sha256(payload).hexdigest(), descriptor['sha256'])
                    return payload

                metadata = helpers.json_script(fetch().decode('utf-8'), 'fgDataManifest')['manifest']
                manifest_path = Path(metadata['file'])
                manifest = json.loads(verified(manifest_path, metadata))
                return {name: verified(manifest_path.parent / resource['file'], resource)
                        for name, resource in manifest['resources'].items()}
            finally:
                server.shutdown()
                worker.join()

    def assert_models_equal(self, before, after):
        self.assertEqual(before.keys(), after.keys())
        for name in before:
            with self.subTest(field=name):
                if name == 'stats':
                    self.assertEqual({key: value for key, value in before[name].items() if key != 'build_time'},
                                     {key: value for key, value in after[name].items() if key != 'build_time'})
                else:
                    self.assertEqual(before[name], after[name])

    def test_preset_recipe_keeps_kernel_and_user_sources_separate(self):
        with tempfile.TemporaryDirectory(prefix='fg-preset-example-') as directory:
            root = Path(directory) / 'kernel with spaces'
            root.mkdir()
            image = root / 'vmlinux'
            image.touch()
            config = root / 'config.ini'
            environment = dict(os.environ, FG_CONFIG=str(config), VMLINUX=str(image), KERNEL_SRC=str(root),
                               KERNEL_REV='recorded-kernel-commit', KERNEL_WEB_REV='upstream-baseline')
            environment.pop('FG_PRESET', None)
            block = next(block for block in shell_blocks(GUIDES[1]) if block.startswith('fgreport init '))
            recipes = [line for line in block.replace('\\\n', '').splitlines()
                       if line.startswith(('fgreport init ', 'fgreport presets', 'fgreport -n '))]
            self.assertEqual(len(recipes), 3)
            launcher = shlex.quote(sys.executable) + ' ' + shlex.quote(str(ROOT / 'fgreport'))
            result = subprocess.run(['bash', '-eu', '-c', '\n'.join(
                line.replace('fgreport', launcher, 1) for line in recipes)], cwd=root,
                env=environment, text=True, capture_output=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('source-rev = recorded-kernel-commit', result.stdout)
            self.assertIn('source-browser-rev = upstream-baseline', result.stdout)
            self.assertNotIn('* target-kernel', result.stdout)
            command = shlex.split(next(line[len('fgreport: '):] for line in result.stderr.splitlines()
                                      if line.startswith('fgreport: ')))
            self.assertEqual(command[command.index('--preset') + 1], 'target-kernel')
            self.assertEqual(command[command.index('--uftrace') + 1], 'mixed.data')
            self.assertEqual(command[command.index('--user-src') + 1], str(root))
            self.assertIn('--func-links', command)


if __name__ == '__main__':
    unittest.main()
