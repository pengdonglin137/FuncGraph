"""Check published capture recipes and execute the shipped user demo without root."""
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from urllib.parse import unquote, urlsplit

import helpers
from helpers import quick_start_blocks, shell_blocks
from fglib import capture
from test_timeline import invariant_errors
from test_uftrace_export import AVAILABLE, EXECUTABLE


ROOT = Path(helpers.ROOT)
GUIDES = ('docs/capture.cn.md', 'docs/capture.md', 'docs/pigz.cn.md', 'docs/pigz.md')


def dry_run_kernel_recipe(recipe, **overrides):
    shim = '''
sudo() {
    local diagnostic
    printf '%s\n' "${1##*/}" "${@:2}"
    if diagnostic=$(command "$@" 2>&1); then
        printf 'Capture unexpectedly succeeded\n' >&2
        return 97
    fi
    case "$diagnostic" in
        'fgcapture: must run as root (tracefs)'|"fgcapture: tracefs not found at $FG_TRACEFS") ;;
        *) printf '%s\n' "$diagnostic" >&2; return 98 ;;
    esac
    return "$CAPTURE_STATUS"
}
funcgraph() { printf '%s\n' funcgraph "$@"; }
'''
    with tempfile.TemporaryDirectory(prefix='fg-capture-doc-') as directory:
        environment = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.defpath,
                           FG_TRACEFS=str(Path(directory) / 'unavailable'), CAPTURE_STATUS='0')
        environment.update(overrides)
        return subprocess.run(['bash', '-eu', '-c', shim + recipe], env=environment,
                              capture_output=True, text=True, timeout=10)


class CaptureDocumentationTest(unittest.TestCase):
    def test_user_source_recipes_match_between_languages(self):
        sections = (
            ('Verify the user source version', '核对用户态源码版本', 1),
            ('Make source paths portable before recording', '采集前准备可搬迁的源码路径', 2),
        )
        for heading, translation, count in sections:
            with self.subTest(section=heading):
                recipes = quick_start_blocks('uftrace.md', heading, level=3)
                self.assertEqual(len(recipes), count)
                self.assertEqual(recipes, quick_start_blocks('uftrace.cn.md', translation, level=3))
                for recipe in recipes:
                    subprocess.run(['bash', '-n'], input=recipe, text=True, check=True, timeout=5)

    def test_quick_start_recipes_match_and_keep_sudo_out_of_user_capture(self):
        blocks = quick_start_blocks('capture.md', 'Quick start')
        self.assertEqual(blocks, quick_start_blocks('capture.cn.md', '最短流程'))
        build, user, mixed = blocks
        self.assertNotIn('sudo', build + user)
        for recipe, mode in ((user, 'user'), (mixed, 'mixed')):
            self.assertIn(f'--{mode} -o {mode}.data', recipe)
            self.assertIn(f'--uftrace {mode}.data', recipe)
            self.assertIn(f'--output {mode}.html', recipe)
        self.assertIn('sudo', mixed)

    def test_kernel_text_recipe_checks_capture_before_rendering_in_a_fresh_directory(self):
        recipe, = quick_start_blocks('capture.md', 'Case 3: kernel-only recording without rebuilding an application')
        self.assertEqual([recipe], quick_start_blocks('capture.cn.md', '案例三：不重新编译应用，只跟踪内核'))
        shim = '''
sudo() {
    local trace="$7" input="${10#if=}"
    [[ "$#" = 13 && "$1" = "$FG_ROOT/fgcapture" ]] || return 98
    [[ "${*:2:5}" = '--kernel --sched -g vfs_read -o' ]] || return 98
    [[ "${*:8:2}" = '-- dd' && "${*:11}" = 'of=/dev/null bs=4096 count=1' ]] || return 98
    [[ "$input" = "${trace%/*}/input.txt" && $(cat -- "$input") = 'FuncGraph demo' ]] || return 98
    cp -- "$FG_ROOT/samples/sample_io.txt" "$trace"
    return "$CAPTURE_STATUS"
}
funcgraph() { "$FG_PYTHON" "$FG_ROOT/funcgraph.py" "$@"; }
'''
        with tempfile.TemporaryDirectory(prefix='fg kernel text doc ') as directory:
            root = Path(directory)
            env = dict(os.environ, FG_ROOT=str(ROOT), FG_PYTHON=sys.executable,
                       PATH=str(ROOT) + os.pathsep + os.defpath)
            seen = set()
            for status in (7, 0, 0):
                result = subprocess.run(['bash', '-c', shim + recipe], cwd=root,
                                        env=dict(env, CAPTURE_STATUS=str(status)), text=True,
                                        capture_output=True, timeout=20)
                self.assertEqual(result.returncode, status, result.stdout + result.stderr)
                prefix = 'Capture directory: '
                location = result.stdout.splitlines()[0]
                self.assertTrue(location.startswith(prefix), result.stdout)
                work = Path(location[len(prefix):])
                self.assertEqual(work.parent, root)
                self.assertNotIn(work, seen)
                seen.add(work)
                self.assertTrue((work / 'kernel.txt').is_file())
                report = work / 'kernel.html'
                if status:
                    self.assertFalse(report.exists())
                    self.assertNotIn('Report:', result.stdout)
                    continue
                self.assertEqual(result.stdout.splitlines()[-1], f'Report: {report}')
                model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                names = [model['strings'][index] for index in model['cols']['name']]
                self.assertIn('vfs_read', names)

    def test_running_process_recipe_never_captures_without_a_thread_list(self):
        recipes = quick_start_blocks('capture.md', 'Trace threads in a running process')
        self.assertEqual(recipes, quick_start_blocks('capture.cn.md', '跟踪正在运行的进程的线程'))
        _, capture_recipe, report_recipe = recipes
        ps = '''
ps() {
    [ "$*" = "-L -p 12345 -o tid=" ] || return 99
    printf '%s' "$PS_OUTPUT"
    return "$PS_STATUS"
}
'''
        for listing, status, expected in (
            ('  12345\n', '0', '12345'),
            ('  12345\n  23456\n\n  34567\n', '0', '12345,23456,34567'),
            ('\n', '0', None),
            ('  12345\n', '1', None),
        ):
            with self.subTest(listing=listing, status=status):
                result = dry_run_kernel_recipe(ps + capture_recipe, PID='12345', PS_OUTPUT=listing, PS_STATUS=status)
                if expected is not None:
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout.splitlines(), ['fgcapture', '--kernel', '-p', expected,
                                                                  '-d', '0.3', '-o', 'workers.txt'])
                else:
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertEqual(result.stdout, '')
                    self.assertIn('Cannot list threads for PID 12345', result.stderr)

        with tempfile.TemporaryDirectory(prefix='fg-threads-doc-') as directory:
            root = Path(directory)
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'workers.txt')
            launcher, *arguments = shlex.split(report_recipe)
            self.assertEqual(launcher, 'funcgraph')
            result = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *arguments], cwd=root,
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            model = helpers.json_script((root / 'workers.html').read_text(encoding='utf-8'), 'tlData')
            self.assertIn(613, {model['tasks'][task]['pid'] for task in model['cols']['task']})

    def test_text_kvm_recipes_require_thread_ids_and_convert_only_on_success(self):
        for filename in ('capture.md', 'capture.cn.md', 'kvm.md', 'kvm.cn.md'):
            recipe, = (block for block in shell_blocks(ROOT / 'docs' / filename)
                       if '--kernel --sched -p' in block and 'VCPU_TIDS' in block)
            with self.subTest(filename=filename):
                result = dry_run_kernel_recipe(recipe, VCPU_TIDS='')
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, '')
                self.assertIn('Set VCPU_TIDS', result.stderr)

                result = dry_run_kernel_recipe(recipe, VCPU_TIDS='23456,34567', CAPTURE_STATUS='1')
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(result.stdout.splitlines()[:5], ['fgcapture', '--kernel', '--sched', '-p', '23456,34567'])
                self.assertNotIn('funcgraph', result.stdout.splitlines())

                result = dry_run_kernel_recipe(recipe, VCPU_TIDS='23456,34567', CAPTURE_STATUS='0')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn('funcgraph', result.stdout.splitlines())

    def test_tracefs_diagnosis_only_reads_the_selected_controls(self):
        recipes = [[block for block in shell_blocks(ROOT / filename) if 'available_tracers tracing_on' in block]
                   for filename in GUIDES[:2]]
        self.assertEqual(recipes[0], recipes[1])
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-tracefs-check-') as directory:
            tracefs = Path(directory) / 'fake tracing'
            tracefs.mkdir()
            controls = {'current_tracer': 'nop', 'available_tracers': 'function_graph nop', 'tracing_on': '1'}
            for name, value in controls.items():
                (tracefs / name).write_text(value + '\n', encoding='utf-8')
            read_only_sudo = ('sudo() {\n'
                              '    [ "$#" -eq 3 ] && [ "$1" = cat ] && [ "$2" = -- ] || return 99\n'
                              '    cat -- "$3"\n'
                              '}\n')
            command = read_only_sudo + recipe.replace('/sys/kernel/tracing', shlex.quote(str(tracefs)), 1)
            result = subprocess.run(['bash', '-eu', '-c', command], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.splitlines(), [f'{name}: {value}' for name, value in controls.items()])
            self.assertEqual({name: (tracefs / name).read_text(encoding='utf-8') for name in controls},
                             {name: value + '\n' for name, value in controls.items()})

    def test_mixed_tracefs_diagnosis_reads_all_controls_even_if_one_is_missing(self):
        recipes = [[block for block in shell_blocks(ROOT / filename) if 'set_event events/enable' in block]
                   for filename in GUIDES[:2]]
        self.assertEqual(recipes[0], recipes[1])
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-mixed-tracefs-check-') as directory:
            tracefs = Path(directory) / 'fake tracing'
            controls = {'set_event': 'sched:sched_switch\n', 'events/enable': 'X\n',
                        'set_ftrace_pid': 'no pid\n', 'set_event_pid': '42\n',
                        'set_graph_function': 'vfs_read\n', 'set_graph_notrace': '',
                        'set_ftrace_filter': '#### all functions enabled ####\n',
                        'trace_clock': '[local] mono\n'}
            for name, value in controls.items():
                path = tracefs / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(value, encoding='utf-8')
            read_only_sudo = ('sudo() {\n'
                              '    [ "$#" -eq 3 ] && [ "$1" = cat ] && [ "$2" = -- ] || exit 99\n'
                              '    cat -- "$3"\n'
                              '}\n')
            command = read_only_sudo + recipe.replace('/sys/kernel/tracing', shlex.quote(str(tracefs)), 1)
            result = subprocess.run(['bash', '-eu', '-c', command], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(str(tracefs / 'set_ftrace_notrace'), result.stderr)
            self.assertEqual(result.stdout, ''.join(f'\n[{name}]\n{controls.get(name, "")}'
                                                   for name in ('set_event', 'events/enable', *capture.FILTERS,
                                                                'trace_clock')))
            self.assertEqual({path.relative_to(tracefs).as_posix(): path.read_text(encoding='utf-8')
                              for path in tracefs.rglob('*') if path.is_file()}, controls)

    def test_all_capture_case_shell_blocks_have_valid_syntax(self):
        for filename in GUIDES:
            blocks = shell_blocks(ROOT / filename)
            self.assertTrue(blocks, filename)
            for index, block in enumerate(blocks):
                with self.subTest(file=filename, block=index):
                    result = subprocess.run(['bash', '-n'], input=block, text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_user_mixed_recipes_are_accepted_by_the_actual_argument_parser(self):
        for filename in GUIDES:
            examples = 0
            for block in shell_blocks(ROOT / filename):
                for line in block.replace('\\\n', '').splitlines():
                    prefix = re.match(r'^(?:fgcapture|sudo "\$\(command -v fgcapture\)") (.*)$', line)
                    if not prefix:
                        continue
                    arguments = shlex.split(prefix[1])
                    if '--user' not in arguments and '--mixed' not in arguments:
                        continue
                    with self.subTest(file=filename, command=line):
                        parsed = capture.parser().parse_args(arguments)
                        self.assertEqual(parsed.command[0], '--')
                        self.assertTrue(parsed.command[1])
                        self.assertTrue(parsed.output)
                        self.assertTrue(parsed.args)
                        examples += 1
            self.assertGreaterEqual(examples, 2, filename)

    def test_capture_case_local_links_resolve(self):
        for filename in GUIDES:
            document = ROOT / filename
            targets = re.findall(r'\[[^\]\n]+\]\(([^)\s]+)\)', document.read_text(encoding='utf-8'))
            for target in targets:
                parsed = urlsplit(target)
                if parsed.scheme or not parsed.path:
                    continue
                with self.subTest(file=filename, target=target):
                    self.assertTrue((document.parent / unquote(parsed.path)).is_file())


@unittest.skipUnless(AVAILABLE, 'patched uftrace and gcc are required')
class NativeCaptureExampleTest(unittest.TestCase):
    @unittest.skipUnless(platform.machine() == 'x86_64', 'documented build uses x86_64 instrumentation')
    def test_exported_relative_source_paths_work_after_relocation(self):
        capture_recipe, report_recipe = quick_start_blocks(
            'uftrace.md', 'Make source paths portable before recording', level=3)
        with tempfile.TemporaryDirectory(prefix='fg-portable-source-') as directory:
            root = Path(directory)
            source_root = root / 'capture project'
            (source_root / 'samples').mkdir(parents=True)
            source = source_root / 'samples/demo_mixed.c'
            shutil.copyfile(ROOT / 'samples/demo_mixed.c', source)
            capture_tools = root / 'capture tools'
            analysis_tools = root / 'analysis tools'
            capture_tools.mkdir()
            analysis_tools.mkdir()
            for path, command in ((capture_tools / 'fgcapture', [sys.executable, str(ROOT / 'fgcapture')]),
                                  (capture_tools / 'fguftrace', [str(EXECUTABLE.resolve())]),
                                  (analysis_tools / 'fgreport', [sys.executable, str(ROOT / 'fgreport')])):
                path.write_text('#!/bin/sh\nexec ' + shlex.join(command) + ' "$@"\n', encoding='utf-8')
                path.chmod(0o755)

            without_mapping = '\n'.join(line for line in capture_recipe.splitlines()
                                        if '-fdebug-prefix-map=' not in line)
            for name, recipe in (('portable', capture_recipe), ('absolute', without_mapping)):
                scratch = root / f'{name} builds'
                scratch.mkdir()
                environment = dict(os.environ, TMPDIR=str(scratch),
                                   PATH=str(capture_tools) + os.pathsep + os.environ.get('PATH', os.defpath))
                recorded = subprocess.run(['bash', '-c', recipe], cwd=source_root, env=environment,
                                          text=True, capture_output=True, timeout=30)
                self.assertEqual(recorded.returncode, 0, recorded.stdout + recorded.stderr)
                export, = scratch.glob('*/capture.jsonl')
                analysis = root / name
                (analysis / 'samples').mkdir(parents=True)
                shutil.copyfile(export, analysis / 'capture.jsonl')
                shutil.copyfile(source, analysis / 'samples' / source.name)

            source_root.rename(root / 'moved away')
            self.assertFalse(source.exists())
            bash = shutil.which('bash')
            for name in ('portable', 'absolute'):
                with self.subTest(path_kind=name):
                    analysis = root / name
                    report = subprocess.run([bash, '-c', report_recipe], cwd=analysis,
                                            env=dict(os.environ, PATH=str(analysis_tools)),
                                            text=True, capture_output=True, timeout=20)
                    self.assertEqual(report.returncode, 0, report.stdout + report.stderr)
                    html = (analysis / 'capture.html').read_text(encoding='utf-8')
                    model = helpers.json_script(html, 'tlData')
                    names = [model['strings'][index] for index in model['cols']['name']]
                    receives = [str(line) for symbol, line in zip(names, model['cols']['line'])
                                if symbol == 'receive_frame']
                    self.assertEqual(len(receives), 2)
                    line = receives[1]
                    sources = model['sources']
                    position = sources['user_positions'][sources['user_callsites'][line]]
                    self.assertEqual(position[1], 49)
                    embedded_lines = helpers.json_script(html, 'fgSrcLines') or {}
                    if name == 'portable':
                        self.assertEqual(Path(position[0]), Path('samples/demo_mixed.c'))
                        pool = helpers.json_script(html, 'fgSrc')
                        self.assertIn('MSG_DONTWAIT', pool[embedded_lines[line]])
                    else:
                        self.assertEqual(Path(position[0]), source)
                        self.assertNotIn(line, embedded_lines)

    def test_demo_roundtrip_named_arguments_callers_and_both_import_paths(self):
        with tempfile.TemporaryDirectory(prefix='fg-capture-example-') as directory:
            root = Path(directory) / 'case with spaces'
            root.mkdir()
            source_directory = root / 'samples'
            source_directory.mkdir()
            source = source_directory / 'demo_mixed.c'
            shutil.copyfile(ROOT / 'samples/demo_mixed.c', source)
            tools = root / 'tools'
            tools.mkdir()
            executables = {
                'fgcapture': [sys.executable, str(ROOT / 'fgcapture')],
                'funcgraph': [sys.executable, str(ROOT / 'funcgraph.py')],
                'uftrace': [str(EXECUTABLE.resolve())],
            }
            for name, command in executables.items():
                launcher = tools / name
                launcher.write_text('#!/bin/sh\nexec ' + shlex.join(command) + ' "$@"\n')
                launcher.chmod(0o755)
            environment = dict(os.environ, FG_CONFIG=str(root / 'absent.ini'),
                               PATH=str(tools) + os.pathsep + os.environ.get('PATH', os.defpath))
            build, user, _ = quick_start_blocks('capture.md', 'Quick start')
            self.assertNotIn('sudo', build + user)
            recorded = subprocess.run(['bash', '-eu', '-c', build + user], cwd=root,
                                      env=environment, text=True, capture_output=True, timeout=30)
            self.assertEqual(recorded.returncode, 0, recorded.stdout + recorded.stderr)
            data = root / 'user.data'
            evidence = root / 'user.data.fgcapture'
            invocation = json.loads((evidence / 'command.json').read_text())
            self.assertIn('--auto-args', invocation)
            self.assertIn('.@callsite', invocation)
            self.assertFalse((evidence / 'tracefs-before.json').exists())
            exported = subprocess.run([str(EXECUTABLE.resolve()), 'dump', '--fgraph', '--srcline',
                '-d', str(data)], cwd=root, env=environment, text=True, capture_output=True, timeout=30)
            self.assertEqual(exported.returncode, 0, exported.stderr)
            records = [json.loads(line) for line in exported.stdout.splitlines()]
            self.assertEqual(records[-1], {'type': 'end', 'complete': True})
            self.assertFalse(any(record['type'] == 'lost' for record in records))
            dispatch = next(record for record in records if
                            record.get('name') == 'dispatch_datagram' and record['type'] == 'entry')
            self.assertEqual(dispatch['user_arg_names'], ['fd', 'buffer', 'length', 'peer', 'peer_size'])
            self.assertEqual(dispatch['user_args'][2], '512')
            self.assertEqual(len(dispatch['user_args']), 5)
            self.assertEqual([record['user_retval'] for record in records if
                              record.get('name') == 'receive_frame' and record['type'] == 'exit'], ['512', '-1'])
            trace = root / 'user.jsonl'
            trace.write_text(exported.stdout, encoding='utf-8')
            jsonl_report = root / 'jsonl.html'
            rendered = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), '--no-config',
                '--timeline', '--enable-fold', '--filter', '--user-src', str(root),
                '--output', str(jsonl_report), str(trace)], cwd=root, env=environment, text=True,
                capture_output=True, timeout=30)
            self.assertEqual(rendered.returncode, 0, rendered.stderr)
            reports = []
            for report in (root / 'user.html', jsonl_report):
                html = report.read_text(encoding='utf-8')
                model = helpers.json_script(html, 'tlData')
                sources = model['sources']
                self.assertEqual(invariant_errors(model), [])
                self.assertEqual(model['uftrace']['spaces'], ['user'])
                names = [model['strings'][name] for name in model['cols']['name']]
                detail = model['uftrace']['user_details'][str(model['cols']['line'][names.index('dispatch_datagram')])]
                self.assertEqual(detail['callsite']['name'], 'send_frame')
                symbol = detail['callsite']['symbol']
                self.assertGreaterEqual(symbol['offset'], 0)
                self.assertLess(symbol['offset'], symbol['size'])
                self.assertEqual(int(symbol['address'], 16) + symbol['offset'],
                                 int(detail['callsite']['retaddr'], 16) - 1)
                receives = [str(model['cols']['line'][index]) for index, name in enumerate(names)
                            if name == 'receive_frame']
                positions = [sources['user_positions'][sources['user_callsites'][line]] for line in receives]
                self.assertEqual([position[1] for position in positions], [47, 49])
                self.assertTrue(all('demo_mixed.c' in position[0] for position in positions))
                pool = helpers.json_script(html, 'fgSrc')
                source_lines = helpers.json_script(html, 'fgSrcLines')
                for line, number in zip(receives, (47, 49)):
                    excerpt = pool[source_lines[line]]
                    self.assertIn(f'demo_mixed.c:{number} · user call site', excerpt)
                    self.assertIn('source-line current-line', excerpt)
                    self.assertIn('receive_frame', excerpt)
                    self.assertNotIn('github.com/torvalds/linux', excerpt)
                reports.append(model)
            for field in ('n', 'cols', 'strings', 'uftrace', 'sources'):
                self.assertEqual(reports[0][field], reports[1][field], field)

            data.rename(root / 'capture.data')
            (root / 'demo_mixed').unlink()
            directory_recipe, _ = quick_start_blocks('uftrace.md', 'Open a recording you already have')
            command, *arguments = shlex.split(directory_recipe)
            self.assertEqual(command, 'funcgraph')
            config = root / 'broken.ini'
            config.write_text('invalid INI\n', encoding='utf-8')
            reopened = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *arguments], cwd=root,
                                      env=dict(environment, FG_CONFIG=str(config), FG_PRESET='missing-target'),
                                      text=True, capture_output=True, timeout=30)
            self.assertEqual(reopened.returncode, 0, reopened.stdout + reopened.stderr)
            basic = helpers.json_script((root / 'capture.html').read_text(encoding='utf-8'), 'tlData')
            for field in ('n', 'cols', 'strings', 'uftrace'):
                self.assertEqual(basic[field], reports[0][field], field)


if __name__ == '__main__':
    unittest.main()
