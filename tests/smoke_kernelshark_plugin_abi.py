"""Verify plugin compatibility and open a raw trace through fgreport."""

import os
import resource
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from raw_fixture import container

INCOMPATIBLE_PLUGIN = 'Ignoring incompatible FuncGraph plugin:'


def open_recording(bundle, trace, env, scratch, *, incompatible_plugin=None):
    launcher = Path(__file__).resolve().parents[1] / 'fgreport'
    cache = Path(tempfile.mkdtemp(prefix='recording-cache-', dir=scratch))
    env = {**env, 'KS_USER_CACHE_DIR': str(cache)}
    settings = cache / 'setting.ini'
    command = [sys.executable, str(launcher), 'kernelshark', '--checkout',
               str(bundle.parent.parent), str(trace)]
    with tempfile.TemporaryFile() as log:
        process = subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline and process.poll() is None:
                if settings.is_file() and trace.name in settings.read_text():
                    break
                time.sleep(0.05)
            else:
                log.seek(0)
                raise AssertionError(f'Recording did not open (exit={process.poll()}):\n'
                                     + log.read().decode(errors='replace'))
            log.seek(0)
            output = log.read().decode(errors='replace')
            assert process.poll() is None, output
            if incompatible_plugin is None:
                assert INCOMPATIBLE_PLUGIN not in output, output
            else:
                assert f'{INCOMPATIBLE_PLUGIN} {incompatible_plugin}.' in output, output
        finally:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    bundle = Path(sys.argv[1]).resolve()
    compiler = shlex.split(os.environ.get('CC', 'cc'))
    with tempfile.TemporaryDirectory(prefix='kernelshark-plugin-abi-') as directory:
        scratch = Path(directory)
        env = os.environ.copy()
        for setting in ('XDG_CACHE_HOME', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_RUNTIME_DIR'):
            path = scratch / setting
            path.mkdir(mode=0o700)
            env[setting] = str(path)
        env.pop('KS_USER_CACHE_DIR', None)

        def launch(*args):
            return subprocess.run([str(bundle / 'bin/kernelshark'), *args, '-v'], env=env,
                                  capture_output=True, text=True, check=True, timeout=20)

        if len(sys.argv) > 2:
            trace = Path(sys.argv[2]).resolve(strict=True)
        else:
            trace = scratch / 'all-options.dat'
            trace.write_bytes(container(args=True, retval=True, retaddr=True, instance='cat', empty_top=True))
        assert INCOMPATIBLE_PLUGIN not in launch().stderr, 'the bundled plugin was rejected'
        open_recording(bundle, trace, env, scratch)

        mixed_bundle = scratch / 'mixed' / 'build' / 'kernelshark'
        (mixed_bundle / 'bin').mkdir(parents=True)
        (mixed_bundle / 'lib').mkdir()
        shutil.copy2(bundle / 'bin/kernelshark', mixed_bundle / 'bin/kernelshark')
        plugin = mixed_bundle / 'lib/plugin-funcgraph.so'
        for library in (bundle / 'lib').iterdir():
            if library.name != plugin.name:
                (mixed_bundle / 'lib' / library.name).symlink_to(library)
        for probe in ('', 'const char *kshark_funcgraph_abi_v1(void) { return "mismatch"; }'):
            source = ('#include <stdlib.h>\n'
                      'void *kshark_plugin_menu_initializer(void *gui) { abort(); }\n' + probe + '\n')
            subprocess.run([*compiler, '-shared', '-fPIC', '-x', 'c', '-', '-o', str(plugin)],
                           input=source, text=True, check=True)
            result = launch('-p', str(plugin))
            assert f'{INCOMPATIBLE_PLUGIN} {plugin}.' in result.stderr, result.stderr
            open_recording(mixed_bundle, trace, env, scratch, incompatible_plugin=plugin)
    print('PASS: fgreport opens the recording with a matching plugin and skips incompatible bundled plugins')


if __name__ == '__main__':
    main()
