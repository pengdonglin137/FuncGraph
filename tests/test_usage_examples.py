"""Execute the bilingual offline recipes without a recorder or kernel image."""
import bz2
import csv
import gzip
import hashlib
from html import unescape
from importlib.util import find_spec
import json
import lzma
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
from urllib.parse import unquote, urljoin, urlsplit
from urllib.request import urlopen
from zipfile import ZipFile

import helpers
from fglib import cli, raw, timeline, viewer
from raw_fixture import container
from test_capture_examples import quick_start_blocks, shell_blocks
from test_timeline import invariant_errors
from test_uftrace_import import capture as uftrace_capture, stream as uftrace_stream


ROOT = Path(helpers.ROOT)
GUIDES = (ROOT / 'docs/examples.cn.md', ROOT / 'docs/examples.md')
CAPTURE_GUIDES = (ROOT / 'docs/capture.cn.md', ROOT / 'docs/capture.md')
READMES = (ROOT / 'README.cn.md', ROOT / 'README.md')
CLI_DOCS = (ROOT / 'docs/cli.cn.md', ROOT / 'docs/cli.md')
USER_GUIDES = (ROOT / 'docs/guide.cn.md', ROOT / 'docs/guide.en.md')
VIEWER_GUIDES = (ROOT / 'docs/viewer.cn.md', ROOT / 'docs/viewer.md')
REPORT_INTERNALS = (ROOT / 'docs/report-internals.cn.md', ROOT / 'docs/report-internals.md')
RAW_GUIDES = (ROOT / 'docs/raw-input.cn.md', ROOT / 'docs/raw-input.md')
UFTRACE_GUIDES = (ROOT / 'docs/uftrace.cn.md', ROOT / 'docs/uftrace.md')
KVM_GUIDES = (ROOT / 'docs/kvm.cn.md', ROOT / 'docs/kvm.md')
PIGZ_GUIDES = (ROOT / 'docs/pigz.cn.md', ROOT / 'docs/pigz.md')
RELEASE_GUIDES = (ROOT / 'docs/releasing.cn.md', ROOT / 'docs/releasing.md')
DESKTOP_GUIDES = (ROOT / 'integrations/kernelshark/preview-guide.md',
                  ROOT / 'integrations/kernelshark/preview-guide.en.md')
DESKTOP_REFERENCE = ROOT / 'integrations/kernelshark/README.md'
OPTION = re.compile(r'(?<![\w-])--?[a-zA-Z][\w-]*')


def heading_anchor(heading):
    return ''.join(character for character in heading.lower()
                   if character in '-_ ' or unicodedata.category(character)[0] not in 'PS').replace(' ', '-')


class UsageExamplesTest(unittest.TestCase):
    def diagnostic_recipe_arguments(self):
        recipes = [[block for block in shell_blocks(guide) if 'diagnostic.html' in block]
                   for guide in USER_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        launcher, *arguments = shlex.split(recipe)
        self.assertEqual(launcher, 'funcgraph')
        return arguments

    def test_bilingual_shell_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(GUIDES[0]), shell_blocks(GUIDES[1]))

    @unittest.skipUnless(shutil.which('bash'), 'needs Bash')
    def test_readme_install_stops_on_venv_or_pip_failure(self):
        recipes = [[block for block in shell_blocks(readme) if 'py3-none-any.whl' in block] for readme in READMES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        probe = '''
python3() {
    if [ "$1 $2" = '-m venv' ]; then
        return "$VENV_EXIT"
    fi
    printf 'unexpected system python\n'
}
source() { printf 'unexpected activation\n'; }
fgreport() { printf 'unexpected PATH launcher\n'; }
'''
        with tempfile.TemporaryDirectory(prefix='fg install ') as directory:
            home = Path(directory)
            bin_dir = home / '.venvs/funcgraph/bin'
            bin_dir.mkdir(parents=True)
            for name, script in (('python', 'printf "venv pip\\n"; exit 74'),
                                 ('fgreport', 'printf "unexpected venv launcher\\n"')):
                path = bin_dir / name
                path.write_text(f'#!/bin/sh\n{script}\n', encoding='utf-8')
                path.chmod(0o755)
            for venv_exit, expected_exit, expected_stdout in ((73, 73, ''), (0, 74, 'venv pip\n')):
                with self.subTest(venv_exit=venv_exit):
                    result = subprocess.run(['bash', '-c', probe + recipe], cwd=home,
                                            env=dict(os.environ, HOME=directory, VENV_EXIT=str(venv_exit)),
                                            text=True, capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, expected_exit, result.stderr)
                    self.assertEqual(result.stdout, expected_stdout)

    @unittest.skipUnless(shutil.which('bash'), 'needs Bash')
    def test_cpu_recipe_distinguishes_trimming_from_initial_display(self):
        recipes = [[block for block in shell_blocks(guide) if 'migrated-call.txt' in block]
                   for guide in GUIDES]
        self.assertEqual(*recipes)
        self.assertEqual(len(recipes[0]), 2)
        with tempfile.TemporaryDirectory(prefix='fg-migrated-call-') as directory:
            work = Path(directory)
            env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''))
            result = subprocess.run(['bash', '-eu', '-c', '\n'.join(recipes[0])], cwd=work,
                                    env=env, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            def read_report(name):
                html = (work / name).read_text(encoding='utf-8')
                model = helpers.json_script(html, 'tlData')
                tags = re.findall(r'<div class="line-container\b[^>]+>', html)
                return model, tags

            complete, complete_tags = read_report('migrated-call.html')
            trimmed, trimmed_tags = read_report('cpu-entry-0.html')
            display, display_tags = read_report('cpu-display-0.html')
            self.assertEqual(display.pop('initial_cpu'), 0)
            self.assert_models_equal(complete, display)
            self.assertEqual(complete_tags, display_tags)
            self.assertEqual(complete['strings'], ['handle_job', 'resume_job', 'after_job'])
            self.assertEqual(trimmed['strings'], ['handle_job', 'resume_job'])
            self.assertEqual(trimmed['cols']['parent'], [-1, 0])
            self.assertEqual(trimmed['cols']['cpu'], [0, 1])
            self.assertEqual(trimmed['cols']['eline'][0], 4)
            self.assertEqual(trimmed_tags, complete_tags[:4])
            self.assertRegex(trimmed_tags[3], r'id="L4".*data-cpu="1".*data-func="handle_job"')
            self.assertRegex(complete_tags[4], r'id="L5".*data-cpu="1".*data-func="after_job"')

    @unittest.skipUnless(shutil.which('bash') and shutil.which('mktemp'), 'needs Bash and mktemp')
    def test_documented_compare_export_checks_the_command_not_just_the_csv(self):
        recipes = [[block for block in shell_blocks(guide) if 'Current statistics: %s' in block]
                   for guide in GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-compare-export-') as directory:
            work = Path(directory)
            header = '# tracer: function_graph\n'
            baseline = header + '1.000000 | 0) worker-42 |  3.000 us |  base_only();\n'
            current = header + '1.000000 | 0) worker-42 |  5.000 us |  current_only();\n'
            (work / 'after.txt').write_text(current, encoding='utf-8')
            compressed = gzip.compress(baseline.encode('utf-8'))
            for case, payload in (('bad base', compressed[:-8]), ('valid base', compressed)):
                with self.subTest(case=case):
                    (work / 'before.txt.gz').write_bytes(payload)
                    temp_root = work / case
                    temp_root.mkdir()
                    env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                               FG_CONFIG=str(work / 'unused.ini'), TMPDIR=str(temp_root))
                    result = subprocess.run(['bash', '-c', recipe], cwd=work, env=env,
                                            capture_output=True, text=True, timeout=20)
                    artifacts, = temp_root.iterdir()
                    with (artifacts / 'current.csv').open(encoding='utf-8', newline='') as exported:
                        row, = csv.DictReader(exported)
                    self.assertEqual((row['name'], row['calls'], row['total']), ('current_only', '1', '5000'))
                    report = artifacts / 'compare.html'
                    if case == 'bad base':
                        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                        self.assertIn('cannot read comparison input', result.stderr)
                        self.assertNotIn('Compare report:', result.stdout)
                        self.assertFalse(report.exists())
                    else:
                        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                        self.assertIn(f'Compare report: {report}', result.stdout)
                        comparison = helpers.json_script(report.read_text(encoding='utf-8'), 'cmpData')
                        self.assertEqual(comparison['names'], ['before.txt.gz', 'after.txt'])
                        self.assertEqual({row[0] for row in comparison['rows']}, {'base_only', 'current_only'})

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'diff')), 'needs Bash and diff')
    def test_documented_identical_csvs_can_hide_estimated_durations(self):
        recipes = [[block for block in shell_blocks(guide) if 'diff -u timed.csv estimated.csv' in block]
                   for guide in GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        converter = shlex.join([sys.executable, str(ROOT / 'funcgraph.py')])
        launch = f'funcgraph() {{ {converter} "$@"; }}\n'
        with tempfile.TemporaryDirectory(prefix='fg-export-timing-') as directory:
            result = subprocess.run(['bash', '-eu', '-c', launch + recipe],
                                    cwd=directory, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            output = Path(directory) / 'build/export-timing'
            expected = (output / 'timed.csv').read_bytes()
            with (output / 'timed.csv').open(encoding='utf-8', newline='') as exported:
                row, = csv.DictReader(exported)
            self.assertEqual((row['name'], row['calls'], row['p99']), ('work', '1', '1000'))
            for name, mode, estimated in (('timed', 'compressed', False), ('from-timestamps', 'abs', True),
                                          ('estimated', 'compressed', True)):
                with self.subTest(name=name):
                    self.assertEqual((output / f'{name}.csv').read_bytes(), expected)
                    html = (output / f'{name}.html').read_text(encoding='utf-8')
                    model = helpers.json_script(html, 'tlData')
                    flags, = model['cols']['flags']
                    self.assertEqual(model['mode'], mode)
                    self.assertEqual(bool(flags & timeline.F_ESTIMATED), estimated)
                    evidence = json.loads((output / f'{name}.json').read_text(encoding='utf-8'))
                    function, = evidence['functions']
                    self.assertEqual(evidence['meta']['mode'], mode)
                    self.assertEqual(function['name'], 'work')
                    self.assertEqual(function['estimated_calls'], int(estimated))
                    self.assertEqual(function['incomplete_calls'], 0)
                    self.assertEqual(function['p99'], 1000)
            comparison = helpers.json_script((output / 'compare-timing.html').read_text(encoding='utf-8'), 'cmpData')
            self.assertEqual(comparison['names'], ['timed.txt', 'estimated.txt'])
            self.assertEqual(comparison['modes'], ['compressed', 'compressed'])
            self.assertEqual(comparison['rows'], [['work', 1, 1000, 1000, 1000, 0, 1, 1000, 1000, 1000, 0]])

    @unittest.skipUnless(shutil.which('bash'), 'needs Bash')
    def test_documented_function_totals_sum_concurrent_calls_and_include_off_cpu_time(self):
        recipes = [[block for block in shell_blocks(guide) if 'build/export-overlap' in block]
                   for guide in GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        converter = shlex.join([sys.executable, str(ROOT / 'funcgraph.py')])
        with tempfile.TemporaryDirectory(prefix='fg-export-overlap-') as directory:
            result = subprocess.run(['bash', '-c', recipe.replace('funcgraph ', converter + ' ', 1)],
                                    cwd=directory, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            output = Path(directory) / 'build/export-overlap'
            with (output / 'overlap.csv').open(encoding='utf-8', newline='') as exported:
                rows = {row['name']: row for row in csv.DictReader(exported)}
            self.assertEqual([int(rows['work'][field]) for field in ('calls', 'total', 'self')], [2, 10000, 8000])
            self.assertEqual(int(rows['child']['total']), 2000)

            model = helpers.json_script((output / 'overlap.html').read_text(encoding='utf-8'), 'tlData')
            columns = model['cols']
            self.assertEqual(model['t0'], 1000000000)
            self.assertEqual([model['strings'][name] for name in columns['name']], ['work', 'child', 'work'])
            self.assertEqual(columns['start'], [0, 3000, 0])
            self.assertEqual(columns['dur'], [5000, 2000, 5000])
            self.assertEqual(columns['parent'], [-1, 0, -1])
            self.assertEqual(columns['cpu'], [0, 0, 1])
            wait, = model['offcpu']
            self.assertEqual(model['tasks'][wait[0]]['pid'], 42)
            self.assertEqual(wait[1:3], [1000, 3000])

    def test_documented_statistics_handoff_does_not_send_html_metadata(self):
        recipes = [[block for block in shell_blocks(guide) if 'functions-to-share.csv' in block]
                   for guide in VIEWER_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        launcher, *arguments = shlex.split(recipe.replace('\\\n', ''))
        self.assertEqual(launcher, 'funcgraph')
        with tempfile.TemporaryDirectory(prefix='fg-stats-share-') as directory:
            root = Path(directory)
            recording = Path('private-capture/trace.txt')
            (root / recording.parent).mkdir()
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / recording)
            arguments[arguments.index('trace.txt')] = recording.as_posix()
            result = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *arguments], cwd=root,
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)

            report = (root / 'private-review.html').read_text(encoding='utf-8')
            self.assertIn('Text omitted', report)
            self.assertRegex(report, r'Hostname:</div><div class="info-value">[^<]+')
            self.assertIn(f'Ftrace File:</div><div class="info-value">{recording.as_posix()}</div>', report)
            self.assertIn('ubuf=0x4c7300', report)

            statistics = (root / 'functions-to-share.csv').read_text(encoding='utf-8')
            rows = csv.DictReader(statistics.splitlines())
            self.assertEqual(rows.fieldnames, ['name', 'calls', 'total', 'self', 'max', 'p50', 'p90', 'p99', 'errors'])
            recv, = (row for row in rows if row['name'] == '__x64_sys_recvfrom')
            self.assertEqual((recv['calls'], recv['p99']), ('2', '9129'))
            self.assertNotIn(recording.as_posix(), statistics)
            self.assertNotIn('0x4c7300', statistics)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'sha256sum', 'cmp')),
                         'needs Bash, sha256sum and cmp')
    def test_recording_handoff_verifies_copy_before_conversion(self):
        recipes = [[block for block in shell_blocks(guide) if 'trace.txt.sha256' in block] for guide in GUIDES]
        self.assertEqual(*recipes)
        capture_recipe, analysis_recipe = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-recording-handoff-') as directory:
            capture_dir = Path(directory) / 'capture machine'
            analysis_dir = Path(directory) / 'analysis machine'
            capture_dir.mkdir()
            analysis_dir.mkdir()
            original = capture_dir / 'trace.txt'
            shutil.copyfile(ROOT / 'samples/sample_io.txt', original)
            subprocess.run(['bash', '-c', capture_recipe], cwd=capture_dir, check=True, timeout=5)
            checksum = analysis_dir / 'trace.txt.sha256'
            expected = (capture_dir / checksum.name).read_bytes()

            trace = analysis_dir / original.name
            report = analysis_dir / 'trace-handoff.html'
            observe = ('report_python=$1; report_cli=$2\n'
                       'fgreport() { echo "fgreport invoked"; "$report_python" "$report_cli" "$@"; }\n')
            complete = original.read_bytes()
            (analysis_dir / 'other.txt').write_bytes(complete)
            cases = (
                ('unrelated checksum', complete, expected.replace(b'trace.txt', b'other.txt'), False),
                ('truncated copy', complete[:-100], expected, False),
                ('matching copy', complete, expected, True),
            )
            for case, content, manifest, valid in cases:
                with self.subTest(case=case):
                    trace.write_bytes(content)
                    checksum.write_bytes(manifest)
                    result = subprocess.run(['bash', '-c', observe + analysis_recipe, 'handoff-test',
                                             sys.executable, str(ROOT / 'fgreport')], cwd=analysis_dir,
                                            capture_output=True, text=True, timeout=30)
                    self.assertEqual(result.returncode == 0, valid, result.stdout + result.stderr)
                    self.assertEqual('fgreport invoked' in result.stdout, valid, result.stdout + result.stderr)
                    self.assertEqual(report.exists(), valid)

            model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
            self.assertEqual(invariant_errors(model), [])
            names = [model['strings'][index] for index in model['cols']['name']]
            self.assertEqual(names.count('__x64_sys_recvfrom'), 2)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'sha256sum', 'cmp')),
                         'needs Bash, sha256sum and cmp')
    def test_documented_binary_handoff_checks_the_original_container(self):
        recipes = [[block for block in shell_blocks(guide) if 'trace.dat.sha256' in block] for guide in GUIDES]
        self.assertEqual(*recipes)
        capture_recipe, verify_recipe = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-raw-handoff-') as directory:
            capture_dir = Path(directory) / 'capture machine'
            analysis_dir = Path(directory) / 'analysis machine'
            capture_dir.mkdir()
            analysis_dir.mkdir()
            recording = container(sched=True, sched_in_instance=True, instance='workload')
            (capture_dir / 'trace.dat').write_bytes(recording)
            subprocess.run(['bash', '-c', capture_recipe], cwd=capture_dir, check=True, timeout=5)
            checksum = analysis_dir / 'trace.dat.sha256'
            expected = (capture_dir / checksum.name).read_bytes()
            (analysis_dir / 'other.dat').write_bytes(recording)

            cases = (
                ('unrelated checksum', recording, expected.replace(b'trace.dat', b'other.dat'), False),
                ('truncated copy', recording[:-1], expected, False),
                ('matching copy', recording, expected, True),
            )
            for case, content, manifest, valid in cases:
                with self.subTest(case=case):
                    received = analysis_dir / 'trace.dat'
                    received.write_bytes(content)
                    checksum.write_bytes(manifest)
                    result = subprocess.run(['bash', '-c', verify_recipe], cwd=analysis_dir, capture_output=True,
                                            text=True, env={**os.environ, 'LC_ALL': 'C'}, timeout=5)
                    self.assertEqual(result.returncode == 0, valid, result.stdout + result.stderr)
                    self.assertEqual('trace.dat: OK' in result.stdout, valid, result.stdout + result.stderr)
                    self.assertEqual(received.read_bytes(), content)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'sha256sum', 'cmp', 'cp')),
                         'needs Bash, sha256sum, cmp and cp')
    def test_btf_handoff_verifies_both_inputs_and_preserves_recorded_returns(self):
        from test_btf import base_blob

        recipes = [[block for block in shell_blocks(guide) if 'typed-inputs.sha256' in block] for guide in GUIDES]
        self.assertEqual(*recipes)
        capture_recipe, analysis_recipe = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-btf-handoff-') as directory:
            root = Path(directory)
            capture_dir = root / 'capture machine'
            analysis_dir = root / 'analysis machine'
            capture_dir.mkdir()
            analysis_dir.mkdir()
            btf_source = root / 'target kernel.btf'
            btf_source.write_bytes(base_blob().blob())
            (capture_dir / 'trace.txt').write_text(
                '# tracer: function_graph\n'
                '1.000000 |   0)   task-42   |  ...1. |   1.000 us   |  ret_void(); /* ret=-22 */\n'
                '1.001000 |   0)   task-42   |  ...1. |   1.000 us   |  ret_int(); /* ret=-22 */\n', encoding='utf-8')
            capture_command = capture_recipe.replace('/sys/kernel/btf/vmlinux', shlex.quote(str(btf_source)))
            subprocess.run(['bash', '-c', capture_command], cwd=capture_dir, check=True, timeout=5)
            for name in ('trace.txt', 'kernel.btf', 'typed-inputs.sha256'):
                shutil.copyfile(capture_dir / name, analysis_dir / name)

            env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                       FG_CONFIG=str(root / 'unused.ini'))
            report_names = ('without-btf.html', 'with-kernel-btf.html')

            def analyze():
                return subprocess.run(['bash', '-c', analysis_recipe], cwd=analysis_dir, env=env,
                                      capture_output=True, text=True, timeout=15)

            checksum = analysis_dir / 'typed-inputs.sha256'
            complete = checksum.read_bytes()
            for entry in complete.splitlines(keepends=True):
                with self.subTest(partial_checksum=entry):
                    checksum.write_bytes(entry)
                    result = analyze()
                    self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn('Checksums do not match trace.txt and kernel.btf', result.stderr)
                    self.assertFalse(any((analysis_dir / report).exists() for report in report_names))
            checksum.write_bytes(complete)

            for name in ('trace.txt', 'kernel.btf'):
                with self.subTest(damaged=name):
                    artifact = analysis_dir / name
                    original = artifact.read_bytes()
                    artifact.write_bytes(original[:-1])
                    self.assertNotEqual(analyze().returncode, 0)
                    self.assertFalse(any((analysis_dir / report).exists() for report in report_names))
                    artifact.write_bytes(original)

            result = analyze()
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            for name, failing_calls in zip(report_names, (['ret_void', 'ret_int'], ['ret_int'])):
                with self.subTest(report=name):
                    model = helpers.json_script((analysis_dir / name).read_text(encoding='utf-8'), 'tlData')
                    calls = [model['strings'][index] for index in model['cols']['name']]
                    self.assertEqual(calls, ['ret_void', 'ret_int'])
                    self.assertEqual([model['strings'][index] for index in model['cols']['ret']], ['-22', '-22'])
                    self.assertEqual([calls[chain[0]] for chain in model['chains']], failing_calls)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'ln', 'mktemp')),
                         'needs Bash, ln and mktemp')
    def test_compare_recipe_labels_same_named_raw_recordings_in_base_current_order(self):
        recipes = [[block for block in shell_blocks(guide) if 'compare-named.html' in block] for guide in GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        try:
            raw._helper()
        except raw.RawInputError as error:
            if os.environ.get('FG_RAW_REQUIRED'):
                raise
            self.skipTest(str(error))
        base, current = container(), container(adjacent_calls=True)
        inputs = (('trace.dat', base, current), ('trace.dat.gz', gzip.compress(base), gzip.compress(current)))
        for name, base_contents, current_contents in inputs:
            with self.subTest(name=name), tempfile.TemporaryDirectory(prefix='fg compare labels ') as directory:
                root = Path(directory)
                scratch = root / 'scratch space'
                scratch.mkdir()
                (root / 'funcgraph').symlink_to(ROOT / 'funcgraph.py')
                config = root / 'funcgraph.ini'
                broken = 'not a valid INI file\n'
                config.write_text(broken, encoding='utf-8')
                recordings = {root / 'before' / name: base_contents, root / 'after' / name: current_contents}
                for path, content in recordings.items():
                    path.parent.mkdir()
                    path.write_bytes(content)
                env = dict(os.environ, PATH=os.pathsep.join((str(root), str(ROOT), os.environ.get('PATH', ''))),
                           FG_CONFIG=str(config), TMPDIR=str(scratch))
                result = subprocess.run(['bash', '-c', recipe.replace('trace=trace.dat\n', f'trace={name}\n')],
                                        cwd=root, env=env, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual(list(scratch.iterdir()), [])
                self.assertEqual(config.read_text(encoding='utf-8'), broken)
                report = (root / 'compare-named.html').read_text(encoding='utf-8')
                comparison = helpers.json_script(report, 'cmpData')
                self.assertEqual(comparison['names'], [f'base-{name}', f'current-{name}'])
                child, = [row for row in comparison['rows'] if row[0] == 'child']
                self.assertEqual((child[1:3], child[6:8]), ([1, 209], [3, 627]))
                for path, content in recordings.items():
                    self.assertFalse(path.is_symlink())
                    self.assertEqual(path.read_bytes(), content)

    def test_compare_recipe_aligns_recorded_tasks_when_pids_change(self):
        for guide in GUIDES:
            with self.subTest(guide=guide.name), tempfile.TemporaryDirectory(prefix='fg-compare-scope-') as directory:
                recipe, = [block for block in shell_blocks(guide) if 'compare-scope/by-comm.html' in block]
                root = Path(directory)
                env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''))
                result = subprocess.run(['bash', '-eo', 'pipefail', '-c', recipe], cwd=root, env=env,
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                output = root / 'build/examples/compare-scope'
                for report_name, expected_calls in (('by-pid.html', (0, 1)), ('by-comm.html', (1, 1))):
                    with self.subTest(report=report_name):
                        report = (output / report_name).read_text(encoding='utf-8')
                        comparison = helpers.json_script(report, 'cmpData')
                        self.assertEqual(comparison['names'], ['base.txt', 'current.txt'])
                        row, = comparison['rows']
                        self.assertEqual(row[0], 'handle_job')
                        self.assertEqual((row[1], row[6]), expected_calls)

    def test_compare_recipe_checks_module_identity_in_each_recording(self):
        recipes = [[block for block in shell_blocks(guide) if 'build/examples/compare-modules' in block]
                   for guide in GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-compare-modules-') as directory:
            env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''))
            result = subprocess.run(['bash', '-ec', recipe], cwd=directory, env=env,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            output = Path(directory) / 'build/examples/compare-modules'
            before = (output / 'base.html').read_text(encoding='utf-8')
            after = (output / 'compare-modules.html').read_text(encoding='utf-8')
            comparison = helpers.json_script(after, 'cmpData')
            self.assertEqual(comparison['names'], ['base.txt', 'current.txt'])
            row, = comparison['rows']
            self.assertEqual((row[0], row[1:3], row[6:8]), ('handle_packet', [1, 2000], [1, 6000]))
            for report, module in ((before, 'driver_a'), (after, 'driver_b')):
                with self.subTest(module=module):
                    model = helpers.json_script(report, 'tlData')
                    self.assertEqual(model['cols']['line'], [2])
                    module_index, = model['cols']['module']
                    self.assertEqual(model['strings'][module_index], module)
                    text_row = re.search(r'<div class="line-container[^>]*id="L2"[^>]*>.*?</div>', report)
                    self.assertIsNotNone(text_row, 'Missing line 2 from Text')
                    self.assertIn(f'handle_packet [{module}]();', unescape(re.sub(r'<[^>]+>', '', text_row[0])))

    def test_compare_recipe_aligns_the_workload_phase_instead_of_the_offset(self):
        recipe, = [block for block in shell_blocks(GUIDES[1]) if 'compare-phase/by-operation.html' in block]
        with tempfile.TemporaryDirectory(prefix='fg-compare-phase-') as directory:
            root = Path(directory)
            env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''))
            result = subprocess.run(['bash', '-ec', recipe], cwd=root, env=env,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            output = root / 'build/examples/compare-phase'
            for name, calls_and_inclusive in (('by-offset.html', (1, 4000, 0, 0)),
                                               ('by-operation.html', (1, 4000, 1, 6000))):
                with self.subTest(report=name):
                    comparison = helpers.json_script((output / name).read_text(encoding='utf-8'), 'cmpData')
                    self.assertEqual(comparison['names'], ['base.txt', 'current.txt'])
                    rows = {row[0]: row for row in comparison['rows']}
                    operation = rows['measured_operation']
                    self.assertEqual((*operation[1:3], *operation[6:8]), calls_and_inclusive)
                    self.assertEqual(set(rows), {'measured_operation', 'handle_job'} | (
                        {'poll_status'} if name == 'by-offset.html' else set()))
                    child = rows['handle_job']
                    self.assertEqual((child[1], child[6]), (operation[1], operation[6]))

    @unittest.skipUnless(sys.platform.startswith('linux') and
                         all(shutil.which(tool) for tool in ('bash', 'gzip', 'ln', 'mktemp')),
                         'needs Linux, Bash, gzip, ln and mktemp')
    def test_documented_compressed_path_and_pipe_produce_the_same_timeline(self):
        recipes = [[block for block in shell_blocks(guide)
                    if '-o trace.html trace.txt.gz' in block or 'gzip -dc -- trace.txt.gz | fgreport' in block]
                   for guide in USER_GUIDES]
        self.assertEqual(recipes[0], recipes[1])
        direct_recipe, pipe_recipe = recipes[1]
        sample = (ROOT / 'samples/sample_io.txt').read_bytes()
        with tempfile.TemporaryDirectory(prefix='fg compressed docs ') as directory:
            root = Path(directory)
            compressed = root / 'trace.txt.gz'
            valid = gzip.compress(sample)
            compressed.write_bytes(valid)
            output = root / 'from-stdin.html'
            env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                       FG_CONFIG=str(root / 'no-config.ini'))

            def execute(recipe, expected_input):
                result = subprocess.run(['bash', '-c', recipe], cwd=root, env=env,
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(compressed.read_bytes(), expected_input)
                self.assertEqual(list(root.glob('.fgreport.*')), [])
                return result

            def read_model(name):
                return helpers.json_script((root / name).read_text(encoding='utf-8'), 'tlData')

            result = execute(direct_recipe, valid)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = execute(pipe_recipe, valid)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(result.stdout.splitlines()[-1], f'Report: {output}')
            direct = read_model('trace.html')
            self.assertGreater(direct['n'], 0)
            self.assertEqual(invariant_errors(direct), [])
            self.assert_models_equal(direct, read_model(output.name))

            existing_report = output.read_bytes()
            result = execute(pipe_recipe, valid)
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotIn(f'Report: {output}', result.stdout)
            self.assertEqual(output.read_bytes(), existing_report)

            prefix = b''.join(sample.splitlines(keepends=True)[:100])
            truncated = gzip.compress(prefix) + valid[:10]
            compressed.write_bytes(truncated)
            before = (root / 'trace.html').read_bytes()
            result = execute(direct_recipe, truncated)
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('cannot read trace input', result.stderr)
            self.assertEqual((root / 'trace.html').read_bytes(), before)
            for has_existing_report in (True, False):
                with self.subTest(has_existing_report=has_existing_report):
                    if not has_existing_report:
                        output.unlink()
                    result = execute(pipe_recipe, truncated)
                    self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn('gzip:', result.stderr)
                    self.assertNotIn(f'Report: {output}', result.stdout)
                    if has_existing_report:
                        self.assertEqual(output.read_bytes(), existing_report)
                    else:
                        self.assertFalse(output.exists())

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'mktemp', 'cp')), 'needs Bash, mktemp and cp')
    def test_documented_remote_transfer_only_converts_a_successful_copy(self):
        recipes = [[block for block in shell_blocks(guide) if 'remote-report.html' in block]
                   for guide in USER_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        copy_stub = 'scp() { cp -- "$SOURCE_TRACE" "$2" || return; return "$TRANSFER_STATUS"; }\n'
        sample = (ROOT / 'samples/sample_io.txt').read_bytes()
        with tempfile.TemporaryDirectory(prefix='fg remote recipe ') as directory:
            root = Path(directory)
            source = root / 'source trace.txt'
            env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                       SOURCE_TRACE=str(source))
            for status, payload in ((1, b''.join(sample.splitlines(keepends=True)[:100])), (0, sample)):
                with self.subTest(transfer_status=status):
                    work = root / f'transfer {status}'
                    work.mkdir()
                    source.write_bytes(payload)
                    result = subprocess.run(['bash', '-c', copy_stub + recipe], cwd=work,
                                            env=dict(env, TRANSFER_STATUS=str(status)), text=True,
                                            capture_output=True, timeout=30)
                    self.assertEqual(result.returncode, status, result.stdout + result.stderr)
                    copied, = work.glob('remote-trace.*')
                    self.assertEqual((copied / 'trace.txt').read_bytes(), payload)
                    report = copied / 'remote-report.html'
                    if status:
                        self.assertFalse(report.exists())
                    else:
                        model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                        self.assertGreater(model['n'], 0)
                        self.assertIn(str(report), result.stderr)

    def test_documented_per_cpu_merge_distinguishes_time_from_input_order(self):
        recipe, = [shlex.split(block) for block in shell_blocks(GUIDES[1]) if 'merged.html' in block]
        launcher, *arguments = recipe
        self.assertEqual(launcher, 'fgreport')
        with tempfile.TemporaryDirectory(prefix='fg-merge-example-') as directory:
            root = Path(directory)
            (root / 'cpu0.txt').write_text('# tracer: function_graph\n'
                                          '  1000.000020 |   0) beta-23 |   1.000 us |  late();\n',
                                          encoding='utf-8')

            def convert(cpu_one_prefix):
                (root / 'cpu1.txt').write_text('# tracer: function_graph\n' + cpu_one_prefix
                                              + '   1) alpha-42 |   1.000 us |  early();\n',
                                              encoding='utf-8')
                result = subprocess.run([sys.executable, str(ROOT / launcher), *arguments], cwd=root,
                                        text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return result.stdout, (root / 'merged.html').read_text(encoding='utf-8')

            message, report = convert('  1000.000010 |')
            self.assertIn('Input: merged 2 inputs by timestamp', message)
            self.assertEqual(re.findall(r'data-func="(early|late)"', report), ['early', 'late'])
            model = helpers.json_script(report, 'tlData')
            self.assertEqual(model['mode'], 'abs')
            self.assertEqual(model['cols']['cpu'], [1, 0])
            self.assertEqual(model['cols']['start'], [0, 10000])

            message, report = convert('  1000.000020 |')
            self.assertIn('Input: merged 2 inputs by timestamp', message)
            self.assertEqual(re.findall(r'data-func="(early|late)"', report), ['late', 'early'])

            message, report = convert('')
            self.assertIn('Input: inputs without funcgraph-abstime: concatenated in the given order', message)
            self.assertEqual(re.findall(r'data-func="(early|late)"', report), ['late', 'early'])

    def test_documented_full_file_retry_removes_overlapping_split_input(self):
        recipe, = [shlex.split(block) for block in shell_blocks(GUIDES[1]) if 'full-only.html' in block]
        launcher, *arguments = recipe
        self.assertEqual(launcher, 'fgreport')
        with tempfile.TemporaryDirectory(prefix='fg-merge-overlap-') as directory:
            root = Path(directory)
            header = '# tracer: function_graph\n'
            first = '  1000.000010 |   0) worker-42 |   1.000 us |  handle_job();\n'
            second = '  1000.000020 |   1) helper-43 |   2.000 us |  handle_job();\n'
            (root / 'trace.txt').write_text(header + first + second, encoding='utf-8')
            (root / 'cpu0.txt').write_text(header + first, encoding='utf-8')
            overlap = ['-P', '-o', 'overlap.html', 'trace.txt', 'cpu0.txt', '--', '--no-config']
            for args, name, count, cpus in ((overlap, 'overlap.html', 3, [0, 0, 1]),
                                           (arguments, 'full-only.html', 2, [0, 1])):
                result = subprocess.run([sys.executable, str(ROOT / launcher), *args], cwd=root,
                                        text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                if name == 'overlap.html':
                    self.assertIn('Input: merged 2 inputs by timestamp', result.stdout)
                html = (root / name).read_text(encoding='utf-8')
                self.assertEqual(html.count('data-func="handle_job"'), count)
                model = helpers.json_script(html, 'tlData')
                self.assertEqual(model['n'], count)
                self.assertEqual(model['cols']['cpu'], cpus)

    def test_documented_graph_trimming_keeps_subtrees_but_not_unrelated_calls(self):
        recipe, = [block for block in shell_blocks(GUIDES[1]) if 'recv-only.html' in block]
        command, *args = shlex.split(recipe)
        self.assertEqual(command, 'fgreport')
        with tempfile.TemporaryDirectory(prefix='fg-trim-example-') as directory:
            root = Path(directory)
            samples = root / 'samples'
            samples.mkdir()
            shutil.copyfile(ROOT / 'samples/sample_io.txt', samples / 'sample_io.txt')
            completed = subprocess.run([sys.executable, str(ROOT / command), *args], cwd=root,
                                       text=True, capture_output=True, timeout=30)
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            html = (root / 'recv-only.html').read_text(encoding='utf-8')
            model = helpers.json_script(html, 'tlData')
            names = [model['strings'][index] for index in model['cols']['name']]
            self.assertEqual(model['n'], 58)
            self.assertEqual(names.count('__x64_sys_recvfrom'), 2)
            self.assertEqual(names.count('udp_recvmsg'), 2)
            self.assertNotIn('__x64_sys_sendto', names)
            self.assertNotIn('data-func="__x64_sys_sendto"', html)

            timeline_only = args.copy()
            timeline_only[timeline_only.index('recv-only.html')] = 'recv-only-timeline.html'
            completed = subprocess.run([sys.executable, str(ROOT / command), *timeline_only, '--no-text-view'],
                                       cwd=root, text=True, capture_output=True, timeout=30)
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            html = (root / 'recv-only-timeline.html').read_text(encoding='utf-8')
            model = helpers.json_script(html, 'tlData')
            self.assertTrue(model['no_text'])
            self.assertNotIn('data-func="__sys_recvfrom"', html)
            strings = model['strings']
            recvfrom_args = [strings[arg] for name, arg in zip(model['cols']['name'], model['cols']['args'])
                             if strings[name] == '__sys_recvfrom' and arg >= 0]
            self.assertEqual(len(recvfrom_args), 2)
            self.assertTrue(all('ubuf=0x4c7300' in value for value in recvfrom_args))

    def test_documented_export_separates_function_totals_and_error_chains(self):
        recipe, = [block for block in shell_blocks(GUIDES[1]) if 'build/exports/functions.csv' in block]
        with tempfile.TemporaryDirectory(prefix='fg-export-example-') as directory:
            root = Path(directory)
            samples = root / 'samples'
            samples.mkdir()
            shutil.copyfile(ROOT / 'samples/sample_io.txt', samples / 'sample_io.txt')
            for line in recipe.splitlines():
                command, *args = shlex.split(line)
                if command == 'funcgraph':
                    command = [sys.executable, str(ROOT / 'funcgraph.py')]
                else:
                    self.assertEqual(command, 'mkdir')
                    command = [command]
                completed = subprocess.run(command + args, cwd=root, text=True, capture_output=True, timeout=30)
                self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)

            output = root / 'build/exports'
            with (output / 'functions.csv').open(encoding='utf-8', newline='') as exported:
                functions = {row['name']: row for row in csv.DictReader(exported)}
            recvfrom = functions['__x64_sys_recvfrom']
            self.assertEqual((recvfrom['calls'], recvfrom['total'], recvfrom['errors']), ('2', '12134', '0'))
            self.assertEqual(functions['udp_recvmsg']['errors'], '1')
            analysis = json.loads((output / 'analysis.json').read_text(encoding='utf-8'))
            self.assertEqual(analysis['meta']['mode'], 'abs')
            self.assertEqual(len(functions), len(analysis['functions']))
            chain, = analysis['errors']
            self.assertEqual((chain['origin'], chain['top'], chain['errno'], chain['fate']),
                             ('udp_recvmsg', '__x64_sys_recvfrom', -11, 'user'))

    def test_documented_same_symbol_exports_keep_address_spaces_separate(self):
        recipe, = [block for block in shell_blocks(GUIDES[1]) if 'sample_same_symbol_before.jsonl' in block]
        with tempfile.TemporaryDirectory(prefix='fg-same-symbol-') as directory:
            environment = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                               TMPDIR=directory, FG_CONFIG=str(Path(directory) / 'missing.ini'))
            completed = subprocess.run(['bash', '-eu', '-c', recipe], cwd=ROOT, env=environment,
                                       capture_output=True, text=True, timeout=30)
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            self.assertIn('kernel process_request 1 6000', completed.stdout.splitlines())
            output, = Path(directory).glob('*/compare.html')
            with output.with_name('functions.csv').open(encoding='utf-8', newline='') as exported:
                csv_rows = list(csv.DictReader(exported))
            json_rows = json.loads(output.with_name('analysis.json').read_text(encoding='utf-8'))['functions']
            expected = [('kernel', 'process_request', 1, 6000, 6000), ('user', 'process_request', 1, 10000, 4000)]
            for rows in (csv_rows, json_rows):
                self.assertEqual(sorted((row['space'], row['name'], int(row['calls']), int(row['total']),
                                         int(row['self'])) for row in rows), expected)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'mktemp', 'sha256sum')),
                         'needs Bash, mktemp and sha256sum')
    def test_offline_install_does_not_run_pip_if_the_selected_wheel_cannot_be_verified(self):
        blocks = [quick_start_blocks(guide.name, heading, level=3) for guide, heading in zip(
            USER_GUIDES, ('在离线分析机上安装 wheel', 'Install a wheel on an offline analysis machine'))]
        self.assertEqual(blocks[0], blocks[1])
        recipe, convert = blocks[1]
        self.assertIn('"$venv/bin/funcgraph" --no-config', convert)
        filename = re.search(r'^WHEEL=(\S+)$', recipe, re.M)[1]
        expected = hashlib.sha256(b'wheel contents').hexdigest()
        other = hashlib.sha256(b'another release asset').hexdigest()
        with tempfile.TemporaryDirectory(prefix='fg offline docs ') as directory:
            root = Path(directory)
            home = root / 'home'
            previous = home / '.venvs/funcgraph-offline'
            previous.mkdir(parents=True)
            marker = previous / 'existing-install'
            marker.write_bytes(b'old environment')
            (root / 'other.txt').write_bytes(b'another release asset')
            selected = f'{expected}  {filename}\n'
            manifest = root / 'SHA256SUMS'
            wheel = root / filename
            probe = 'python3() { printf "started installation: %s\n" "$3"; return 73; }\n'
            for case, contents, entries in (
                ('missing file', None, selected),
                ('unlisted file', b'wheel contents', ''),
                ('checksum mismatch', b'bad wheel', selected),
                ('duplicate checksum entry', b'wheel contents', selected + selected),
                ('verified', b'wheel contents', selected),
            ):
                with self.subTest(case=case):
                    manifest.write_text(f'{other}  other.txt\n' + entries, encoding='ascii')
                    if contents is not None:
                        wheel.write_bytes(contents)
                    result = subprocess.run(['bash', '-c', probe + recipe], cwd=root,
                                            env=dict(os.environ, HOME=str(home), LC_ALL='C'), text=True,
                                            capture_output=True, timeout=15)
                    environments = list(previous.parent.glob('funcgraph-offline.*'))
                    self.assertEqual(marker.read_bytes(), b'old environment')
                    self.assertNotIn('Installed in:', result.stdout)
                    if case == 'verified':
                        self.assertEqual(result.returncode, 73, result.stderr)
                        self.assertIn(f'{filename}: OK', result.stdout)
                        venv, = environments
                        self.assertIn(f'started installation: {venv}', result.stdout)
                    else:
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertNotIn('started installation', result.stdout)
                        self.assertNotIn('other.txt: OK', result.stdout)
                        self.assertEqual(environments, [])

    def test_documented_ci_gate_rejects_insufficient_or_unreliable_timing_and_over_budget(self):
        blocks = [[block for block in shell_blocks(guide) if 'MAX_P99_NS=${MAX_P99_NS' in block]
                  for guide in USER_GUIDES]
        self.assertEqual(blocks[0], blocks[1])
        recipe, = blocks[1]
        converter = shlex.join([sys.executable, str(ROOT / 'funcgraph.py')])
        with tempfile.TemporaryDirectory(prefix='fg-ci-recipe-') as directory:
            root = Path(directory)
            (root / 'samples').mkdir()
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'samples/sample_io.txt')
            (root / 'count.txt').write_text('# tracer: function_graph\n 0) |  __x64_sys_recvfrom();\n')
            inputs = {
                'recorded.txt': ' 0)   1.000 us   |  work();\n',
                'estimated.txt': ' 0)               |  work();\n',
                'timestamp.txt': (
                    '1.000000 |   0)   worker-42   |  ...1. |               |  work() {\n'
                    '1.000001 |   0)   worker-42   |  ...1. |               |  } /* work */\n'),
                'no-return.txt': ' 0)   1.000 us   |  work();\n 0)               |  work() {\n',
                'no-entry.txt': ' 0)   1.000 us   |  } /* work */\n',
                'lost.txt': ' 0)   1.000 us   |  work();\nCPU:0 [LOST ? EVENTS]\n',
            }
            for name, content in inputs.items():
                (root / name).write_text('# tracer: function_graph\n' + content, encoding='utf-8')
            env = dict(os.environ)
            for variable in ('TRACE', 'FUNCTION', 'MIN_CALLS', 'MAX_P99_NS'):
                env.pop(variable, None)

            def run(**overrides):
                return subprocess.run(['bash', '-c', recipe.replace('funcgraph ', converter + ' ', 1)],
                                      cwd=root, env={**env, **overrides}, capture_output=True, text=True, timeout=30)

            result = run()
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('p99 9129 ns across 2 calls (limit 10000 ns)', result.stdout)
            self.assertTrue((root / 'ci-report.html').is_file())
            output = root / 'ci-analysis.json'
            self.assertEqual(json.loads(output.read_text())['meta']['mode'], 'abs')
            for overrides, diagnostic in (
                ({'MAX_P99_NS': '9000'}, 'p99 9129 ns exceeds 9000 ns'),
                ({'MIN_CALLS': '3'}, 'has 2 calls; need 3'),
                ({'FUNCTION': 'not_in_this_trace'}, 'not_in_this_trace was not recorded'),
                ({'TRACE': 'count.txt'}, 'recording has no usable timing'),
            ):
                with self.subTest(overrides=overrides):
                    result = run(**overrides)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertIn(diagnostic, result.stderr)
            self.assertEqual(json.loads(output.read_text())['meta']['mode'], 'count')

            evidence_cases = (
                ('recorded.txt', (0, 0, 0), 'p99 1000 ns across 1 calls'),
                ('estimated.txt', (1, 0, 0), 'has 1 estimated and 0 incomplete calls'),
                ('timestamp.txt', (1, 0, 0), 'has 1 estimated and 0 incomplete calls'),
                ('no-return.txt', (0, 1, 0), 'has 0 estimated and 1 incomplete calls'),
                ('no-entry.txt', (0, 1, 0), 'has 0 estimated and 1 incomplete calls'),
                ('lost.txt', (0, 0, 1), 'the report contains 1 lost-event markers'),
            )
            for trace, expected, message in evidence_cases:
                with self.subTest(trace=trace):
                    result = run(TRACE=trace, FUNCTION='work', MIN_CALLS='1')
                    valid = trace == 'recorded.txt'
                    self.assertEqual(result.returncode == 0, valid, result.stdout + result.stderr)
                    self.assertIn(message, result.stdout if valid else result.stderr)
                    analysis = json.loads(output.read_text(encoding='utf-8'))
                    row, = [row for row in analysis['functions'] if row['name'] == 'work']
                    self.assertEqual((row['estimated_calls'], row['incomplete_calls'],
                                      analysis['meta']['lost_markers']), expected)

            self.assertEqual(run().returncode, 0)
            previous = output.read_bytes()
            result = run(TRACE='missing.txt')
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('missing.txt', result.stderr)
            self.assertNotIn('p99', result.stdout + result.stderr)
            self.assertEqual(output.read_bytes(), previous)

    def test_bilingual_readme_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(READMES[0]), shell_blocks(READMES[1]))

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'cp', 'mktemp')),
                         'needs Bash, cp and mktemp')
    def test_readme_quick_start_records_then_generates_html(self):
        recipe, = (block for block in shell_blocks(READMES[1])
                   if block.startswith('type fgcapture fgreport'))
        converter = shlex.join([sys.executable, str(ROOT / 'fgreport')])
        shims = f'''\
sudo() {{
    [ "$#" = 6 ] && [ "$1" = "$RECORDER" ] && [ "$2" = -o ] && [ "$4" = -- ] &&
        [ "$5" = cat ] && [ "$6" = /etc/hostname ] || return 99
    [ "$CAPTURE_STATUS" = 0 ] || return "$CAPTURE_STATUS"
    cp -- "$TRACE_FIXTURE" "$3"
}}
fgreport() {{
    printf 'converter invoked\\n'
    {converter} "$@"
}}
'''
        with tempfile.TemporaryDirectory(prefix='fg quick start ') as directory:
            root = Path(directory)
            sample = ROOT / 'samples/sample_io.txt'
            broken_config = root / 'config.ini'
            broken_config.write_text('broken config before any section\n', encoding='utf-8')
            for status in (0, 12):
                with self.subTest(status=status):
                    work = root / str(status)
                    work.mkdir()
                    result = subprocess.run(
                        ['bash', '-c', shims + recipe], cwd=work,
                        env=dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                                 RECORDER=str(ROOT / 'fgcapture'), TRACE_FIXTURE=str(sample),
                                 CAPTURE_STATUS=str(status), FG_CONFIG=str(broken_config),
                                 FG_PRESET='unrelated-kernel'),
                        text=True, capture_output=True, timeout=30)
                    self.assertEqual(result.returncode, status, result.stdout + result.stderr)
                    self.assertEqual('converter invoked' in result.stdout, status == 0)
                    run, = work.glob('funcgraph-capture.*')
                    report = run / 'trace.html'
                    self.assertEqual(report.is_file(), status == 0)
                    if status == 0:
                        self.assertEqual((run / 'trace.txt').read_bytes(), sample.read_bytes())
                        self.assertIn(f'Generated interactive visualization: {report}', result.stdout)
                        model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                        self.assertGreater(model['n'], 0)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'cp', 'mktemp', 'tee')),
                         'needs Bash, cp, mktemp and tee')
    def test_logged_capture_keeps_the_trace_and_only_reports_success_when_written(self):
        marker = 'funcgraph-capture.XXXXXX'
        recipes = [[block.strip() for block in shell_blocks(guide) if marker in block and 'capture.log' in block]
                   for guide in CAPTURE_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        site = (ROOT / 'site/index.html').read_text(encoding='utf-8')
        published, = [unescape(block).strip() for block in re.findall(r'<pre>(.*?)</pre>', site, re.S)
                      if marker in block]
        self.assertEqual(published, recipe)
        converter = shlex.join([sys.executable, str(ROOT / 'fgreport')])
        shims = f'''\
sudo() {{
    [ "$#" = 6 ] && [ "$1" = "$RECORDER" ] && [ "$2" = -o ] && [ "$4" = -- ] &&
        [ "$5" = cat ] && [ "$6" = /etc/hostname ] || return 99
    cp -- "$TRACE_FIXTURE" "$3" || return
    printf 'fgcapture: command exited with %s\\n' "$WORKLOAD_STATUS"
    printf 'capture diagnostic\\n' >&2
    return "$CAPTURE_STATUS"
}}
fgreport() {{
    printf 'converter invoked\\n'
    [ "$REPORT_STATUS" = 0 ] || return "$REPORT_STATUS"
    {converter} "$@"
}}
'''
        with tempfile.TemporaryDirectory(prefix='fg capture walkthrough ') as directory:
            root = Path(directory)
            sample = ROOT / 'samples/sample_io.txt'
            bash = shutil.which('bash')
            for available, missing in (('fgcapture', 'fgreport'), ('fgreport', 'fgcapture')):
                with self.subTest(missing=missing):
                    isolated_path = root / available
                    isolated_path.mkdir()
                    (isolated_path / available).symlink_to(bash)
                    (isolated_path / 'mktemp').symlink_to(shutil.which('mktemp'))
                    result = subprocess.run(
                        [bash, '-c', 'sudo() { echo "unexpected sudo"; return 99; }\n' + recipe],
                        cwd=isolated_path, env=dict(os.environ, PATH=str(isolated_path)),
                        text=True, capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, 127, result.stdout + result.stderr)
                    self.assertIn('activate its virtual environment', result.stderr)
                    self.assertEqual(result.stdout, '')
                    self.assertFalse(list(isolated_path.glob('funcgraph-capture.*')))
            for label, capture_status, report_status, workload_status in (
                ('successful run', 0, 0, 0), ('failed capture', 12, 0, 0),
                ('failed conversion', 0, 13, 0), ('failed workload with saved trace', 0, 0, 7),
            ):
                with self.subTest(case=label):
                    working = root / label
                    working.mkdir()
                    previous = working / 'kernel.html'
                    previous.write_bytes(b'old report')
                    result = subprocess.run(
                        ['bash', '-c', shims + recipe], cwd=working,
                        env=dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                                 RECORDER=str(ROOT / 'fgcapture'), TRACE_FIXTURE=str(sample),
                                 CAPTURE_STATUS=str(capture_status), REPORT_STATUS=str(report_status),
                                 WORKLOAD_STATUS=str(workload_status)),
                        text=True, capture_output=True, timeout=30)
                    status = capture_status or report_status
                    self.assertEqual(result.returncode, status, result.stdout + result.stderr)
                    self.assertEqual('converter invoked' in result.stdout, capture_status == 0)
                    run, = working.glob('funcgraph-capture.*')
                    self.assertIn(f'Capture directory: {run}', result.stdout)
                    self.assertEqual((run / 'kernel.txt').read_bytes(), sample.read_bytes())
                    log = (run / 'capture.log').read_text(encoding='utf-8')
                    self.assertIn(f'command exited with {workload_status}', log)
                    self.assertIn('capture diagnostic', log)
                    self.assertEqual(previous.read_bytes(), b'old report')
                    report = run / 'kernel.html'
                    self.assertEqual(report.exists(), status == 0)
                    if status:
                        self.assertNotIn('Report: ', result.stdout)
                    else:
                        self.assertEqual(result.stdout.splitlines()[-1], f'Report: {report}')
                        model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                        self.assertGreater(model['n'], 0)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'cp', 'grep', 'mktemp')),
                         'needs Bash, cp, grep and mktemp')
    def test_sample_walkthrough_uses_the_local_sample_or_a_successful_download(self):
        recipes = [[block for block in shell_blocks(guide) if 'funcgraph-sample.XXXXXX' in block]
                   for guide in GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        converter = shlex.join([sys.executable, str(ROOT / 'funcgraph.py')])
        shims = f'''\
curl() {{
    printf 'download attempted\\n'
    [ "$#" = 4 ] && [ "$1" = -fL ] && [ "$2" = -o ] &&
        [ "$4" = https://raw.githubusercontent.com/pengdonglin137/FuncGraph/master/samples/sample_io.txt ] || return 99
    cp -- "$DOWNLOAD_FIXTURE" "$3" && return "$DOWNLOAD_STATUS"
}}
funcgraph() {{ printf 'converter invoked\\n'; {converter} "$@"; }}
'''
        sample = ROOT / 'samples/sample_io.txt'
        with tempfile.TemporaryDirectory(prefix='fg first run ') as directory:
            root = Path(directory)
            webpage = root / 'github-preview.html'
            webpage.write_text('<!doctype html><title>GitHub file preview</title>', encoding='utf-8')
            config = root / 'broken.ini'
            config.write_text('broken = outside INI section\n', encoding='utf-8')
            for label, local, download_fixture, download_status, converted in (
                ('successful download', False, sample, '0', True),
                ('failed download with sample bytes', False, sample, '18', False),
                ('downloaded preview page', False, webpage, '0', False),
                ('already downloaded', True, webpage, '99', True),
            ):
                with self.subTest(case=label):
                    working = root / label
                    working.mkdir()
                    previous = working / 'sample-report.html'
                    previous.write_bytes(b'old report')
                    if local:
                        shutil.copyfile(sample, working / sample.name)
                    result = subprocess.run(['bash', '-c', shims + recipe], cwd=working,
                                            env=dict(os.environ, FG_CONFIG=str(config),
                                                     DOWNLOAD_FIXTURE=str(download_fixture),
                                                     DOWNLOAD_STATUS=download_status),
                                            capture_output=True, text=True, timeout=30)
                    self.assertEqual(result.returncode == 0, converted, result.stdout + result.stderr)
                    self.assertEqual('download attempted' in result.stdout, not local)
                    self.assertEqual('converter invoked' in result.stdout, converted)
                    run, = working.glob('funcgraph-sample.*')
                    report = run / 'sample-report.html'
                    self.assertEqual(report.exists(), converted)
                    self.assertEqual(previous.read_bytes(), b'old report')
                    if not converted:
                        self.assertNotIn('Report: ', result.stdout)
                        if download_fixture == webpage:
                            self.assertIn('Expected the raw function_graph sample', result.stderr)
                        continue
                    self.assertEqual(result.stdout.splitlines()[-1], f'Report: {report}')
                    self.assertEqual((run / sample.name).read_bytes(), sample.read_bytes())
                    if local:
                        self.assertEqual((working / sample.name).read_bytes(), sample.read_bytes())
                    model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                    names = [model['strings'][index] for index in model['cols']['name']]
                    self.assertEqual(names.count('__x64_sys_sendto'), 1)

    def test_documented_existing_file_recipes(self):
        text_recipes = [[block for block in shell_blocks(readme) if block.startswith('FG_CONFIG=')]
                        for readme in READMES]
        self.assertEqual(*text_recipes)
        text_recipe, = text_recipes[0]
        assignment, launcher, *text_arguments = shlex.split(text_recipe)
        self.assertEqual((assignment, launcher), ('FG_CONFIG=/dev/null', 'fgreport'))
        site = (ROOT / 'site/index.html').read_text(encoding='utf-8').split('id="existing-file"', 1)[1]
        site_commands = re.findall(r'<pre><code>(funcgraph .*?)</code></pre>', site.split('</section>', 1)[0])
        raw_command, = (block.strip() for block in shell_blocks(RAW_GUIDES[1])
                        if '--input-format raw --output trace.html "trace.dat"' in block)
        _, jsonl_command = quick_start_blocks('uftrace.md', 'Open a recording you already have')
        site_text, site_jsonl, chinese_text, chinese_jsonl = map(unescape, site_commands)
        self.assertEqual(site_text, chinese_text)
        self.assertEqual(site_jsonl, chinese_jsonl)
        self.assertEqual(site_jsonl, jsonl_command.strip())
        with tempfile.TemporaryDirectory(prefix='fg-existing-file-') as directory:
            root = Path(directory)
            configuration = root / 'config.ini'
            broken = 'broken config before any section\n'
            configuration.write_text(broken, encoding='utf-8')
            environment = dict(os.environ, FG_CONFIG=str(configuration), FG_PRESET='unrelated-kernel')
            fixtures = {'trace.txt': ('sample_io.txt', '__x64_sys_recvfrom'),
                        'capture.jsonl': ('sample_mixed.jsonl', 'dispatch_datagram')}
            jsonl_arguments = ['trace.html' if argument == 'capture.html' else argument
                               for argument in shlex.split(jsonl_command)[1:]]

            def run(arguments, script='funcgraph.py', **overrides):
                return subprocess.run([sys.executable, str(ROOT / script), *arguments], cwd=root,
                                      env=dict(environment, **overrides), text=True, capture_output=True, timeout=30)

            for name, (sample, expected_call) in fixtures.items():
                with self.subTest(input=name):
                    shutil.copyfile(ROOT / 'samples' / sample, root / name)
                    report = root / 'trace.html'
                    if name == 'trace.txt':
                        result = run(text_arguments, 'fgreport', FG_CONFIG='/dev/null')
                    else:
                        result = run(jsonl_arguments)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn('Generated interactive visualization: trace.html', result.stdout.splitlines())
                    model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                    report.unlink()
                    self.assertIn(expected_call, [model['strings'][index] for index in model['cols']['name']])

            raw_recipe = shlex.split(raw_command)[1:]
            (root / 'trace.txt').rename(root / 'trace.dat')
            result = run(raw_recipe)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('raw input must be a trace-cmd trace.dat container', result.stderr)
            self.assertFalse((root / 'trace.html').exists())

            recordings = root / 'recordings'
            recordings.mkdir()
            trace = recordings / 'trace.txt'
            (root / 'trace.dat').rename(trace)
            original = trace.read_bytes()
            site_text_arguments = shlex.split(site_text)[1:]

            def convert_to(destination):
                paths = {'trace.txt': str(trace.relative_to(root)), 'trace.html': destination}
                return run([paths.get(argument, argument) for argument in site_text_arguments])

            directory = root / 'existing report directory'
            directory.mkdir()
            failed = convert_to(directory.name)
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn('Timeline: 485 slices', failed.stdout)
            self.assertIn('Error writing output file: report destination is not a regular file', failed.stderr)
            self.assertNotIn('Generated interactive visualization:', failed.stdout)
            self.assertEqual(list(directory.iterdir()), [])

            filename = 'new report.html'
            retried = convert_to(filename)
            self.assertEqual(retried.returncode, 0, retried.stdout + retried.stderr)
            self.assertIn(f'Generated interactive visualization: {filename}', retried.stdout.splitlines())
            self.assertIn('Resolved 0 module functions, 0 kernel functions', retried.stdout.splitlines())
            model = helpers.json_script((root / filename).read_text(encoding='utf-8'), 'tlData')
            self.assertEqual(model['n'], 485)
            self.assertFalse((recordings / filename).exists())
            self.assertEqual(trace.read_bytes(), original)
            self.assertEqual(configuration.read_text(encoding='utf-8'), broken)

    def test_documented_header_check_distinguishes_recordings_with_the_same_suffix(self):
        sections = [text.split(heading, 1)[1].split('\n### ', 1)[0] for text, heading in (
            (RAW_GUIDES[0].read_text(encoding='utf-8'), '\n### 识别来源不明的记录\n'),
            (RAW_GUIDES[1].read_text(encoding='utf-8'), '\n### Identify an unfamiliar recording\n'),
        )]
        recipes = [re.search(r'^  ```bash\n  (od .*?)\n  ```', section, re.M).group(1) for section in sections]
        self.assertEqual(recipes[0], recipes[1])
        signature = ' '.join(f'{byte:02x}' for byte in raw.MAGIC)
        for section in sections:
            self.assertIn(f'`{signature}`', section)
        command = shlex.split(recipes[0])[:-1]
        with tempfile.TemporaryDirectory(prefix='fg-header-check-') as directory:
            for index, (sample, is_binary) in enumerate((('trace.dat', True), ('samples/sample_io.txt', False),
                                                        ('samples/sample_mixed.jsonl', False))):
                with self.subTest(sample=sample):
                    path = Path(directory) / f'recording {index}.dat'
                    path.symlink_to(ROOT / sample)
                    result = subprocess.run(command + [str(path)], check=True, capture_output=True,
                                            text=True, timeout=5)
                    self.assertEqual(result.stdout.strip() == signature, is_binary)

    def test_documented_compressed_header_check_reads_the_inner_format(self):
        recipes = [[block for block in shell_blocks(guide) if 'recording.read(10)' in block]
                   for guide in RAW_GUIDES]
        self.assertEqual(recipes[0], recipes[1])
        recipe, = recipes[1]
        binary = container()
        text = (ROOT / 'samples/sample_io.txt').read_bytes()
        signature = raw.MAGIC.hex(' ')
        recordings = ((gzip.compress(binary), '.gz', 'gzip', signature),
                      (gzip.compress(text), '.gz', 'gzip', text[:10].hex(' ')),
                      (lzma.compress(binary), '.xz', 'lzma', signature),
                      (lzma.compress(binary, format=lzma.FORMAT_ALONE), '.lzma', 'lzma', signature),
                      (bz2.compress(binary), '.bz2', 'bz2', signature))
        with tempfile.TemporaryDirectory(prefix='fg-compressed-header-') as directory:
            root = Path(directory)
            for encoded, suffix, module, expected in recordings:
                with self.subTest(suffix=suffix, expected=expected):
                    name = 'recording with spaces.dat' + suffix
                    path = root / name
                    path.write_bytes(encoded)
                    command = recipe.replace('gzip', module).replace('recording.dat.gz', name)
                    result = subprocess.run(['bash', '-eu', '-c', command], cwd=root,
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout.strip(), expected)
                    self.assertFalse(path.with_suffix('').exists())

    def test_bilingual_desktop_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(DESKTOP_GUIDES[0]), shell_blocks(DESKTOP_GUIDES[1]))

    @unittest.skipUnless(shutil.which('bash'), 'needs Bash')
    def test_desktop_wheel_recipe_distinguishes_missing_files_and_unreadable_downloads(self):
        recipe, = [block for block in shell_blocks(DESKTOP_REFERENCE) if 'Missing desktop file:' in block]
        recipe = recipe.replace('funcgraph-<version>-py3-none-linux_x86_64.whl', 'download dir/desktop.whl')
        executable = 'bin/kernelshark'
        plugin = 'lib/plugin-funcgraph.so'
        with tempfile.TemporaryDirectory(prefix='fg-desktop-wheel-doc-') as directory:
            wheel = Path(directory) / 'download dir' / 'desktop.whl'
            wheel.parent.mkdir()
            cases = (
                ('desktop', {executable: b'ELF', plugin: b'ELF'}, 0, 'Found KernelShark and its FuncGraph plugin'),
                ('no desktop', {f'{executable}.backup': b'ELF'}, 1, f'Missing desktop file: {executable}'),
                ('no plugin', {executable: b'ELF'}, 1, f'Missing desktop file: {plugin}'),
                ('empty plugin', {executable: b'ELF', plugin: b''}, 1, f'Missing desktop file: {plugin}'),
                ('HTML download', b'<!DOCTYPE html>', 1, 'Cannot read wheel:'),
                ('missing download', None, 1, 'Cannot read wheel:'),
            )
            for label, contents, status, message in cases:
                with self.subTest(case=label):
                    wheel.unlink(missing_ok=True)
                    if isinstance(contents, dict):
                        with ZipFile(wheel, 'w') as archive:
                            for path, data in contents.items():
                                archive.writestr(f'fglib/_native/kernelshark/{path}', data)
                    elif contents is not None:
                        wheel.write_bytes(contents)
                    result = subprocess.run(['bash', '-eu', '-c', recipe], cwd=directory,
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, status, result.stdout + result.stderr)
                    self.assertIn(message, result.stderr if status else result.stdout)

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'tar', 'gzip')), 'needs Bash, tar and gzip')
    def test_desktop_install_recipe_does_not_overlay_a_previous_bundle(self):
        recipes = [[block for block in shell_blocks(guide) if block.startswith('install_dir=desktop-preview\n')]
                   for guide in DESKTOP_GUIDES]
        self.assertTrue(all(blocks == recipes[0] for blocks in recipes))
        recipe, = recipes[0]
        bundle_name = 'FuncGraph-Desktop-Preview'
        archive_name = f'{bundle_name}-linux-x86_64.tar.gz'
        with tempfile.TemporaryDirectory(prefix='fg-desktop-install-') as directory:
            download = Path(directory)
            source = download / 'staging' / bundle_name
            source.mkdir(parents=True)
            launcher = source / 'start'
            launcher.write_text('#!/bin/sh\ncat version\nprintf "%s\\n" "$PWD"\n', encoding='ascii')
            launcher.chmod(0o755)

            def pack(version):
                (source / 'version').write_text(version + '\n', encoding='ascii')
                subprocess.run(['tar', '-czf', archive_name, '-C', 'staging', bundle_name], cwd=download,
                               check=True, timeout=5)

            def install(name='desktop-preview'):
                command = recipe.replace('install_dir=desktop-preview', f'install_dir={shlex.quote(name)}', 1)
                return subprocess.run(['bash', '-c', command], cwd=download, text=True, capture_output=True,
                                      timeout=5)

            original = download / 'desktop-preview' / bundle_name
            pack('first version')
            result = install()
            self.assertEqual((result.returncode, result.stdout.splitlines()), (0, ['first version', str(original)]),
                             result.stderr)

            pack('second version')
            result = install()
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, '')
            self.assertEqual((original / 'version').read_text(encoding='ascii'), 'first version\n')

            upgraded = download / 'second release' / bundle_name
            result = install('second release')
            self.assertEqual((result.returncode, result.stdout.splitlines()), (0, ['second version', str(upgraded)]),
                             result.stderr)

            (download / archive_name).write_bytes(b'Not a gzip archive')
            result = install('failed extraction')
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, '')

    def test_desktop_runtime_recipe_requires_all_qt_files(self):
        recipe, = [block for block in shell_blocks(DESKTOP_GUIDES[1]) if 'Bundled Qt files present' in block]
        qt_files = ('bin/qt.conf', 'lib/libQt5Core.so.5', 'qt-plugins/platforms/libqxcb.so')
        with tempfile.TemporaryDirectory(prefix='fg-desktop-runtime-') as directory:
            runtime = Path(directory) / 'build/kernelshark'
            for missing in (None, *qt_files):
                with self.subTest(missing=missing):
                    for relative in qt_files:
                        path = runtime / relative
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_text('' if relative == missing else 'present', encoding='ascii')
                    result = subprocess.run(['bash', '-c', recipe], cwd=directory,
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode == 0, missing is None, result.stderr)
                    self.assertEqual(result.stdout.strip(), 'Bundled Qt files present' if missing is None else '')

    @unittest.skipUnless(sys.platform.startswith('linux') and all(shutil.which(tool) for tool in
                         ('bash', 'gcc', 'ldd')), 'needs Linux, Bash, GCC and ldd')
    def test_desktop_loader_recipe_catches_a_dependency_only_needed_by_a_plugin(self):
        recipe, = [block for block in shell_blocks(DESKTOP_GUIDES[1]) if 'LC_ALL=C ldd' in block]
        with tempfile.TemporaryDirectory(prefix='fg-desktop-loader-') as directory:
            runtime = Path(directory) / 'extracted bundle/build/kernelshark'
            gui = runtime / 'bin/kernelshark'
            platform_plugin = runtime / 'qt-plugins/platforms/libqxcb.so'
            glx_plugin = runtime / 'qt-plugins/xcbglintegrations/libqxcb-glx-integration.so'
            library = runtime / 'lib/libfuncgraph-doc-probe.so'
            for path in (gui, platform_plugin, glx_plugin, library):
                path.parent.mkdir(parents=True)

            def compile_probe(code, *options):
                subprocess.run(['gcc', '-x', 'c', '-', *options], input=code, text=True, check=True,
                               capture_output=True, timeout=10)

            compile_probe('int main(void) { return 0; }\n', '-o', gui)
            compile_probe('int probe(void) { return 1; }\n', '-shared', '-fPIC', '-o', library)
            compile_probe('extern int probe(void); int use_probe(void) { return probe(); }\n',
                          '-shared', '-fPIC', '-Wl,-rpath,$ORIGIN/../../lib', '-L', library.parent,
                          '-lfuncgraph-doc-probe', '-o', platform_plugin)

            def report():
                result = subprocess.run(['bash', '-c', recipe], cwd=runtime.parent.parent, text=True,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)
                return result.stdout.split(f'\n{platform_plugin.relative_to(runtime.parent.parent)}\n', 1)

            before_plugin, after_plugin = report()
            self.assertNotIn(library.name, before_plugin)
            self.assertRegex(after_plugin, rf'{re.escape(library.name)}\s+=>\s+/.+/{re.escape(library.name)}')
            self.assertIn(f'Missing or unreadable bundle file: {glx_plugin.relative_to(runtime.parent.parent)}',
                          after_plugin)
            library.unlink()
            _, after_plugin = report()
            self.assertRegex(after_plugin, rf'{re.escape(library.name)}\s+=>\s+not found')

    @unittest.skipUnless(shutil.which('bash'), 'needs Bash')
    def test_desktop_display_recipe_checks_glx_only_after_x11_connects(self):
        recipes = [[block for block in shell_blocks(guide) if 'xdpyinfo >/dev/null' in block]
                   for guide in DESKTOP_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        shim = '''
xdpyinfo() {
    if [ -z "${DISPLAY:-}" ]; then
        printf '%s\n' 'xdpyinfo: unable to open display' >&2
        return 1
    fi
    printf '%s\n' 'server details'
}
glxinfo() {
    [ "$#" -eq 1 ] && [ "$1" = -B ] || return 98
    if [ "$PROBE_GLX" = unavailable ]; then
        printf '%s\n' "Error: couldn't find RGB GLX visual or fbconfig" >&2
    else
        printf '%s\n' 'OpenGL renderer string: test renderer' 'OpenGL version string: 4.5'
    fi
}
'''
        for display, glx in (('', 'unavailable'), (':test', 'unavailable'), (':test', 'available')):
            with self.subTest(display=display, glx=glx):
                result = subprocess.run(['bash', '-c', shim + recipe],
                                        env=dict(os.environ, DISPLAY=display, PROBE_GLX=glx),
                                        capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, 0 if display else 1, result.stdout + result.stderr)
                self.assertTrue(result.stdout.startswith(f'DISPLAY={display or "<unset>"}\n'))
                self.assertNotIn('server details', result.stdout)
                self.assertEqual('X11 display is reachable.' in result.stdout, bool(display))
                self.assertEqual('unable to open display' in result.stderr, not display)
                self.assertEqual('GLX visual' in result.stderr, bool(display) and glx == 'unavailable')
                self.assertEqual('OpenGL renderer string:' in result.stdout, glx == 'available')

    @unittest.skipUnless(sys.platform.startswith('linux') and all(shutil.which(tool) for tool in
                         ('bash', 'cp')), 'needs Linux, Bash and cp')
    def test_desktop_session_recovery_preserves_mtime_without_replacing_existing_paths(self):
        recipes = [[block for block in shell_blocks(guide) if 'backup=' in block and '--preserve=timestamps' in block]
                   for guide in DESKTOP_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg session restore ') as directory:
            root = Path(directory)
            backup = root / 'verified backup.dat'
            backup.write_bytes(container())
            timestamp = 1_700_000_000_123_456_789
            os.utime(backup, ns=(timestamp, timestamp))
            saved = root / 'saved recording.dat'
            restore = recipe.replace("'/path/to/verified-backup/trace.dat'", shlex.quote(str(backup)))
            restore = restore.replace("'/path/from/the-error/trace.dat'", shlex.quote(str(saved)))

            def run():
                return subprocess.run(['bash', '-c', restore], cwd=root,
                                      capture_output=True, text=True, timeout=5)

            result = run()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(saved.read_bytes(), backup.read_bytes())
            self.assertEqual(saved.stat().st_mtime_ns, backup.stat().st_mtime_ns)

            saved.write_bytes(b'keep the existing file')
            result = run()
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn('Refusing to replace:', result.stderr)
            self.assertEqual(saved.read_bytes(), b'keep the existing file')

            saved.unlink()
            missing = root / 'missing target.dat'
            saved.symlink_to(missing)
            result = run()
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn('Refusing to replace:', result.stderr)
            self.assertEqual(Path(os.readlink(saved)), missing)
            self.assertFalse(missing.exists())

    @unittest.skipUnless(shutil.which('sha256sum'), 'needs sha256sum')
    def test_desktop_download_recipe_verifies_only_the_selected_archive(self):
        filename = 'FuncGraph-Desktop-Preview-linux-x86_64.tar.gz'
        recipe, = [block for block in shell_blocks(DESKTOP_GUIDES[1])
                   if f'archive={filename}' in block and 'SHA256SUMS' in block]
        checksum = hashlib.sha256(b'desktop archive').hexdigest()
        selected = f'{checksum}  {filename}\n'
        with tempfile.TemporaryDirectory(prefix='fg-desktop-download-') as directory:
            root = Path(directory)
            archive = root / filename
            manifest = root / 'SHA256SUMS'
            for content, entries, valid in (
                (None, selected, False),
                (b'desktop archive', selected, True),
                (b'desktop archive', '', False),
                (b'desktop archive', selected + selected, False),
                (b'different release', selected, False),
            ):
                with self.subTest(content=content, entries=entries):
                    if content is not None:
                        archive.write_bytes(content)
                    manifest.write_text(f'{checksum}  other-release-asset.whl\n' + entries, encoding='ascii')
                    result = subprocess.run(['bash', '-c', recipe], cwd=root, text=True, capture_output=True,
                                            env={**os.environ, 'LC_ALL': 'C'}, timeout=5)
                    self.assertEqual(result.returncode == 0, valid, result.stdout + result.stderr)
                    self.assertNotIn('other-release-asset.whl:', result.stdout + result.stderr)
                    if valid:
                        self.assertEqual(result.stdout.strip(), f'{filename}: OK')

    def test_bilingual_raw_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(RAW_GUIDES[0]), shell_blocks(RAW_GUIDES[1]))

    @unittest.skipUnless(shutil.which('trace-cmd'), 'trace-cmd not installed')
    def test_documented_raw_event_queries_distinguish_entries_returns_and_switches(self):
        graph, switches = (shlex.split(block) for block in quick_start_blocks(
            'raw-input.md', 'Check function entries, returns, and scheduler switches by PID', level=4))
        with tempfile.TemporaryDirectory(prefix='fg-raw-task-evidence-') as directory:
            work = Path(directory)
            (work / 'Demo/Inline').mkdir(parents=True)
            (work / 'Demo/incomplete-task.dat').write_bytes(container(args=False, warmup_pages=1))
            (work / 'Demo/Inline/inline-demo.dat').write_bytes(container(retaddr=True, dynamic_args=True))
            (work / 'Demo/wake-flow.dat').write_bytes(container(
                sched=True, sched_only=True, blocked_reason=True, sched_scale=1000,
                migrate_wait=True, waking_flags=0))

            def report(command):
                return subprocess.run(command, cwd=work, capture_output=True, text=True, timeout=20)

            for path, pid, entry, entries, returns in (
                (graph[3], 7, 'funcgraph_entry', None, 0),
                (graph[3], 42, 'funcgraph_entry', 2, 2),
                (graph[3], 999, 'funcgraph_entry', 0, 0),
                ('Demo/Inline/inline-demo.dat', 42, 'fgraph_retaddr_entry', 2, 2),
            ):
                with self.subTest(path=path, pid=pid):
                    result = report(graph[:3] + [path] + graph[4:-1] + [graph[-1].replace('== 7', f'== {pid}')])
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    count = result.stdout.count(f': {entry}:')
                    if entries is None:
                        self.assertGreater(count, 0, result.stdout)
                    else:
                        self.assertEqual(count, entries, result.stdout)
                    self.assertEqual(result.stdout.count(': funcgraph_exit:'), returns, result.stdout)

            result = report(switches)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            out, back = [line for line in result.stdout.splitlines() if ': sched_switch:' in line]
            self.assertRegex(out, r'\[000\].*1\.000200000:.*\bprev_pid=42\b')
            self.assertRegex(back, r'\[001\].*1\.000250000:.*\bnext_pid=42\b')
            bad_filter = report(switches[:3] + ['Demo/Inline/inline-demo.dat'] + switches[4:])
            self.assertNotEqual(bad_filter.returncode, 0)
            self.assertIn('Failed to create event filter', bad_filter.stderr)

    def test_documented_raw_format_check_rejects_noncontainers_without_publishing(self):
        recipes = [[block for block in shell_blocks(guide) if 'recording-raw.html' in block] for guide in RAW_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        command = [sys.executable, str(ROOT / 'fgreport'), *shlex.split(recipe)[1:]]
        recordings = (
            ('trace-cmd report -R field text', b'cpus=1\nworker-42 [000] 1.000001: funcgraph_entry: func=work depth=0\n'),
            ('ftrace text', (ROOT / 'samples/sample_io.txt').read_bytes()),
            ('uftrace JSONL', (ROOT / 'samples/sample_mixed.jsonl').read_bytes()),
            ('gzip without its suffix', gzip.compress(container())),
        )
        with tempfile.TemporaryDirectory(prefix='fg-raw-format-check-') as directory:
            work = Path(directory)
            env = dict(os.environ, FG_CONFIG=str(work / 'unused.ini'), CC='/nonexistent')
            report = work / 'recording-raw.html'
            for kind, content in recordings:
                with self.subTest(kind=kind):
                    (work / 'recording.dat').write_bytes(content)
                    result = subprocess.run(command, cwd=work, env=env, capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                    self.assertIn('raw input must be a trace-cmd trace.dat container', result.stderr)
                    self.assertFalse(report.exists())
            report.write_bytes(b'previous report')
            result = subprocess.run(command, cwd=work, env=env, capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
            self.assertEqual(report.read_bytes(), b'previous report')

    def test_bilingual_kvm_recipes_stay_identical(self):
        self.assertEqual(shell_blocks(KVM_GUIDES[0]), shell_blocks(KVM_GUIDES[1]))

    def test_headless_sidecar_recipe_checks_only_referenced_resources(self):
        recipes = [[block for block in shell_blocks(guide) if 'Sidecar OK:' in block]
                   for guide in VIEWER_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-sidecar-check-') as directory:
            root = Path(directory)
            report = root / 'trace report'
            subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), '--no-config', '--timeline', '--text-view',
                            '--report-mode', 'sidecar', '--output', str(report),
                            str(ROOT / 'samples/sample_io.txt')], capture_output=True, check=True, timeout=30)
            entry = report / 'index.html'
            descriptor = helpers.json_script(entry.read_text(encoding='utf-8'), 'fgDataManifest')
            manifest_path = report / descriptor['manifest']['file']
            resources = json.loads(manifest_path.read_bytes())['resources']
            text = manifest_path.parent / resources['fgText']['file']
            original = text.read_bytes()
            stale = report / ('data-' + '0' * 32)
            stale.mkdir()
            (stale / 'manifest.json').write_bytes(b'old and incomplete')
            command = recipe.replace('python3 - "trace-report"',
                                     f'{shlex.quote(sys.executable)} - {shlex.quote(report.name)}', 1)

            def check():
                return subprocess.run(['bash', '-c', command], cwd=root, capture_output=True,
                                      text=True, timeout=10)

            result = check()
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(f'Sidecar OK: {len(resources)} resources verified', result.stdout)
            text.write_bytes(bytes([original[0] ^ 1]) + original[1:])
            result = check()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(f'Size or checksum mismatch: {text.relative_to(root)}', result.stderr)
            text.unlink()
            result = check()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(f'Missing or non-regular file: {text.relative_to(root)}', result.stderr)
            text.write_bytes(original)
            result = check()
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_report_output_recovery_recipe_leaves_previous_files_intact(self):
        recipes = [[block for block in shell_blocks(guide) if 'reports/trace-v2 trace.txt' in block]
                   for guide in VIEWER_GUIDES]
        self.assertEqual(recipes[0], recipes[1])
        recipe, = recipes[0]
        setup, generate = recipe.splitlines()
        self.assertEqual(shlex.split(setup), ['mkdir', '-p', 'reports'])
        launcher, *arguments = shlex.split(generate)
        self.assertEqual(launcher, 'funcgraph')
        with tempfile.TemporaryDirectory(prefix='fg-output-docs-') as directory:
            root = Path(directory)
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'trace.txt')
            subprocess.run(shlex.split(setup), cwd=root, check=True, timeout=10)
            previous = root / 'reports/trace-v1'
            previous.mkdir()
            (previous / 'index.html').write_bytes(b'previous report without the hidden marker')

            def run(options):
                return subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *options],
                                      cwd=root, text=True, capture_output=True, timeout=20)

            refused = ['reports/trace-v1' if option == 'reports/trace-v2' else option for option in arguments]
            result = run(refused)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('refusing to overwrite an unmanaged non-empty directory', result.stderr)
            result = run(arguments)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            destination = root / 'reports/trace-v2'
            self.assertTrue((destination / '.funcgraph-sidecar').is_file())
            self.assertTrue(any(destination.glob('data-*/timeline.json')))
            self.assertEqual(list(previous.iterdir()), [previous / 'index.html'])
            self.assertEqual((previous / 'index.html').read_bytes(), b'previous report without the hidden marker')

    def test_documented_remote_viewer_keeps_the_same_loopback_port(self):
        sections = [document.read_text(encoding='utf-8').split(heading, 1)[1].split('\n## ', 1)[0]
                    for document, heading in zip(VIEWER_GUIDES, ('### 用本机浏览器查看远端 sidecar',
                                                                '### Open a remote sidecar in your local browser'))]
        recipes = [re.findall(r'^   ```bash\n   (.+)\n   ```', section, re.M) for section in sections]
        self.assertEqual(recipes[0], recipes[1])
        viewer_recipe, forward_recipe = map(shlex.split, recipes[1])
        self.assertEqual(viewer_recipe[0], 'fgview')
        self.assertNotIn('--open', viewer_recipe)
        port = viewer_recipe[viewer_recipe.index('--port') + 1]
        self.assertGreater(int(port), 0)
        self.assertEqual(forward_recipe[0], 'ssh')
        self.assertIn('-N', forward_recipe)
        self.assertIn('ExitOnForwardFailure=yes', forward_recipe)
        self.assertEqual(forward_recipe[forward_recipe.index('-L') + 1], f'127.0.0.1:{port}:127.0.0.1:{port}')

    def test_bilingual_uftrace_import_recipes_stay_identical(self):
        self.assertEqual(quick_start_blocks('uftrace.cn.md', '打开已有记录'),
                         quick_start_blocks('uftrace.md', 'Open a recording you already have'))
        self.assertEqual(quick_start_blocks('uftrace.cn.md', '生成报告'),
                         quick_start_blocks('uftrace.md', 'Generate a report'))

    def test_documented_uftrace_compare_keeps_base_order_and_address_spaces(self):
        recipes = [quick_start_blocks('uftrace.cn.md', '对比两份 uftrace 采集目录'),
                   quick_start_blocks('uftrace.md', 'Compare two uftrace recording directories')]
        self.assertEqual(*recipes)
        _, _, offline = recipes[0]
        launcher, *args = shlex.split(offline)
        self.assertEqual(launcher, 'fgreport')
        with tempfile.TemporaryDirectory(prefix='fg-uftrace-compare-docs-') as directory:
            root = Path(directory)
            records = uftrace_capture()
            (root / 'before.jsonl').write_text(uftrace_stream(records[:4]), encoding='utf-8')
            (root / 'after.jsonl').write_text(uftrace_stream(records), encoding='utf-8')
            command = [sys.executable, str(ROOT / launcher), *args]
            environment = dict(os.environ, PATH=str(root), FG_CONFIG=str(root / 'missing.ini'))
            report = root / 'compare-offline.html'

            rejected = subprocess.run(command + ['--graph', '^main$'], cwd=root, env=environment,
                                      capture_output=True, text=True, timeout=20)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn('CLI pre-filters are not supported for uftrace', rejected.stderr)
            self.assertFalse(report.exists())

            result = subprocess.run(command, cwd=root, env=environment, capture_output=True,
                                    text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            comparison = helpers.json_script(report.read_text(encoding='utf-8'), 'cmpData')
            self.assertEqual(comparison['names'], ['before.jsonl', 'after.jsonl'])
            calls = {row[11]: (row[1], row[6]) for row in comparison['rows'] if row[0] == 'work<int>'}
            self.assertEqual(calls, {'user': (1, 1), 'kernel': (0, 1)})

    @unittest.skipUnless(find_spec('elftools') and all(shutil.which(tool) for tool in
                         ('bash', 'git', 'gcc', 'nm', 'addr2line')), 'needs Bash, Git, GCC, binutils and pyelftools')
    def test_documented_source_pins_code_independently_of_web_links(self):
        recipe, = [block for block in shell_blocks(GUIDES[1]) if 'pinned-source.html' in block]
        offline_recipes = [[block for block in shell_blocks(guide) if 'offline-source.html' in block]
                           for guide in GUIDES]
        self.assertEqual(*offline_recipes)
        offline_recipe, = offline_recipes[0]
        launcher = shlex.quote(sys.executable) + ' ' + shlex.quote(str(ROOT / 'funcgraph.py'))
        with tempfile.TemporaryDirectory(prefix='fg-pinned-source-') as directory:
            root = Path(directory)
            source_tree = root / 'source tree'
            source = source_tree / 'fs/read_write.c'
            source.parent.mkdir(parents=True)
            recorded_source = ('int fixture_target(int value) {\n    return value + 17;\n}\n'
                               'int fixture_caller(void) {\n    return fixture_target(5);\n}\n'
                               'int main(void) { return fixture_caller(); }\n')

            def git(*command):
                result = subprocess.run(['git', '-C', str(source_tree), '-c', 'user.name=FuncGraph test',
                                         '-c', 'user.email=test@example.invalid', '-c', 'commit.gpgsign=false',
                                         '-c', 'core.hooksPath=/dev/null', *command],
                                        check=True, capture_output=True, text=True, timeout=10)
                return result.stdout.strip()

            def commit_fixture(text, label):
                source.write_text(text, encoding='utf-8')
                git('add', 'fs/read_write.c')
                git('commit', '-qm', label)
                return git('rev-parse', 'HEAD')

            git('init', '-q')
            recorded_rev = commit_fixture(recorded_source, 'Recorded build')
            image = root / 'vmlinux'
            subprocess.run(['gcc', '-g', '-O0', '-fno-pie', '-no-pie', '-o', image, source],
                           check=True, capture_output=True, timeout=20)
            updated_rev = commit_fixture(recorded_source.replace('value + 17', 'value + 99'), 'Different source')
            symbols = subprocess.check_output(['nm', '-S', image], text=True, timeout=10)
            size = re.search(r'^\w+ ([0-9a-f]+) T fixture_caller$', symbols, re.M)[1]
            (root / 'trace.txt').write_text('# tracer: function_graph\n'
                                          ' 0)   1.000 us    |  fixture_target(value=5); '
                                          f'/* <-fixture_caller+0x1/0x{int(size, 16):x} */\n', encoding='utf-8')
            env = dict(os.environ, KERNEL_SRC=str(source_tree), KERNEL_REV=recorded_rev,
                       SOURCE_FILE='fs/read_write.c', SOURCE_LINE='2', VMLINUX=str(image),
                       CROSS_COMPILE='', LLVM='', DEBUGINFOD_URLS='')

            def generate(block, output, **variables):
                command = block.replace('funcgraph ', f'{launcher} ', 1)
                result = subprocess.run(['bash', '-eo', 'pipefail', '-c', command], cwd=root,
                                        env=dict(env, **variables), capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                page = (root / output).read_text(encoding='utf-8')
                data = helpers.json_script(page, 'tlData')
                self.assertEqual(data['n'], 1)
                self.assertEqual(data['strings'][data['cols']['name'][0]], 'fixture_target')
                caller = data['cols']['caller'][0]
                frame, = data['sources']['callers'][str(caller)]
                self.assertEqual(frame[:2], ['fixture_caller', 'fs/read_write.c'])
                snippet = ' '.join(helpers.json_script(page, 'fgSrc'))
                body = unescape(re.sub(r'<[^>]+>', '', snippet))
                self.assertIn('return value + 17;', body)
                self.assertNotIn('return value + 99;', body)
                self.assertIn('class="source-line current-line"', snippet)
                return result.stdout, frame, snippet, body

            positions_and_excerpts = []
            for web_rev in ('v6.18', 'v6.19'):
                stdout, frame, snippet, body = generate(recipe, 'pinned-source.html', KERNEL_WEB_REV=web_rev)
                self.assertRegex(stdout, r'\b2\s+return value \+ 17;')
                self.assertTrue(frame[3].endswith(f'/blob/{web_rev}/fs/read_write.c#L{frame[2]}'), frame[3])
                self.assertIn(f'href="{frame[3]}"', snippet)
                positions_and_excerpts.append((frame[:3], body))

            _, frame, snippet, body = generate(offline_recipe, 'offline-source.html')
            self.assertEqual(frame[3], '')
            self.assertNotIn('<a class="location-link"', snippet)
            for expected in positions_and_excerpts:
                self.assertEqual((frame[:3], body), expected)
            self.assertEqual(git('rev-parse', 'HEAD'), updated_rev)
            self.assertEqual(git('status', '--porcelain'), '')

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'gcc', 'objcopy', 'readelf')),
                         'needs Bash, GCC and GNU binutils')
    def test_documented_kernel_image_check_separates_build_identity_and_line_tables(self):
        blocks = [[block for block in shell_blocks(guide) if 'readelf --notes -- "$RECORDED_IMAGE"' in block]
                  for guide in USER_GUIDES]
        self.assertEqual(blocks[0], blocks[1])
        recipe, = blocks[1]
        with tempfile.TemporaryDirectory(prefix='fg-debug-image-') as directory:
            root = Path(directory)
            source = root / 'probe.c'
            original = root / 'recorded vmlinux'
            other = root / 'other vmlinux'
            stripped = root / 'stripped vmlinux'
            no_notes = root / 'vmlinux without build id'
            source.write_text('int main(void) { return RESULT; }\n', encoding='utf-8')
            for image, value in ((original, 0), (other, 1)):
                subprocess.run(['gcc', '-g', '-Wl,--build-id=sha1', f'-DRESULT={value}', source, '-o', image],
                               check=True, capture_output=True, timeout=10)
            subprocess.run(['objcopy', '--only-keep-debug', original, 'vmlinux.debug'], cwd=root,
                           check=True, capture_output=True, timeout=10)
            subprocess.run(['objcopy', '--strip-debug', '--add-gnu-debuglink=vmlinux.debug', original, stripped],
                           cwd=root, check=True, capture_output=True, timeout=10)
            subprocess.run(['objcopy', '--remove-section=.note.gnu.build-id', original, no_notes],
                           check=True, capture_output=True, timeout=10)

            for image, note_count, same_build, has_lines in (
                (original, 2, True, True), (other, 2, False, True),
                (stripped, 2, True, False), (no_notes, 1, None, True),
            ):
                with self.subTest(image=image.name):
                    env = dict(os.environ, RECORDED_IMAGE=str(original), VMLINUX=str(image))
                    result = subprocess.run(['bash', '-eu', '-c', recipe], env=env,
                                            capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    ids = re.findall(r'Build ID: ([0-9a-f]+)', result.stdout)
                    self.assertEqual(len(ids), note_count)
                    if same_build is not None:
                        self.assertEqual(ids[0] == ids[1], same_build)
                    self.assertEqual(bool(re.search(r'^probe\.c\s+1\s+0x', result.stdout, re.M)), has_lines)

    @unittest.skipUnless(find_spec('elftools') and all(shutil.which(tool) for tool in
                         ('gcc', 'objcopy', 'nm', 'addr2line', 'readelf')), 'needs GCC, binutils and pyelftools')
    def test_documented_module_source_recipe_checks_selected_artifact(self):
        blocks = [[block for block in shell_blocks(guide) if '--output module-source.html' in block]
                  for guide in USER_GUIDES]
        self.assertEqual(blocks[0], blocks[1])
        recipe, = blocks[1]
        with tempfile.TemporaryDirectory(prefix='fg-module-docs-') as directory:
            root = Path(directory)
            source = root / 'module source/demo_mod.c'
            debug = root / 'recorded modules/demo-mod.ko.debug'
            stripped = root / 'other modules/demo_mod.ko'
            for path in (source, debug, stripped):
                path.parent.mkdir()
            source.write_text('int demo_target(int value) {\n    return value * 7 + 11;\n}\n\n'
                              'int demo_caller(int value) {\n    return demo_target(value) + 1;\n}\n')
            old_path = f'/nonexistent/funcgraph/{root.name}'
            subprocess.run(['gcc', '-g', '-O0', f'-fdebug-prefix-map={root}={old_path}', '-c',
                            str(source), '-o', str(debug)], check=True)
            subprocess.run(['objcopy', '--strip-debug', str(debug), str(stripped)], check=True)
            vmlinux = root / 'vmlinux'
            subprocess.run(['gcc', '-g', '-x', 'c', '-', '-o', str(vmlinux)], check=True, text=True,
                           input='int main(void) { return 0; }\n')
            symbols = subprocess.check_output(['nm', '-S', '--defined-only', str(debug)], text=True)
            size = int(re.search(r'^\S+ (\S+) T demo_caller$', symbols, re.M)[1], 16)
            trace = root / 'trace with spaces.txt'
            trace.write_text('# tracer: function_graph\n'
                             ' 0)  1.000 us  |  demo_target [demo_mod](value=3); '
                             f'/* <-demo_caller+0x1/0x{size:x} [demo_mod] */\n')
            env = dict(os.environ, TRACE=str(trace), VMLINUX=str(vmlinux), MODULE_SRC=str(source.parent))
            for variable in ('CROSS_COMPILE', 'LLVM'):
                env.pop(variable, None)
            bash = f'funcgraph() {{ {shlex.quote(sys.executable)} {shlex.quote(str(ROOT / "funcgraph.py"))} "$@"; }}\n'
            for module in (stripped, debug):
                with self.subTest(module=module.name):
                    result = subprocess.run(['bash', '-eu', '-c', bash + recipe], cwd=root,
                                            env={**env, 'MODULES': str(module.parent)}, text=True,
                                            capture_output=True, timeout=30)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn(f"Module 'demo_mod': {module}", result.stderr)
                    page = (root / 'module-source.html').read_text(encoding='utf-8')
                    timeline = helpers.json_script(page, 'tlData')
                    self.assertEqual(timeline['n'], 1)
                    callers = timeline.get('sources', {}).get('callers', {})
                    excerpts = helpers.json_script(page, 'fgSrc')
                    lines = subprocess.check_output(['readelf', '--debug-dump=decodedline', str(module)],
                                                    text=True)
                    if module == debug:
                        frame, = next(iter(callers.values()))
                        self.assertEqual(frame[0], 'demo_caller')
                        self.assertTrue(frame[1].endswith('demo_mod.c'))
                        self.assertIn(frame[2], (5, 6))
                        self.assertIn('return demo_target(value) + 1;', ''.join(excerpts))
                        self.assertIn('demo_mod.c', lines)
                    else:
                        self.assertFalse(callers)
                        self.assertNotIn('source-line', ''.join(excerpts))
                        self.assertNotIn('demo_mod.c', lines)

    @unittest.skipUnless(find_spec('elftools') and all(shutil.which(tool) for tool in
                         ('bash', 'gcc', 'nm', 'addr2line')), 'needs Bash, GCC, binutils and pyelftools')
    def test_documented_kernel_source_prefix_recovers_an_excerpt_at_the_same_line(self):
        blocks = [[block for block in shell_blocks(guide) if 'relocated-kernel-source.html' in block]
                  for guide in USER_GUIDES]
        self.assertEqual(*blocks)
        recipe, = blocks[0]
        shim = 'funcgraph() { ' + shlex.join([sys.executable, str(ROOT / 'funcgraph.py')]) + ' "$@"; }\n'
        with tempfile.TemporaryDirectory(prefix='fg-kernel-prefix-docs-') as directory:
            root = Path(directory)
            tree = root / 'source tree'
            source = tree / 'fs/read_write.c'
            source.parent.mkdir(parents=True)
            source.write_text('int fixture_target(int value) { return value + 17; }\n'
                              'int fixture_caller(void) {\n    return fixture_target(5);\n}\n'
                              'int main(void) { return fixture_caller(); }\n', encoding='utf-8')
            old_path = '/build/recorded/linux'
            image = root / 'debug image'
            subprocess.run(['gcc', '-g', '-O0', '-fno-pie', '-no-pie', f'-fdebug-prefix-map={tree}={old_path}',
                            '-o', image, source], check=True, capture_output=True, timeout=20)
            symbols = subprocess.check_output(['nm', '-S', image], text=True, timeout=10)
            size = int(re.search(r'^\w+ ([0-9a-f]+) T fixture_caller$', symbols, re.M)[1], 16)
            trace = root / 'recorded trace.txt'
            trace.write_text('# tracer: function_graph\n'
                             ' 0)   1.000 us    |  fixture_target(value=5); '
                             f'/* <-fixture_caller+0x1/0x{size:x} */\n', encoding='utf-8')
            env = dict(os.environ, KERNEL_SRC=str(tree), VMLINUX=str(image), TRACE=str(trace),
                       CROSS_COMPILE='', LLVM='', DEBUGINFOD_URLS='')
            positions = []
            for prefix in (old_path + '/wrong', old_path):
                result = subprocess.run(['bash', '-eu', '-c', shim + recipe], cwd=root,
                                        env=dict(env, OLD_SRC=prefix), capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                page = (root / 'relocated-kernel-source.html').read_text(encoding='utf-8')
                data = helpers.json_script(page, 'tlData')
                chain, = data['sources']['callers'].values()
                frame, = chain
                positions.append(frame[2])
                excerpts = ''.join(helpers.json_script(page, 'fgSrc'))
                code = unescape(re.sub(r'<[^>]+>', '', excerpts))
                if prefix == old_path:
                    self.assertEqual(frame[1], 'fs/read_write.c')
                    self.assertIn(f'class="source-line current-line">&gt;{frame[2]}&lt;', excerpts)
                    self.assertIn('return fixture_target(5);', code)
                else:
                    self.assertTrue(frame[1].endswith('/fs/read_write.c'), frame)
                    self.assertNotIn('source-line current-line', excerpts)
                    self.assertNotIn('return fixture_target(5);', code)
            self.assertEqual(positions[0], positions[1])

    def test_documented_kernel_caller_offset_survives_without_source(self):
        recipes = [[block for block in shell_blocks(guide) if 'kernel-address-only.html' in block]
                   for guide in GUIDES]
        self.assertEqual(recipes[0], recipes[1])
        recipe, = recipes[0]
        command, *args = shlex.split(recipe)
        self.assertEqual(command, 'fgreport')
        with tempfile.TemporaryDirectory(prefix='fg-kernel-caller-docs-') as directory:
            work = Path(directory)
            recording = work / 'samples/sample_io.txt'
            recording.parent.mkdir()
            shutil.copyfile(ROOT / 'samples/sample_io.txt', recording)
            self.assertTrue(recording.read_text().splitlines()[39].endswith('/* <-filemap_read+0xd9/0x370 */'))
            result = subprocess.run([sys.executable, str(ROOT / command), *args], cwd=work,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('no --vmlinux given', result.stdout)

            for path, has_source in ((work / 'kernel-address-only.html', False), (ROOT / 'sample.html', True)):
                with self.subTest(report=path.name):
                    html = path.read_text(encoding='utf-8')
                    model = helpers.json_script(html, 'tlData')
                    columns, strings = model['cols'], model['strings']
                    call, = (index for index, name in enumerate(columns['name'])
                             if strings[name] == 'filemap_get_pages')
                    self.assertEqual(columns['line'][call], 40)
                    caller = columns['caller'][call]
                    self.assertEqual(strings[caller], 'filemap_read+0xd9/0x370')
                    positions = model['sources']['callers'][str(caller)]
                    excerpts = helpers.json_script(html, 'fgSrcLines')
                    if has_source:
                        position, = positions
                        self.assertEqual(position[:3], ['filemap_read', 'mm/filemap.c', 2853])
                        excerpt = helpers.json_script(html, 'fgSrc')[excerpts['40']]
                        self.assertIn('filemap_read+0xd8/0x370', excerpt)
                        self.assertIn('source-line current-line', excerpt)
                    else:
                        self.assertFalse(positions)
                        self.assertNotIn('40', excerpts)

    def test_source_troubleshooting_separates_positions_from_excerpts(self):
        blocks = [[block for block in shell_blocks(guide) if 'positions-only.html' in block]
                  for guide in USER_GUIDES]
        self.assertEqual(blocks[0], blocks[1])
        recipe, = blocks[1]
        baseline_args, source_args = [shlex.split(line) for line in recipe.splitlines() if line.strip()]
        with tempfile.TemporaryDirectory(prefix='fg-source-docs-') as directory:
            root = Path(directory) / 'checkout with spaces'
            samples = root / 'samples'
            samples.mkdir(parents=True)
            for name in ('sample_mixed.jsonl', 'demo_mixed.c'):
                shutil.copyfile(ROOT / 'samples' / name, samples / name)

            def generate(arguments):
                command, *args = arguments
                self.assertEqual(command, 'fgreport')
                result = subprocess.run([sys.executable, str(ROOT / command), *args], cwd=root,
                                        text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                document = (root / args[args.index('-o') + 1]).read_text(encoding='utf-8')
                return (helpers.json_script(document, 'tlData'), helpers.json_script(document, 'fgSrc'),
                        helpers.json_script(document, 'fgSrcLines'))

            baseline, pool, _ = generate(baseline_args)
            self.assertEqual(pool, [])
            sources = baseline['sources']
            calls = [str(line) for symbol, line in zip(baseline['cols']['name'], baseline['cols']['line'])
                     if baseline['strings'][symbol] == 'receive_frame']
            self.assertEqual([sources['user_positions'][sources['user_callsites'][line]] for line in calls],
                             [['demo_mixed.c', 47, ''], ['demo_mixed.c', 49, '']])
            self.assertEqual([sources['user_positions'][sources['user_lines'][line]] for line in calls],
                             [['demo_mixed.c', 36, ''], ['demo_mixed.c', 36, '']])

            for name, options, has_code in (
                ('with-source', [], True),
                ('wrong-root', [], False),
                ('timeline-only', ['--no-text-view'], False),
                ('timeline-source', ['--no-text-view', '--keep-source'], True),
            ):
                with self.subTest(report=name):
                    args = list(source_args)
                    args[args.index('-o') + 1] = f'{name}.html'
                    if name == 'wrong-root':
                        args[args.index('--user-src') + 1] = '.'
                    model, pool, source_lines = generate(args + options)
                    self.assertEqual(model.pop('no_text', False), '--no-text-view' in options)
                    self.assert_models_equal(baseline, model)
                    if not has_code:
                        self.assertEqual(pool, [])
                        continue
                    for line, number in zip(calls, (47, 49)):
                        excerpt = pool[source_lines[line]]
                        self.assertIn(f'demo_mixed.c:{number} · user call site', excerpt)
                        self.assertIn('source-line current-line', excerpt)

            original_jsonl = (samples / 'sample_mixed.jsonl').read_text(encoding='utf-8')
            recorded_absolute = str(samples / 'demo_mixed.c')
            for name, recorded_path in (('prefixed', 'samples/demo_mixed.c'), ('absolute', recorded_absolute)):
                (root / f'{name}.jsonl').write_text(
                    original_jsonl.replace('"file":"demo_mixed.c"', '"file":' + json.dumps(recorded_path)),
                    encoding='utf-8')
            relocated = root / 'relocated'
            (relocated / 'samples').mkdir(parents=True)
            shutil.copyfile(samples / 'demo_mixed.c', relocated / 'samples/demo_mixed.c')

            escaped = root / 'escaped'
            escaped.mkdir()
            (escaped / 'demo_mixed.c').symlink_to(samples / 'demo_mixed.c')
            for name, trace, source_root, recorded_path, has_code in (
                ('prefixed-correct', 'prefixed.jsonl', '.', 'samples/demo_mixed.c', True),
                ('prefixed-too-deep', 'prefixed.jsonl', 'samples', 'samples/demo_mixed.c', False),
                ('absolute-correct', 'absolute.jsonl', '.', recorded_absolute, True),
                ('absolute-relocated', 'absolute.jsonl', 'relocated', recorded_absolute, False),
                ('symlink-outside', 'samples/sample_mixed.jsonl', 'escaped', 'demo_mixed.c', False),
            ):
                with self.subTest(report=name):
                    args = list(source_args)
                    args[args.index('-o') + 1] = f'{name}.html'
                    args[args.index('--user-src') + 1] = source_root
                    args[args.index('samples/sample_mixed.jsonl')] = trace
                    model, pool, source_lines = generate(args + [f'--path-prefix={root}'])
                    sources = model['sources']
                    for line, number in zip(calls, (47, 49)):
                        self.assertEqual(sources['user_positions'][sources['user_callsites'][line]],
                                         [recorded_path, number, ''])
                        if has_code:
                            self.assertIn(f'{recorded_path}:{number} · user call site', pool[source_lines[line]])
                        else:
                            self.assertNotIn(line, source_lines)

    def test_documented_uftrace_jsonl_import_without_an_exporter(self):
        _, recipe = quick_start_blocks('uftrace.md', 'Open a recording you already have')
        command, *arguments = shlex.split(recipe)
        self.assertEqual(command, 'funcgraph')
        with tempfile.TemporaryDirectory(prefix='fg-uftrace-docs-') as directory:
            root = Path(directory)
            trace = root / 'capture.jsonl'
            shutil.copyfile(ROOT / 'samples/sample_mixed.jsonl', trace)
            config = root / 'broken.ini'
            config.write_text('invalid INI\n', encoding='utf-8')
            environment = dict(os.environ, PATH=str(root), FG_CONFIG=str(config),
                               FG_PRESET='missing-target')

            def run():
                return subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *arguments], cwd=root,
                                      env=environment, capture_output=True, text=True, timeout=20)

            result = run()
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            report = root / 'capture.html'
            content = report.read_text(encoding='utf-8')
            model = helpers.json_script(content, 'tlData')
            self.assertEqual(set(model['uftrace']['spaces']), {'user', 'kernel'})
            self.assertGreater(model['n'], 0)
            self.assertEqual(invariant_errors(model), [])

            records = trace.read_text(encoding='utf-8').splitlines(keepends=True)
            for invalid, message in ((['{}\n'], 'expected a funcgraph.uftrace.v1 stream header'),
                                      (records[:-1], 'missing complete uftrace export footer')):
                with self.subTest(message=message):
                    trace.write_text(''.join(invalid), encoding='utf-8')
                    result = run()
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(message, result.stderr)
                    self.assertEqual(report.read_text(encoding='utf-8'), content)

    def test_documented_missing_tab_recipe_restores_text_and_timeline(self):
        arguments = self.diagnostic_recipe_arguments()
        with tempfile.TemporaryDirectory(prefix='fg-missing-view-docs-') as directory:
            root = Path(directory)
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'trace.txt')
            config = root / 'funcgraph.ini'
            config.write_text('[default]\nno-text-view = true\n', encoding='utf-8')
            environment = dict(os.environ, FG_CONFIG=str(config), FG_PRESET='')

            def generate(launcher, options, output):
                result = subprocess.run([sys.executable, str(ROOT / launcher), *options], cwd=root,
                                        env=environment, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return (root / output).read_text(encoding='utf-8')

            timeline_only = generate('fgreport', ['-P', '-o', 'trace-old.html', 'trace.txt'], 'trace-old.html')
            self.assertTrue(helpers.json_script(timeline_only, 'tlData')['no_text'])
            self.assertIn('<span>Text omitted</span>', timeline_only)
            with_views = generate('funcgraph.py', arguments, 'diagnostic.html')
            timeline = helpers.json_script(with_views, 'tlData')
            self.assertGreater(timeline['n'], 0)
            self.assertFalse(timeline.get('no_text'))
            self.assertIn('data-view="text"', with_views)
            self.assertIn('data-view="timeline"', with_views)
            self.assertIsNone(helpers.json_script(with_views, 'cmpData'))

    def test_project_ini_recipe_uses_the_same_preset_for_both_commands(self):
        recipes = []
        for guide in USER_GUIDES:
            section = guide.read_text(encoding='utf-8').split('\n### 4.4 ', 1)[1].split('\n## 5. ', 1)[0]
            ini, = re.findall(r'```ini\n(.*?)\n```', section, re.S)
            commands, = [block for block in shell_blocks(guide) if 'wrapped.html' in block]
            recipes.append((ini, commands))
        self.assertEqual(*recipes)
        ini, commands = recipes[0]
        direct, preview, wrapped = commands.splitlines()
        preset_checks = [[block for block in shell_blocks(guide) if 'preset-check.html' in block]
                         for guide in USER_GUIDES]
        self.assertEqual(*preset_checks)
        preset_check, = preset_checks[0]
        list_presets, preview_preset = preset_check.splitlines()
        with tempfile.TemporaryDirectory(prefix='fg-project-ini-') as directory:
            root = Path(directory)
            home = root / 'user home'
            project = root / 'project with spaces'
            project.mkdir()
            shutil.copyfile(ROOT / 'samples/sample_io.txt', project / 'trace.txt')
            project_ini = project / 'funcgraph.ini'
            project_ini.write_text(ini + '\n', encoding='utf-8')
            user_ini = home / '.config/funcgraph/config.ini'
            user_ini.parent.mkdir(parents=True)
            user_defaults = ('[fgreport]\npreset = receive\n[default]\nno-text-view = true\n'
                             '[preset receive]\ngraph = ^__x64_sys_recvfrom$\n')
            user_ini.write_text(user_defaults, encoding='utf-8')
            environment = dict(os.environ, HOME=str(home))
            for variable in ('FG_CONFIG', 'FG_PRESET'):
                environment.pop(variable, None)

            def invoke(command, expected_status=0, output='stderr'):
                launch = ('funcgraph() { "$python" "$converter" "$@"; }\n'
                          'fgreport() { "$python" "$wrapper" "$@"; }\n')
                result = subprocess.run(['bash', '-c', 'python=$1; converter=$2; wrapper=$3\n' + launch + command,
                                         'project-ini-test', sys.executable, str(ROOT / 'funcgraph.py'),
                                         str(ROOT / 'fgreport')], cwd=project, env=environment,
                                        capture_output=True, text=True, timeout=20)
                self.assertEqual(result.returncode, expected_status, result.stderr + result.stdout)
                return getattr(result, output)

            def read_report(name):
                report = (project / name).read_text(encoding='utf-8')
                model = helpers.json_script(report, 'tlData')
                self.assertEqual(invariant_errors(model), [])
                calls = [model['strings'][index] for index in model['cols']['name']]
                return calls, model

            self.assertIn('[INFO] config funcgraph.ini: default, preset send', invoke(direct))
            self.assertIn(f'[INFO] config {project_ini}: default, preset send', invoke(preview))
            self.assertFalse((project / 'wrapped.html').exists())
            self.assertIn(f'[INFO] config {project_ini}: default, preset send', invoke(wrapped))
            self.assertIn('  send\n', invoke(list_presets, output='stdout'))
            missing_preset = invoke(preview_preset.replace('-p send', '-p receive'), expected_status=2)
            self.assertIn(f"fgreport: no preset 'receive' in {project_ini} (have: send)", missing_preset)
            wrong_converter_ini = invoke(preview_preset + ' --config ' + shlex.quote(str(user_ini)), expected_status=1)
            self.assertIn(f"Error: preset 'send' not in {user_ini} (available: receive)", wrong_converter_ini)
            self.assertIn(f'[INFO] config {project_ini}: default, preset send', invoke(preview_preset))
            self.assertFalse((project / 'preset-check.html').exists())
            self.assertEqual(project_ini.read_text(encoding='utf-8'), ini + '\n')
            for name in ('direct.html', 'wrapped.html'):
                calls, model = read_report(name)
                self.assertEqual(calls.count('__x64_sys_sendto'), 1)
                self.assertNotIn('__x64_sys_recvfrom', calls)
                self.assertFalse(model.get('no_text'))

            self.assertIn(f'[INFO] config {user_ini}: default, preset receive',
                          invoke('fgreport -o user.html trace.txt -- --verbose'))
            calls, model = read_report('user.html')
            self.assertIn('__x64_sys_recvfrom', calls)
            self.assertNotIn('__x64_sys_sendto', calls)
            self.assertTrue(model.get('no_text'))
            self.assertEqual(user_ini.read_text(encoding='utf-8'), user_defaults)

    def test_preset_source_path_override_recovers_source_from_another_directory(self):
        recipes = [[block for block in shell_blocks(guide) if 'fgreport -p user-code' in block]
                   for guide in USER_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-preset-paths-') as directory:
            root = Path(directory)
            project = root / 'project with spaces'
            sources = project / 'sources'
            sources.mkdir(parents=True)
            shutil.copyfile(ROOT / 'samples/demo_mixed.c', sources / 'demo_mixed.c')
            trace = project / 'trace.jsonl'
            shutil.copyfile(ROOT / 'samples/sample_mixed.jsonl', trace)
            configuration = project / 'funcgraph.ini'
            environment = dict(os.environ, HOME=str(project), FG_CONFIG=str(configuration))
            command = [sys.executable, str(ROOT / 'fgreport'), '-p', 'user-code', '-o', 'report.html', str(trace)]

            def invoke(cwd):
                return subprocess.run(command, cwd=cwd, env=environment,
                                      capture_output=True, text=True, timeout=20)

            def excerpts(cwd):
                html = (cwd / 'report.html').read_text(encoding='utf-8')
                source_html = helpers.json_script(html, 'fgSrc')
                self.assertIn('demo_mixed.c:47 · user call site', ''.join(source_html))
                return source_html

            original = b'[preset user-code]\nuser-src = sources\n'
            configuration.write_bytes(original)
            local = invoke(project)
            self.assertEqual(local.returncode, 0, local.stderr)
            expected = excerpts(project)

            for value in ('sources', '~/sources', '$HOME/sources'):
                with self.subTest(value=value):
                    configuration.write_text(f'[preset user-code]\nuser-src = {value}\n', encoding='utf-8')
                    missing = invoke(root)
                    self.assertNotEqual(missing.returncode, 0)
                    self.assertIn('--user-src needs an existing source directory', missing.stderr)
                    self.assertFalse((root / 'report.html').exists())

            configuration.write_bytes(original)
            override = recipe.replace('/absolute/path/to/analysis-project', shlex.quote(str(project)))
            launcher = 'python=$1; wrapper=$2\nfgreport() { "$python" "$wrapper" "$@"; }\n'
            fixed = subprocess.run(['bash', '-c', launcher + override,
                                    'preset-path-test', *command[:2]], cwd=root, env=environment,
                                   capture_output=True, text=True, timeout=20)
            self.assertEqual(fixed.returncode, 0, fixed.stderr)
            self.assertEqual(excerpts(root), expected)
            self.assertEqual(configuration.read_bytes(), original)

            configuration.write_text(f'[preset user-code]\nuser-src = {sources}\n', encoding='utf-8')
            fixed = invoke(root)
            self.assertEqual(fixed.returncode, 0, fixed.stderr)
            self.assertEqual(excerpts(root), expected)

    def test_troubleshooting_recipe_ignores_preset_and_restores_report_scope(self):
        arguments = self.diagnostic_recipe_arguments()
        with tempfile.TemporaryDirectory(prefix='fg-docs-diagnostic-') as directory:
            root = Path(directory)
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'trace.txt')
            config = root / 'funcgraph.ini'
            config.write_text('[default]\ngraph = ^__x64_sys_read$\n', encoding='utf-8')
            environment = dict(os.environ, FG_CONFIG=str(config), FG_PRESET='missing-target')

            def run(launcher, options):
                result = subprocess.run([sys.executable, str(ROOT / launcher), *options], cwd=root,
                                        env=environment, text=True, capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            run('fgreport', ['-P', '-o', 'filtered.html', 'trace.txt'])
            filtered = helpers.json_script((root / 'filtered.html').read_text(encoding='utf-8'), 'tlData')
            report = root / 'diagnostic.html'
            run('funcgraph.py', arguments)
            diagnostic = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
            filtered_names = {filtered['strings'][name] for name in filtered['cols']['name']}
            diagnostic_names = {diagnostic['strings'][name] for name in diagnostic['cols']['name']}
            self.assertIn('__x64_sys_read', filtered_names)
            self.assertNotIn('__x64_sys_sendto', filtered_names)
            self.assertIn('__x64_sys_sendto', diagnostic_names)
            self.assertGreater(diagnostic['n'], filtered['n'])
            self.assertEqual(invariant_errors(diagnostic), [])

    def test_diagnostic_recipe_bypasses_a_config_the_wrapper_cannot_parse(self):
        arguments = self.diagnostic_recipe_arguments()
        with tempfile.TemporaryDirectory(prefix='fg-broken-ini-docs-') as directory:
            root = Path(directory)
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'trace.txt')
            config = root / 'funcgraph.ini'
            config.write_text('vmlinux = /not-a-config-section\n', encoding='utf-8')
            environment = dict(os.environ, FG_CONFIG=str(config), FG_PRESET='missing-target')
            wrapper = subprocess.run([sys.executable, str(ROOT / 'fgreport'), '-P', '-o', 'wrapper.html',
                                      'trace.txt', '--', '--no-config'], cwd=root, env=environment,
                                     text=True, capture_output=True, timeout=20)
            self.assertNotEqual(wrapper.returncode, 0)
            self.assertIn('configparser.MissingSectionHeaderError', wrapper.stderr)
            self.assertFalse((root / 'wrapper.html').exists())
            result = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *arguments], cwd=root,
                                    env=environment, text=True, capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            report = (root / 'diagnostic.html').read_text(encoding='utf-8')
            model = helpers.json_script(report, 'tlData')
            self.assertEqual(model['n'], 485)
            self.assertEqual(invariant_errors(model), [])
            self.assertEqual(config.read_text(encoding='utf-8'), 'vmlinux = /not-a-config-section\n')

    def test_documented_time_trim_keeps_a_tree_only_if_its_entry_is_in_range(self):
        recipes = [[block for block in shell_blocks(guide) if 'sendto-with-entry.html' in block]
                   for guide in GUIDES]
        self.assertEqual(recipes[0], recipes[1])
        recipe, = recipes[1]
        with tempfile.TemporaryDirectory(prefix='fg-time-trim-docs-') as directory:
            root = Path(directory)
            (root / 'samples').mkdir()
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'samples/sample_io.txt')
            reports = {}
            for line in recipe.splitlines():
                launcher, *arguments = shlex.split(line)
                self.assertEqual(launcher, 'fgreport')
                result = subprocess.run([sys.executable, str(ROOT / launcher), *arguments], cwd=root,
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                output = arguments[arguments.index('-o') + 1]
                reports[output] = ((root / output).read_text(encoding='utf-8'), result.stderr)

            middle, diagnostic = reports['sendto-middle.html']
            self.assertIsNone(helpers.json_script(middle, 'tlData'))
            self.assertIn('timeline tab omitted', diagnostic)
            with_entry, _ = reports['sendto-with-entry.html']
            model = helpers.json_script(with_entry, 'tlData')
            self.assertEqual(invariant_errors(model), [])
            columns = model['cols']
            entry, = [index for index, parent in enumerate(columns['parent']) if parent == -1]
            self.assertEqual(model['strings'][columns['name'][entry]], '__x64_sys_sendto')
            self.assertEqual(columns['dur'][entry], 73434)
            self.assertIn('218.283057', with_entry)

    @unittest.skipUnless(shutil.which('bash'), 'needs Bash')
    def test_untimed_recipe_distinguishes_time_trimming_from_initial_view(self):
        recipes = [[block for block in shell_blocks(guide) if 'untimed-trim.html' in block]
                   for guide in GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-untimed-docs-') as directory:
            work = Path(directory)
            env = dict(os.environ, PATH=str(ROOT) + os.pathsep + os.environ.get('PATH', ''),
                       FG_CONFIG=str(work / 'unused.ini'))
            result = subprocess.run(['bash', '-eu', '-c', recipe], cwd=work, env=env,
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('Pre-filter (time-range): kept 3 of 3 lines', result.stderr + result.stdout)
            warning = 'initial Timeline range requires a shared absolute trace clock'
            self.assertEqual(result.stderr.count(warning), 1)

            def read_report(suffix):
                report = (work / f'untimed-{suffix}.html').read_text(encoding='utf-8')
                return helpers.json_script(report, 'tlData'), report

            trimmed, text = read_report('trim')
            self.assertEqual(trimmed['mode'], 'compressed')
            self.assertEqual(trimmed['strings'], ['first_job', 'second_job'])
            self.assertEqual(trimmed['cols']['dur'], [5000, 3000])
            self.assertIn('data-func="first_job"', text)
            self.assertIn('data-func="second_job"', text)
            for suffix in ('absolute', 'fit'):
                with self.subTest(report=suffix):
                    overview, _ = read_report(suffix)
                    self.assertEqual(overview.pop('initial_range'), [])
                    self.assert_models_equal(trimmed, overview)
            tree, text = read_report('tree')
            self.assertEqual(tree['strings'], ['second_job'])
            self.assertIn('data-func="second_job"', text)
            self.assertNotIn('data-func="first_job"', text)

    def test_documented_pre_filter_distinguishes_kept_lines_from_kept_calls(self):
        recipes = [[block for block in shell_blocks(guide) if 'trim-absolute.html' in block]
                   for guide in USER_GUIDES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        with tempfile.TemporaryDirectory(prefix='fg-prefilter-diagnostic-') as directory:
            root = Path(directory)
            trace = root / 'samples/sample_io.txt'
            trace.parent.mkdir()
            shutil.copyfile(ROOT / trace.relative_to(root), trace)

            def generate(arguments):
                result = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *arguments], cwd=root,
                                        text=True, capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                output = arguments[arguments.index('--output') + 1]
                model = helpers.json_script((root / output).read_text(encoding='utf-8'), 'tlData')
                return result, model

            commands = [shlex.split(line) for line in recipe.splitlines()]
            self.assertEqual([command[0] for command in commands], ['funcgraph', 'funcgraph'])
            (absolute, absolute_model), (relative, relative_model) = [generate(command[1:]) for command in commands]
            self.assertRegex(absolute.stdout, r'Pre-filter \(time-range\): kept [1-9]\d* of \d+ lines')
            self.assertIn('Timeline: 0 slices', absolute.stdout)
            self.assertNotIn('the pre-filter kept no trace lines', absolute.stderr)
            self.assertIsNone(absolute_model)

            self.assertIn('Pre-filter (time-range): kept', relative.stdout)
            self.assertEqual(invariant_errors(relative_model), [])
            columns = relative_model['cols']
            names = [relative_model['strings'][index] for index in columns['name']]
            sendto, = [index for index, name in enumerate(names) if name == '__x64_sys_sendto']
            self.assertEqual(relative_model['t0'] + columns['start'][sendto], 218_282_983_000)
            self.assertEqual(columns['dur'][sendto], 73_434)

            no_match, no_match_model = generate(['--no-config', '--timeline', '--pid', '999999',
                                                 '--output', 'trim-no-pid.html', str(trace)])
            self.assertRegex(no_match.stdout, r'Pre-filter \(pid 999999\): kept [1-9]\d* of \d+ lines')
            self.assertIn('the pre-filter kept no trace lines', no_match.stderr)
            self.assertIsNone(no_match_model)

    def test_slow_report_recipes_separate_omitting_text_from_trimming_calls(self):
        recipes = [[block for block in shell_blocks(guide) if 'trace-interval.html' in block]
                   for guide in VIEWER_GUIDES]
        self.assertEqual(recipes[0], recipes[1])
        recipe, = recipes[1]
        with tempfile.TemporaryDirectory(prefix='fg-slow-report-docs-') as directory:
            root = Path(directory)
            shutil.copyfile(ROOT / 'samples/sample_io.txt', root / 'trace.txt')

            def generate(arguments, output):
                result = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), *arguments], cwd=root,
                                        text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                model = helpers.json_script((root / output).read_text(encoding='utf-8'), 'tlData')
                self.assertIsNotNone(model)
                self.assertEqual(invariant_errors(model), [])
                return model

            original = generate(['--no-config', '--timeline', '--output', 'full.html', 'trace.txt'], 'full.html')
            results = {}
            for line in recipe.splitlines():
                command, *args = shlex.split(line)
                self.assertEqual(command, 'funcgraph')
                output = args[args.index('--output') + 1]
                results[output] = generate(args, output)

            timeline_only = results['trace-timeline.html']
            self.assertTrue(timeline_only.get('no_text'))
            self.assertEqual(timeline_only['n'], original['n'])
            self.assertEqual(timeline_only['cols'], original['cols'])

            interval = results['trace-interval.html']
            self.assertFalse(interval.get('no_text'))
            self.assertLess(interval['n'], original['n'])
            columns = interval['cols']
            names = [interval['strings'][index] for index in columns['name']]
            self.assertEqual([name for name, parent in zip(names, columns['parent']) if parent == -1],
                             ['__x64_sys_sendto'])
            self.assertIn('udp_sendmsg', names)
            original_sendto, = [index for index, name in enumerate(original['cols']['name'])
                                if original['strings'][name] == '__x64_sys_sendto']
            self.assertEqual(columns['dur'][names.index('__x64_sys_sendto')], original['cols']['dur'][original_sendto])

    def test_shell_blocks_have_valid_syntax(self):
        documents = (GUIDES + READMES + USER_GUIDES + DESKTOP_GUIDES + VIEWER_GUIDES
                     + RAW_GUIDES + UFTRACE_GUIDES + KVM_GUIDES + RELEASE_GUIDES)
        for document in documents + (DESKTOP_REFERENCE,):
            for index, block in enumerate(shell_blocks(document)):
                with self.subTest(document=document.name, block=index):
                    result = subprocess.run(['bash', '-n'], input=block, text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_local_links_and_section_anchors_resolve(self):
        documents = (GUIDES + CAPTURE_GUIDES + READMES + CLI_DOCS + USER_GUIDES + DESKTOP_GUIDES
                     + VIEWER_GUIDES + REPORT_INTERNALS + RAW_GUIDES + UFTRACE_GUIDES + KVM_GUIDES + PIGZ_GUIDES
                     + RELEASE_GUIDES)
        repository_blob = '/pengdonglin137/FuncGraph/blob/master/'
        for document in documents + (DESKTOP_REFERENCE,):
            targets = re.findall(r'\[[^\]\n]+\]\(([^)\s]+)\)', document.read_text(encoding='utf-8'))
            for target in targets:
                parsed = urlsplit(target)
                if (document in DESKTOP_GUIDES and parsed.netloc == 'github.com'
                        and parsed.path.startswith(repository_blob)):
                    destination = ROOT / unquote(parsed.path[len(repository_blob):])
                elif not parsed.scheme:
                    destination = document.parent / unquote(parsed.path) if parsed.path else document
                else:
                    continue
                with self.subTest(document=document.name, target=target):
                    self.assertTrue(destination.is_file())
                    if parsed.fragment:
                        headings = re.findall(r'^#{1,6} (.+)$', destination.read_text(encoding='utf-8'), re.M)
                        self.assertIn(unquote(parsed.fragment), [heading_anchor(heading) for heading in headings])

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'grep')), 'needs Bash and grep')
    def test_documented_report_format_check_uses_entry_not_leftover_resources(self):
        commands = [[block for block in shell_blocks(guide) if 'fgDataManifest|tlData|cmpData' in block]
                    for guide in VIEWER_GUIDES]
        self.assertEqual(*commands)
        probe, = commands[0]
        with tempfile.TemporaryDirectory(prefix='fg-auto-format-') as directory:
            output = Path(directory) / 'trace-report'
            forwarded = Path(directory) / 'received.html'
            directory_probe = probe.replace('"received.html"', '"trace-report/index.html"')
            for threshold, mode, marker in ((0, 'sidecar', 'fgDataManifest'), (10**9, 'single', 'tlData')):
                result = subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), '--no-config',
                                         '--timeline', '--report-mode', 'auto', '--sidecar-threshold', str(threshold),
                                         '--output', str(output), str(ROOT / 'samples/sample_io.txt')],
                                        cwd=directory, text=True, capture_output=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn(f'Automatic report mode: {mode}', result.stdout)
                self.assertTrue(list(output.glob('data-*/manifest.json')))
                shutil.copyfile(output / 'index.html', forwarded)
                for command in (probe, directory_probe):
                    with self.subTest(mode=mode, command=command):
                        detected = subprocess.run(['bash', '-c', command], cwd=directory,
                                                  text=True, capture_output=True, timeout=5)
                        self.assertEqual(detected.returncode, 0, detected.stderr)
                        self.assertEqual(re.findall(r'id="([^"]+)"', detected.stdout), ['textViewport', marker])

            sample = str(ROOT / 'samples/sample_io.txt')
            for options, markers in (([], ['textViewport']),
                                     (['--compare', sample], ['textViewport', 'cmpData'])):
                with self.subTest(markers=markers):
                    subprocess.run([sys.executable, str(ROOT / 'funcgraph.py'), '--no-config',
                                    '--output', str(forwarded), sample, *options],
                                   cwd=directory, text=True, capture_output=True, check=True, timeout=30)
                    detected = subprocess.run(['bash', '-c', probe], cwd=directory,
                                              text=True, capture_output=True, timeout=5)
                    self.assertEqual(detected.returncode, 0, detected.stderr)
                    self.assertEqual(re.findall(r'id="([^"]+)"', detected.stdout), markers)

            forwarded.write_text('<pre>id="fgDataManifest"</pre>\n', encoding='utf-8')
            detected = subprocess.run(['bash', '-c', probe], cwd=directory,
                                      text=True, capture_output=True, timeout=5)
            self.assertEqual((detected.returncode, detected.stdout, detected.stderr), (1, '', ''))

    def test_pages_documentation_links_resolve_in_the_checkout(self):
        page = (ROOT / 'site/index.html').read_text(encoding='utf-8')
        links = re.findall(r'href="https://github\.com/pengdonglin137/FuncGraph/blob/master/([^"?]+)"', page)
        self.assertTrue(links)
        for link in links:
            parsed = urlsplit(link)
            destination = ROOT / unquote(parsed.path)
            with self.subTest(link=link):
                self.assertTrue(destination.is_file())
                if parsed.fragment:
                    headings = re.findall(r'^#{1,6} (.+)$', destination.read_text(encoding='utf-8'), re.M)
                    self.assertIn(unquote(parsed.fragment), [heading_anchor(heading) for heading in headings])

    def test_pages_section_links_have_unique_targets(self):
        page = (ROOT / 'site/index.html').read_text(encoding='utf-8')
        anchors = re.findall(r'\s+id="([^"]+)"', page)
        links = re.findall(r'\s+href="#([^"]+)"', page)
        self.assertTrue(links)
        for target in sorted(set(links)):
            with self.subTest(target=target):
                self.assertEqual(anchors.count(unquote(target)), 1)

    def test_cli_reference_dry_run_keeps_module_roots_separate_from_trace(self):
        blocks = [[block for block in shell_blocks(document) if 'fgreport -n -P -o module-source.html' in block]
                  for document in CLI_DOCS]
        self.assertEqual(blocks[0], blocks[1])
        recipe, = blocks[1]
        launcher = shlex.join([sys.executable, str(ROOT / 'fgreport')])
        with tempfile.TemporaryDirectory(prefix='fg-module-cli-docs-') as directory:
            inputs = dict(TRACE='capture with spaces.txt', VMLINUX='capture vmlinux',
                          MODULES='capture build modules', EXTRA_MODULES='fallback modules')
            environment = dict(os.environ, **inputs, FG_CONFIG=str(Path(directory) / 'config.ini'))
            result = subprocess.run(['bash', '-eu', '-c', recipe.replace('fgreport ', launcher + ' ', 1)],
                                    cwd=directory, env=environment, text=True, capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            invocation, = [line.partition(': ')[2] for line in result.stderr.splitlines()
                            if line.startswith('fgreport: ')]
            parsed = cli.build_parser().parse_args(shlex.split(invocation)[1:])
            self.assertEqual(parsed.ftrace_file, [inputs['TRACE']])
            self.assertEqual(parsed.vmlinux, inputs['VMLINUX'])
            self.assertEqual(parsed.module_dirs, [inputs['MODULES'], inputs['EXTRA_MODULES']])
            self.assertFalse((Path(directory) / 'module-source.html').exists())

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

    @unittest.skipUnless(all(shutil.which(tool) for tool in ('bash', 'cp', 'mktemp')),
                         'needs Bash, cp and mktemp')
    def test_readme_standalone_capture_needs_no_installed_funcgraph(self):
        recipes = [[block for block in shell_blocks(readme) if './fgcapture.sh' in block]
                   for readme in READMES]
        self.assertEqual(*recipes)
        recipe, = recipes[0]
        sudo_shim = '''\
sudo() {
    [ "$#" = 7 ] && [ "$1" = bash ] && [ "$2" = ./fgcapture.sh ] && [ "$3" = -o ] &&
        [ "$5" = -- ] && [ "$6" = cat ] && [ "$7" = /etc/hostname ] || return 99
    [ "$CAPTURE_STATUS" = 0 ] || return "$CAPTURE_STATUS"
    bash ./fgcapture.sh --help > /dev/null && cp -- "$TRACE_FIXTURE" "$4"
}
'''
        with tempfile.TemporaryDirectory(prefix='fg standalone capture ') as directory:
            root = Path(directory)
            (root / 'fgcapture.sh').symlink_to(ROOT / 'fgcapture.sh')
            sample = ROOT / 'samples/sample_io.txt'
            for status in (0, 12):
                with self.subTest(status=status):
                    result = subprocess.run(
                        ['bash', '-c', sudo_shim + recipe], cwd=root,
                        env=dict(os.environ, PATH=os.defpath, CAPTURE_STATUS=str(status), TRACE_FIXTURE=str(sample)),
                        text=True, capture_output=True, timeout=15)
                    self.assertEqual(result.returncode, status, result.stdout + result.stderr)
                    if status:
                        self.assertNotIn('Trace: ', result.stdout)
                        self.assertEqual(len(list(root.glob('funcgraph-capture.*/trace.txt'))), 1)
                    else:
                        recording, = root.glob('funcgraph-capture.*/trace.txt')
                        self.assertIn(f'Trace: {recording}', result.stdout)
                        self.assertEqual(recording.read_bytes(), sample.read_bytes())

    def test_focused_offline_replay_keeps_mixed_arguments_callers_and_sources(self):
        with tempfile.TemporaryDirectory(prefix='fg-readme-') as directory:
            root = Path(directory) / 'checkout with spaces'
            samples = root / 'samples'
            samples.mkdir(parents=True)
            for filename in ('sample_io.txt', 'sample_mixed.jsonl', 'demo_mixed.c'):
                shutil.copyfile(ROOT / 'samples' / filename, samples / filename)
            configuration = root / 'unrelated.ini'
            configuration.write_text('[default]\nvmlinux = /missing/kernel\n', encoding='utf-8')
            environment = dict(os.environ, FG_CONFIG=str(configuration), FG_PRESET='unrelated-kernel')
            generate = quick_start_blocks('examples.md', 'Offline replay')[0]
            focus, = quick_start_blocks('examples.md', 'Save a report for one task', level=3)
            converter = shlex.join([sys.executable, str(ROOT / 'funcgraph.py')])
            launcher = shlex.join([sys.executable, str(ROOT / 'fgreport')])
            commands = (f'funcgraph() {{ {converter} "$@"; }}\n'
                        f'fgreport() {{ {launcher} "$@"; }}\n' + generate + '\n' + focus)
            result = subprocess.run(['bash', '-eu', '-c', commands], cwd=root,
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
            pack, unpack = [block for block in shell_blocks(GUIDES[1]) if 'mixed.report.tar.gz' in block]
            focus, = quick_start_blocks(GUIDES[1].name, 'Save a report for one task', level=3)
            blocks = (block for heading in ('Offline replay', 'Large reports and the local viewer')
                      for block in quick_start_blocks(GUIDES[1].name, heading) if block not in (pack, unpack, focus))
            lines = (re.sub(r' &&$', '', line.strip()) for block in blocks
                     for line in block.replace('\\\n', '').splitlines())
            recipes = list(dict.fromkeys(line for line in lines if line == 'mkdir -p build/examples' or (
                line.startswith(('funcgraph ', 'fgreport ')) and 'samples/' in line)))
            self.assertEqual(len(recipes), 8)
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
            self.assertEqual(comparison['names'], ['sample_io.txt', 'sample_io_slow.txt'])
            measured = {row[0]: row for row in comparison['rows']}
            read = measured['__x64_sys_read']
            self.assertEqual((read[1:4], read[6:9]), ([1, 6020, 529], [1, 5838, 1000]))
            mark_dirty = measured['__mark_inode_dirty']
            self.assertEqual((mark_dirty[1:3], mark_dirty[6:8]), ([1, 21826], [2, 23260]))
            self.assertEqual(mark_dirty[7] / mark_dirty[6] - mark_dirty[2] / mark_dirty[1], -10196)
            self.assertEqual((measured['__rcu_read_lock'][1], measured['__rcu_read_lock'][6]), (25, 28))
            restricted = helpers.json_script((output / 'compare-sendto.html').read_text(encoding='utf-8'), 'cmpData')
            self.assertEqual(restricted['names'], comparison['names'])
            retained = {row[0]: row for row in restricted['rows']}
            self.assertNotIn('__x64_sys_read', retained)
            self.assertEqual((retained['__rcu_read_lock'][1], retained['__rcu_read_lock'][6]), (18, 19))
            receiver = Path(directory) / 'receiver with spaces'
            receiver.mkdir()
            existing = output / 'mixed.report'
            stale = existing / 'data-old-generation/private.json'
            stale.parent.mkdir()
            stale.write_text('old report data', encoding='utf-8')
            hidden = existing / '.private-notes'
            hidden.write_text('do not send', encoding='utf-8')
            scratch = root / 'archive staging'
            scratch.mkdir()

            def pack_copy():
                return subprocess.run(['bash', '-c', pack], cwd=root, env=dict(environment, TMPDIR=str(scratch)),
                                      text=True, capture_output=True, timeout=20)

            result = pack_copy()
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            listing = [Path(line).parts for line in result.stdout.splitlines() if line.startswith('mixed.report/')]
            self.assertIn(('mixed.report', 'index.html'), listing)
            self.assertIn(('mixed.report', '.funcgraph-sidecar'), listing)
            resources = {parts[1] for parts in listing if len(parts) > 1} - {'index.html', '.funcgraph-sidecar'}
            version, = resources
            self.assertRegex(version, r'^data-[0-9a-f]{32}$')
            self.assertIn(('mixed.report', version, 'timeline.json'), listing)
            self.assertTrue(stale.is_file())
            self.assertTrue(hidden.is_file())
            self.assertEqual(list(scratch.iterdir()), [])
            archive = root / 'mixed.report.tar.gz'
            archived = archive.read_bytes()
            result = pack_copy()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('Choose an unused archive name', result.stderr)
            self.assertEqual(archive.read_bytes(), archived)
            checksum = (root / (archive.name + '.sha256')).read_bytes()
            received_checksum = receiver / (archive.name + '.sha256')
            received_checksum.write_bytes(checksum)
            received = receiver / archive.name
            copied_report = receiver / 'received-report/mixed.report'
            observe = 'fgview() { printf "fgview %s\\n" "$*"; }\n'

            def open_copy():
                return subprocess.run(['bash', '-c', observe + unpack], cwd=receiver,
                                      env=dict(os.environ, LC_ALL='C'), text=True,
                                      capture_output=True, timeout=20)

            received.write_bytes(archived[:-32])
            result = open_copy()
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('mixed.report.tar.gz: FAILED', result.stdout)
            self.assertNotIn('fgview ', result.stdout)
            self.assertFalse(copied_report.parent.exists())

            (receiver / 'previous.report.tar.gz').write_bytes(archived)
            for entries in (checksum.replace(b'mixed.report.tar.gz', b'previous.report.tar.gz'), checksum * 2):
                received_checksum.write_bytes(entries)
                result = open_copy()
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn('Expected one checksum for mixed.report.tar.gz', result.stderr)
                self.assertFalse(copied_report.parent.exists())

            received_checksum.write_bytes(checksum)
            shutil.copyfile(archive, received)
            result = open_copy()
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('fgview received-report/mixed.report --open', result.stdout)
            result = open_copy()
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotIn('fgview ', result.stdout)

            resources = self.read_shared_sidecar(copied_report)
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
