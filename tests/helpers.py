"""Shared helpers for the FuncGraph self-tests (standard library only)."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, 'tests', 'data')
sys.path.insert(0, ROOT)

# Captured on a Raspberry Pi 4 (6.18, arm64) with different option sets, first 1500 lines each.
FIXTURES = {
    'pi4_full': 'abstime + proc + latency-format + retval + retaddr + tail',
    'pi4_default': 'kernel defaults: cpu + duration + overhead + irqs',
    'pi4_sched': 'full + sched_switch/sched_wakeup events',
    'pi4_noproc': 'abstime + latency-format + retval, no funcgraph-proc',
    'pi4_nodur': 'abstime + proc + retval, no funcgraph-duration',
    'pi4_args': 'abstime + proc + retval + args, no retaddr',
    # QEMU x86_64, 7.2 with BTF-aware funcgraph-retval (type-aware ret=, no ret= for void,
    # ERR_PTR as errno) and fast args printing: args + retaddr together
    'vm72_full': 'fgcapture --args --sched --calibrate on 7.2 (trim_retval): all options incl. args + retaddr',
}

FAKE_FADDR2LINE = """#!/bin/sh
# Fake faddr2line: resolves every func+off/len to kernel/fake.c:2
for a in "$@"; do
  case "$a" in
    --*|*vmlinux*) ;;
    *) echo "$a:"; echo "${a%%+*} at $FAKE_SRC/$FAKE_SOURCE_FILE:2" ;;
  esac
done
"""

FAKE_INLINE_FADDR2LINE = """#!/bin/sh
listed=false
for argument in "$@"; do
  [ "$argument" = --list ] && listed=true
done
for argument in "$@"; do
  case "$argument" in
    --*|*vmlinux*) ;;
    *) printf '%s:\\n' "$argument"
       printf 'inline_helper at %s/%s:2\\n' "$FAKE_SRC" "$FAKE_SOURCE_FILE"
       if "$listed"; then printf ' 1\\tint a;\\n>2<\\tint b;\\n 3\\tint c;\\n'; fi
       printf ' (inlined by) traced_outer at %s/%s:3\\n' "$FAKE_SRC" "$FAKE_SOURCE_FILE"
       if "$listed"; then printf ' 2\\tint b;\\n>3<\\tint c;\\n'; fi ;;
  esac
done
"""


def fixture(name):
    return os.path.join(ROOT, 'ftrace.txt') if name == 'x86' else os.path.join(DATA, name + '.txt')


def open_timeline_tools(page):
    if not page.locator('.tl-options').is_visible():
        page.locator('[data-act=options]').click()


def click_timeline_tool(page, selector):
    target = page.locator(selector)
    if not target.is_visible():
        open_timeline_tools(page)
    target.click()
    if page.locator('.tl-options').is_visible():
        page.locator('[data-act=options]').click()


class FakeKernel:
    """A fake kernel with optional listed-source resolver/capability stubs."""

    def __init__(self, inline_source=False, listing=True, source_file='kernel/fake.c'):
        self.dir = tempfile.mkdtemp(prefix='fgtest_')
        self.ksrc = os.path.join(self.dir, 'ksrc')
        os.makedirs(os.path.join(self.ksrc, 'scripts'))
        self.source_file = source_file
        source_path = os.path.join(self.ksrc, source_file)
        os.makedirs(os.path.dirname(source_path), exist_ok=True)
        with open(source_path, 'w') as f:
            f.write('int a;\nint b;\nint c;\n')
        tool = os.path.join(self.ksrc, 'scripts', 'faddr2line')
        with open(tool, 'w') as f:
            f.write(FAKE_INLINE_FADDR2LINE if inline_source else FAKE_FADDR2LINE)
        os.chmod(tool, 0o755)
        if inline_source:
            capability = os.path.join(self.ksrc, 'scripts', 'gawk')
            with open(capability, 'w') as stream:
                stream.write('#!/bin/sh\n[ "$1" = --version ] && exit ' + ('0' if listing else '1') + '\n')
            os.chmod(capability, 0o755)
        self.vmlinux = os.path.join(self.dir, 'vmlinux')
        with open(self.vmlinux, 'wb') as f:
            f.write(b'\0' * 64)

    def run(self, trace, *opts, out='out.html'):
        """Run funcgraph.py, return (html_text, completed_process)."""
        out = os.path.join(self.dir, out)
        cmd = [sys.executable, os.path.join(ROOT, 'funcgraph.py'), '--vmlinux', self.vmlinux,
               '--kernel-src', self.ksrc, '--output', out] + list(opts) + [trace]
        env = dict(os.environ, FAKE_SRC=self.ksrc, FAKE_SOURCE_FILE=self.source_file)
        env['PATH'] = os.path.join(self.ksrc, 'scripts') + os.pathsep + env.get('PATH', '')
        env.pop('CROSS_COMPILE', None)
        p = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=600)
        if p.returncode != 0:
            raise AssertionError(f'funcgraph.py failed ({p.returncode}):\n{p.stdout}\n{p.stderr}')
        entry = os.path.join(out, 'index.html') if os.path.isdir(out) else out
        with open(entry, encoding='utf-8') as f:
            return f.read(), p

    def close(self):
        shutil.rmtree(self.dir, ignore_errors=True)


def json_script(html_text, elem_id):
    m = re.search(r'<script type="application/json" id="%s">(.*?)</script>' % re.escape(elem_id), html_text, re.S)
    return json.loads(m.group(1)) if m else None


BASH_BLOCK = r'^```bash\n(.*?)^```'


def shell_blocks(path):
    return re.findall(BASH_BLOCK, path.read_text(encoding='utf-8'), re.M | re.S)


def quick_start_blocks(filename, heading, *, level=2):
    content = (Path(ROOT) / 'docs' / filename).read_text(encoding='utf-8')
    tokens = re.finditer(r'^```(?P<language>[^\n`]*)\n(?P<code>.*?)^```[ \t]*$'
                         r'|^(?P<heading>#{1,6}) (?P<title>[^\n]+)$', content, re.M | re.S)
    found = False
    blocks = []
    for token in tokens:
        marks = token['heading']
        if marks is not None:
            if found and len(marks) <= level:
                break
            if len(marks) == level and token['title'] == heading:
                found = True
        elif found and token['language'] == 'bash':
            blocks.append(token['code'])
    if not found:
        raise ValueError(f'No heading {heading!r} in {filename}')
    return blocks


def have(cmd):
    return shutil.which(cmd) is not None
