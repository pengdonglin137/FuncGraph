"""Open the packaged recording and verify that Qt and FuncGraph load from the archive."""

import argparse
import os
import subprocess
import sys
import tempfile
import time
import venv
from pathlib import Path


def convert_headless(demo, scratch, launcher):
    original = demo.read_bytes()
    recording = Path(scratch) / 'saved recording.dat'
    recording.write_bytes(original)
    report = Path(scratch) / 'trace report.html'
    command = [*launcher, '--no-config', '--timeline',
               '--report-mode', 'single', '--output', report.name, recording.name]
    env = {'PATH': '/nonexistent', 'CC': '/nonexistent', 'HOME': scratch,
           'FG_CONFIG': str(Path(scratch) / 'unavailable config.ini'), 'PYTHONDONTWRITEBYTECODE': '1'}
    subprocess.run(command, cwd=scratch, env=env, check=True, timeout=15, capture_output=True, text=True)
    html = report.read_text(encoding='utf-8')
    if 'id="tlData"' not in html or 'read_value' not in html or recording.read_bytes() != original:
        raise RuntimeError('The headless conversion did not preserve the recording and produce a single Timeline report')


def open_recording(launcher, trace, env, settings, expected, runtime, *, launch_options=('--no-preset', '--')):
    settings.unlink(missing_ok=True)
    with tempfile.TemporaryFile() as output:
        launch = [*launcher, *launch_options, trace.name]
        process = subprocess.Popen(launch, cwd=trace.parent, env=env, stdout=output, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 20
            missing = expected
            ready = False
            while process.poll() is None and time.monotonic() < deadline:
                try:
                    mappings = Path(f'/proc/{process.pid}/maps').read_text().splitlines()
                except FileNotFoundError:
                    break
                loaded = {Path(columns[5]) for line in mappings if len(columns := line.split(maxsplit=5)) == 6
                          and columns[5].startswith('/')}
                for library in loaded:
                    if library.name.startswith(('libtrace', 'libjson-c')) and '.so' in library.name:
                        raise RuntimeError(f'KernelShark loaded a shared trace or JSON library: {library}')
                    if library.name.startswith('libQt5') and runtime not in library.parents:
                        raise RuntimeError(f'KernelShark loaded Qt from outside the archive: {library}')
                missing = sorted(expected - loaded)
                if not missing and settings.is_file() and str(trace) in settings.read_text():
                    ready = True
                    break
                time.sleep(0.05)
            output.seek(0)
            log = output.read().decode(errors='replace')
            if (not ready or process.poll() is not None or 'Failed to create context' in log
                    or 'Ignoring incompatible FuncGraph plugin' in log):
                detail = f'missing libraries: {missing}' if missing else 'recording did not open cleanly'
                raise RuntimeError(f'{launcher}: cannot open {trace} ({detail}):\n{log}')
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


def open_from_installed_wheel(wheel, package, trace, env, scratch, settings, expected, runtime, *, bundled):
    virtualenv = Path(scratch) / 'wheel-venv'
    venv.create(virtualenv, with_pip=True)
    subprocess.run([virtualenv / 'bin/python', '-m', 'pip', 'install', '--no-index', '--no-deps', wheel],
                   cwd=scratch, env=env, check=True, timeout=30)
    installed = [str(virtualenv / 'bin/fgreport'), 'kernelshark']
    if bundled:
        wheel_runtime = Path(subprocess.check_output(
            [virtualenv / 'bin/python', '-I', '-c',
             'from fglib.constants import KERNELSHARK_PAYLOAD; print(KERNELSHARK_PAYLOAD)'],
            cwd=scratch, env=env, text=True, timeout=5).strip()).resolve(strict=True)
        if virtualenv not in wheel_runtime.parents:
            raise RuntimeError(f'Using a runtime from outside the installed wheel: {wheel_runtime}')
        check_static_inputs(wheel_runtime / 'Desktop-Runtime-LICENSES')
        open_recording(installed, trace, env, settings, runtime_libraries(wheel_runtime), wheel_runtime,
                       launch_options=())
        convert_headless(package / 'Demo/trace.dat', scratch, [str(virtualenv / 'bin/funcgraph')])
        print('PASS: installed wheel opens the trace without registration and converts it without a compiler')
        return
    missing = subprocess.run([*installed, '--', trace.name], cwd=trace.parent, env=env,
                             capture_output=True, text=True, timeout=5)
    if missing.returncode != 2 or './start --app --install-desktop' not in missing.stderr:
        raise RuntimeError(f'The installed launcher did not explain how to register the desktop:\n{missing.stderr}')
    subprocess.run([str(package / 'start'), '--app', '--install-desktop'], cwd=scratch,
                   env=env, check=True, timeout=10)
    open_recording(installed, trace, env, settings, expected, runtime)


def runtime_libraries(runtime):
    expected = {runtime / path for path in (
        'lib/libQt5Core.so.5', 'lib/libkshark.so.2', 'lib/plugin-funcgraph.so',
        'lib/plugin-event_field_plot.so', 'lib/plugin-kvm_combo.so', 'lib/plugin-latency_plot.so',
        'lib/plugin-missed_events.so', 'lib/plugin-sched_events.so',
        'qt-plugins/platforms/libqxcb.so',
        'qt-plugins/xcbglintegrations/libqxcb-glx-integration.so',
    )}
    expected.update((runtime / 'lib').glob('plugin-*.so'))
    for library in ('libkshark-gui', 'libkshark-plot'):
        matches = list((runtime / 'lib').glob(f'{library}.so.*'))
        if not matches:
            raise RuntimeError(f'The desktop archive is missing {library}')
        expected.update(matches)
    expected = {library.resolve(strict=True) for library in expected}
    for pattern in ('libtrace*.so*', 'libjson-c.so*'):
        if any((runtime / 'lib').glob(pattern)):
            raise RuntimeError(f'The desktop package still ships a shared copy of {pattern}')
    return expected


def check_static_inputs(notices):
    rows = (notices / 'ubuntu-sources.tsv').read_text(encoding='utf-8').splitlines()[1:]
    inputs = set()
    for row in rows:
        filename, package, source, version = row.split('\t')
        consumer, separator, archive = filename.partition(' <- ')
        if separator and Path(consumer).name == 'libkshark.so.2' and package and source and version:
            inputs.add(archive)
    missing = {'libjson-c.a', 'libz.a', 'libzstd.a'} - inputs
    if missing:
        raise RuntimeError(f'Missing static inputs in the desktop license manifest: {sorted(missing)}')


def main(package, trace, wheel=None, *, wheel_has_desktop=False):
    if os.geteuid() == 0:
        raise RuntimeError('Run the desktop smoke test as a regular user; KernelShark warns on root startup')
    runtime = package / 'build/kernelshark'
    expected = runtime_libraries(runtime)
    check_static_inputs(package / 'Desktop-Runtime-LICENSES')
    with tempfile.TemporaryDirectory() as scratch:
        env = {**os.environ, 'HOME': scratch, 'KS_USER_CACHE_DIR': scratch, 'QT_QPA_PLATFORM': 'xcb',
               'QT_XCB_GL_INTEGRATION': 'xcb_glx', 'LIBGL_ALWAYS_SOFTWARE': '1', 'LD_BIND_NOW': '1'}
        for variable, directory in (('XDG_CACHE_HOME', 'cache'), ('XDG_CONFIG_HOME', 'config'),
                                    ('XDG_DATA_HOME', 'data'), ('XDG_RUNTIME_DIR', 'runtime')):
            path = Path(scratch) / directory
            path.mkdir(mode=0o700)
            env[variable] = str(path)
        for variable in ('LD_LIBRARY_PATH', 'QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH', 'FG_CONFIG', 'FG_PRESET'):
            env.pop(variable, None)
        registration = Path(scratch) / 'data/funcgraph/kernelshark-checkout'
        registration.parent.mkdir()
        registration.write_text(str(Path(scratch) / 'missing checkout') + '\n', encoding='utf-8')
        subprocess.run([str(package / 'fgreport'), 'kernelshark', '--check-launch'], cwd=scratch, env=env,
                       check=True, timeout=5)
        decoded = subprocess.check_output([runtime / 'bin/funcgraph-raw-decode', package / 'Demo/trace.dat'],
                                          cwd=scratch, env={}, timeout=10)
        if b'read_value' not in decoded:
            raise RuntimeError('The standalone decoder did not decode the packaged recording')
        convert_headless(package / 'Demo/trace.dat', scratch, [sys.executable, str(package / 'funcgraph.py')])
        foreign = Path(scratch) / 'foreign runtime'
        foreign.mkdir()
        (foreign / 'libQt5Core.so.5').write_text('not a shared library', encoding='ascii')
        for variable in ('LD_LIBRARY_PATH', 'QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH'):
            env[variable] = str(foreign)
        settings = Path(scratch) / 'setting.ini'
        open_recording([str(package / 'start')], trace, env, settings, expected, runtime)
        open_recording([str(package / 'fgreport'), 'kernelshark'], trace, env, settings, expected, runtime)
        if wheel is not None:
            if not wheel_has_desktop:
                registration.unlink()
            open_from_installed_wheel(wheel, package, trace, env, scratch, settings, expected, runtime,
                                      bundled=wheel_has_desktop)
            if not wheel_has_desktop:
                print('PASS: installed fgreport opens the trace after registering the extracted archive')
    print('PASS: static decoder and both relocated desktop launchers with packaged Qt and shared plugins')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package', type=Path)
    parser.add_argument('trace', type=Path, nargs='?')
    parser.add_argument('--wheel', type=Path)
    parser.add_argument('--wheel-has-desktop', action='store_true')
    options = parser.parse_args()
    if options.wheel_has_desktop and options.wheel is None:
        parser.error('--wheel-has-desktop requires --wheel')
    package = options.package.resolve(strict=True)
    trace = (options.trace or package / 'Demo/trace.dat').resolve(strict=True)
    main(package, trace, options.wheel.resolve(strict=True) if options.wheel else None,
         wheel_has_desktop=options.wheel_has_desktop)
