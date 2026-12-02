#!/usr/bin/env python3
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


PRESET = 'Inline demo'
TRACE = 'inline-demo.dat'
IMAGE = 'inline-demo.elf'


def build(directory):
    script = Path(__file__).resolve()
    sys.path.insert(0, str(script.parents[3] / 'tests'))
    from raw_fixture import container

    directory.mkdir(parents=True, exist_ok=True)
    shutil.copy2(script, directory / script.name)
    shutil.copy2(script.with_name('inline.c'), directory / 'inline.c')
    subprocess.run([
        'gcc', '-g', '-O2', '-fno-pie', '-no-pie', '-nostdlib', '-fno-stack-protector',
        f'-fdebug-prefix-map={directory}=.', '-Wl,-Ttext=0x1000,--section-start=.demo_child=0x1100,-e,root',
        '-o', IMAGE, 'inline.c',
    ], cwd=directory, check=True)
    (directory / IMAGE).chmod(0o644)
    disassembly = subprocess.check_output(
        ['objdump', '-d', '--disassemble=root', IMAGE], cwd=directory, text=True)
    call = re.search(r'^\s*[0-9a-f]+:\s.*\bcallq?\s+1100\s+<read_value>\n\s*([0-9a-f]+):', disassembly, re.M)
    if not call:
        raise ValueError('Could not locate the recorded call from root to read_value')
    return_site = int(call[1], 16)
    frames = subprocess.check_output(
        ['addr2line', '-f', '-i', '-e', IMAGE, hex(return_site - 1)], cwd=directory, text=True).splitlines()
    if frames[::2] != ['decode', 'prepare', 'root']:
        raise ValueError(f'Unexpected DWARF inline chain: {frames[::2]}')
    trace = container(retaddr=True, dynamic_args=True, child_name='read_value', child_return_address=return_site)
    entry = struct.pack('<HBBiQQQ', 11, 0, 1, 42, 0x1100, 1, return_site)
    if trace.count(entry) != 1:
        raise ValueError('The synthetic recording must have exactly one read_value entry')
    (directory / TRACE).write_bytes(trace)
    anchor = ['1000000101', str(trace.index(entry) - 4), 11, 0, 42]
    (directory / 'entry.json').write_text(json.dumps(anchor), encoding='utf-8')


def workspace(trace, anchor):
    return {
        'type': 'kshark.config.session', 'MainWindow': [1440, 860],
        'Model': {'type': 'kshark.config.model', 'range': [999999750, 1000000750], 'bins': 1000},
        'data streams': [{
            'type': 'kshark.config.stream', 'stream id': 0,
            'data': {'type': 'kshark.config.data', 'file': str(trace), 'name': 'top buffer',
                     'time': int(trace.stat().st_mtime)},
            'filters': {'type': 'kshark.config.filter', 'filter mask': 7},
            'plugins': {'type': 'kshark.config.plugins', 'registered': []},
            'CPUPlots': [0], 'TaskPlots': [],
        }],
        'ComboPlots': [], 'CpuTracksExpanded': False, 'Splitter': [2, 1], 'ColorScheme': 0.75,
        'Extensions': {
            'TraceDetailsLayout': {'right': True, 'rightPercent': 43},
            'FuncGraphTimeline': {
                'buffer': '\x1b', 'cpu': -1, 'depth': 0, 'file': str(trace), 'pid': 42,
                'preset': PRESET, 'scroll': 0, 'version': 1,
                'inspection': {'event': anchor, 'interval': anchor, 'wait': False, 'visible': True,
                               'page': 'funcgraph-function-details-source-page'},
            },
        },
    }


def launch(directory, checkout, check_launch=False):
    if not shutil.which('addr2line'):
        raise ValueError('Install binutils (addr2line) to try the inline-source demo.')
    try:
        import elftools
    except ImportError as error:
        raise ValueError('Install pyelftools for the Python interpreter running FuncGraph.') from error

    trace = directory / TRACE
    anchor = json.loads((directory / 'entry.json').read_text(encoding='utf-8'))
    for path in (trace, directory / IMAGE, directory / 'inline.c'):
        if not path.is_file():
            raise ValueError(f'Missing demo file: {path}')
    environment = os.environ.copy()
    environment.pop('CROSS_COMPILE', None)
    environment.pop('LLVM', None)
    environment['FUNCGRAPH_FGREPORT'] = str(checkout / 'fgreport')
    with tempfile.TemporaryDirectory(prefix='funcgraph-inline-') as temp:
        local = Path(temp)
        config = local / 'demo.ini'
        session = local / 'workspace.json'
        environment.update({f'XDG_{kind.upper()}_HOME': str(local / kind) for kind in ('config', 'state', 'cache')})
        config.write_text(f'[preset {PRESET}]\nvmlinux = {directory / IMAGE}\n'
                          f'kernel-src = {directory}\nno-btf = true\nbase-url =\n', encoding='utf-8')
        session.write_text(json.dumps(workspace(trace, anchor)), encoding='utf-8')
        command = [sys.executable, str(checkout / 'fgreport'), 'kernelshark', '--checkout', str(checkout),
                   '--config', str(config), '--preset', PRESET]
        command.extend(['--check-launch'] if check_launch else ['--session', str(session)])
        return subprocess.call(command, env=environment)


def main():
    parser = argparse.ArgumentParser(description='Build or open the self-contained FuncGraph inline-source demo')
    parser.add_argument('mode', choices=('build', 'launch'))
    parser.add_argument('directory', type=Path, help='directory containing the generated demo files')
    parser.add_argument('--checkout', type=Path, help='built FuncGraph checkout or unpacked preview (launch only)')
    parser.add_argument('--check-launch', action='store_true', help='check demo assets and launcher without opening a window')
    options = parser.parse_args()
    directory = options.directory.resolve()
    try:
        if options.mode == 'build':
            build(directory)
            return 0
        if not options.checkout:
            parser.error('launch requires --checkout')
        return launch(directory, options.checkout.resolve(), options.check_launch)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Inline demo: {error}\n')


if __name__ == '__main__':
    sys.exit(main())
