"""Optional trace-cmd container decoding through a small native bridge."""
import atexit
import os
import shlex
import shutil
import subprocess
import tempfile

from .constants import KERNELSHARK_PAYLOAD, PROJECT_DIR


MAGIC = b'\x17\x08Dtracing'
FOCUS_MARKER = '# funcgraph-focus-entry'
WAIT_MARKERS = ('# funcgraph-focus-switch-out', '# funcgraph-focus-switch-in', '# funcgraph-focus-wake')
_WAIT_SLOTS = dict(zip(WAIT_MARKERS, (1, 2, 3)))
_workspace = None
_executable = None


class RawInputError(ValueError):
    """A raw input cannot be decoded without losing its recorded semantics."""


def _helper():
    global _workspace, _executable
    if _executable is not None:
        return _executable
    for runtime in (KERNELSHARK_PAYLOAD, os.path.join(PROJECT_DIR, 'build', 'kernelshark')):
        bundled = os.path.join(runtime, 'bin', 'funcgraph-raw-decode')
        if os.path.isfile(bundled) and os.access(bundled, os.X_OK):
            _executable = bundled
            return _executable
    try:
        subprocess.run(['pkg-config', '--atleast-version=1.5.0', 'libtracecmd'],
                       check=True, capture_output=True)
        flags = subprocess.check_output(
            ['pkg-config', '--cflags', '--libs', 'libtracecmd', 'libtraceevent', 'libtracefs'],
            text=True)
    except (OSError, subprocess.CalledProcessError) as error:
        raise RawInputError('raw input requires pkg-config and the development libraries '
                            'libtracecmd >= 1.5.0, libtraceevent and libtracefs; '
                            'see docs/raw-input.md (or initialize third_party submodules)') from error
    compiler = shlex.split(os.environ.get('CC', 'cc'))
    if not compiler or shutil.which(compiler[0]) is None:
        raise RawInputError('raw input requires a native C compiler (CC, default: cc)')
    workspace = tempfile.TemporaryDirectory(prefix='funcgraph-raw-')
    executable = os.path.join(workspace.name, 'decode')
    source = os.path.join(PROJECT_DIR, 'fglib', 'native', 'raw.c')
    try:
        result = subprocess.run(compiler + ['-std=c11', '-O2', '-Wall', '-Wextra', source,
                                          '-o', executable] + shlex.split(flags),
                                capture_output=True, text=True)
        if result.returncode:
            raise RawInputError('cannot build raw decoder: ' + result.stderr[-4000:])
    except OSError as error:
        workspace.cleanup()
        raise RawInputError('cannot run raw decoder compiler: ' + str(error)) from error
    except BaseException:
        workspace.cleanup()
        raise
    _workspace, _executable = workspace, executable
    atexit.register(workspace.cleanup)
    return executable


def read_lines(path, instance=None, focus=None, project=None):
    """Decode one buffer, optionally consuming all rows through a projection before returning."""
    command = [_helper(), os.path.abspath(path)]
    if instance is not None or focus is not None:
        command.append(instance or '')
    if focus is not None:
        command.extend([focus] if isinstance(focus, str) else focus)
    with tempfile.TemporaryFile() as errors:
        with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=errors) as process:
            try:
                decoded = (line.decode('utf-8', errors='replace').rstrip('\r\n') for line in process.stdout)
                lines = list(decoded) if project is None else project(decoded)
            except BaseException:
                process.kill()
                raise
            status = process.wait()
        if status:
            errors.seek(0, os.SEEK_END)
            errors.seek(max(0, errors.tell() - 4000))
            detail = errors.read().decode('utf-8', errors='replace').strip()
            raise RawInputError('cannot decode trace-cmd input: ' + (detail or 'decoder exited ' + str(status)))
    return lines


def extract_wait_records(lines):
    """Remove decoder markers; return the specific line objects, not their text values."""
    markers = {marker: [] for marker in WAIT_MARKERS}
    for index, line in enumerate(lines):
        if line in markers:
            markers[line].append(index)
    records = []
    for marker, deltas in zip(WAIT_MARKERS, ((-1, 1), (1,), (1,))):
        positions = markers[marker]
        records.extend(lines[positions[0] + delta]
                       if len(positions) == 1 and 0 <= positions[0] + delta < len(lines) else None
                       for delta in deltas)
    for index in sorted((index for positions in markers.values() for index in positions), reverse=True):
        del lines[index]
    return tuple(records)


class WaitRecords:
    """Capture the original neighbors of unique wait markers while streaming rows."""

    def __init__(self):
        self.records = [None] * 4

    def rows(self, lines):
        seen = set()
        previous = pending = None
        for line in lines:
            if pending is not None:
                self.records[pending] = line
                pending = None
            slot = _WAIT_SLOTS.get(line) if line.startswith('#') else None
            if slot is None:
                yield line
            elif slot in seen:
                self.records[slot] = None
                if slot == 1:
                    self.records[0] = None
            else:
                seen.add(slot)
                if slot == 1:
                    self.records[0] = previous
                pending = slot
            previous = line
