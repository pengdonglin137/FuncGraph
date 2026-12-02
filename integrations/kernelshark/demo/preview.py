"""Start the synthetic recording in an isolated desktop workspace."""
import json
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def run_preview(root, recording, workspace=None):
    with tempfile.TemporaryDirectory(prefix='funcgraph-preview-') as temp:
        directory = Path(temp)
        arguments = [str(recording)]
        if workspace is not None:
            session = directory / 'workspace.json'
            session.write_text(json.dumps(workspace), encoding='utf-8')
            arguments = ['--session', str(session)]
        env = os.environ.copy()
        env.pop('FG_CONFIG', None)
        env.update({f'XDG_{kind.upper()}_HOME': str(directory / kind)
                    for kind in ('config', 'state', 'cache')})
        return subprocess.call([sys.executable, str(root / 'fgreport'), 'kernelshark', '--checkout',
                                str(root), '--no-preset', *arguments], env=env)


def main(root, mode):
    if mode == '--events-filter-demo':
        return run_preview(root, root / 'Demo' / 'events-filtering.dat')
    empty_task = mode == '--empty-task-demo'
    trace = root / 'Demo' / ('incomplete-task.dat' if empty_task else 'trace.dat')
    timeline = {'buffer': '\x1b', 'cpu': -1, 'depth': 0, 'file': str(trace),
                'pid': 7 if empty_task else 42, 'version': 1}
    if not empty_task:
        entry = struct.pack('<HBBiQQ', 11, 0, 1, 42, 0x1100, 1)
        anchor = ['1000000101', str(trace.read_bytes().index(entry) - 4), 11, 0, 42]
        timeline['inspection'] = {'event': anchor, 'interval': anchor, 'visible': True}
    workspace = {
        'type': 'kshark.config.session', 'MainWindow': [1350, 840],
        'Model': {'type': 'kshark.config.model', 'range': [999999950, 1000000600], 'bins': 1000},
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
            'TraceDetailsLayout': {'right': True, 'rightPercent': 36},
            'FuncGraphTimeline': timeline,
        },
    }
    return run_preview(root, trace, workspace)


if __name__ == '__main__':
    sys.exit(main(Path(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else '--demo'))
