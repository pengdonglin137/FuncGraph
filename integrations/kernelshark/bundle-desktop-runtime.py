"""Stage the Ubuntu desktop userspace; leave the host ABI and graphics stack alone."""

import os
import re
import shutil
import subprocess
import sys
from collections import deque
from pathlib import Path


HOST_LIBRARY = re.compile(
    r'(?:ld-linux[^/]*|lib(?:c|m|pthread|dl|rt|resolv|util|anl|'
    r'gcc_s|stdc\+\+|GL|GLX|GLdispatch|OpenGL|EGL|GLESv[12]|gbm|drm\w*))\.so(?:\..*)?'
)
QT_PLUGINS = (
    'platforms/libqxcb.so',
    'xcbglintegrations/libqxcb-glx-integration.so',
)


def command(*args, env=None):
    return subprocess.check_output(args, env=env, text=True).strip()


def dependencies(binary, env):
    needed = re.findall(r'\(NEEDED\).*\[(.*?)\]', command('readelf', '-dW', binary, env=env))
    if not needed:
        return []
    resolved = {name: Path(path) for name, path in re.findall(
        r'^\s*(\S+) => (/.+) \(0x[0-9a-f]+\)$', command('ldd', binary, env=env), re.MULTILINE)}
    needed = [name for name in needed if not HOST_LIBRARY.fullmatch(name)]
    for name in needed:
        if '/' in name or name not in resolved:
            raise RuntimeError(f'{binary}: cannot resolve {name}')
    return [(name, resolved[name]) for name in needed]


def record_sources(package, copied):
    notices = package / 'Desktop-Runtime-LICENSES'
    notices.mkdir()
    aliases = {}
    for relative, source in copied.items():
        real = str(source.resolve())
        aliases[relative] = [str(source), real]
        if real.startswith('/usr/lib/'):
            aliases[relative].append(real[4:])
    queries = sorted({alias for paths in aliases.values() for alias in paths})
    result = subprocess.run(['dpkg-query', '-S', *queries], text=True, capture_output=True)
    owners = dict(line.rsplit(': ', 1)[::-1] for line in result.stdout.splitlines())
    packages = {}
    rows = ['File or static input\tUbuntu binary package\tUbuntu source package\tSource version']
    for relative, paths in sorted(aliases.items()):
        owner = next((owners[path] for path in paths if path in owners), None)
        if owner is None:
            raise RuntimeError(f'No Ubuntu package found for {copied[relative]}')
        if owner not in packages:
            source = command('dpkg-query', '-W', '-f=${source:Package}\t${source:Version}', owner)
            binary = owner.split(':', 1)[0]
            shutil.copyfile(Path('/usr/share/doc') / binary / 'copyright', notices / binary)
            packages[owner] = source
        rows.append(f'{relative}\t{owner}\t{packages[owner]}')
    (notices / 'ubuntu-sources.tsv').write_text('\n'.join(rows) + '\n', encoding='utf-8')
    shutil.copytree('/usr/share/common-licenses', notices / 'common-licenses')


def bundle(runtime, static_inputs):
    env = {**os.environ, 'LC_ALL': 'C', 'QT_SELECT': 'qt5'}
    env.pop('LD_PRELOAD', None)
    env.pop('LD_AUDIT', None)
    lib = runtime / 'lib'
    env['LD_LIBRARY_PATH'] = str(lib)
    gui = runtime / 'bin/kernelshark'
    qt_lib = Path(command('qmake', '-query', 'QT_INSTALL_LIBS', env=env))
    qt_plugins = Path(command('qmake', '-query', 'QT_INSTALL_PLUGINS', env=env))
    linked_qt = dict(dependencies(gui, env)).get('libQt5Core.so.5')
    if not linked_qt or linked_qt.resolve() != (qt_lib / 'libQt5Core.so.5').resolve():
        raise RuntimeError('qmake does not describe the Qt 5 used by KernelShark')

    copied = {}

    def stage(source, destination):
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
        copied[destination.relative_to(runtime.parent.parent).as_posix()] = source

    font = Path('/usr/share/fonts/truetype/freefont/FreeSans.ttf')
    stage(font, runtime / 'share/fonts/FreeSans.ttf')
    roots = [gui, *(binary for binary in sorted(lib.glob('*.so*')) if not binary.is_symlink())]
    for name in QT_PLUGINS:
        plugin = runtime / 'qt-plugins' / name
        stage(qt_plugins / name, plugin)
        roots.append(plugin)
    pending = deque(roots)
    visited = set()
    while pending:
        binary = pending.popleft().resolve()
        if binary in visited:
            continue
        visited.add(binary)
        for name, source in dependencies(binary, env):
            destination = lib / name
            if not destination.exists():
                stage(source, destination)
            pending.append(destination)

    for binary in sorted(visited):
        relative = os.path.relpath(lib, binary.parent)
        command('patchelf', '--set-rpath', f'$ORIGIN/{relative}', binary, env=env)
    env.pop('LD_LIBRARY_PATH')
    for binary in sorted(visited):
        for name, source in dependencies(binary, env):
            if lib not in source.resolve().parents:
                raise RuntimeError(f'{binary}: {name} still resolves outside the archive: {source}')
    (gui.parent / 'qt.conf').write_text('[Paths]\nPrefix=..\nPlugins=qt-plugins\n', encoding='ascii')
    core = (lib / 'libkshark.so.2').relative_to(runtime.parent.parent)
    copied.update({f'{core} <- {source.name}': source for source in static_inputs})
    record_sources(runtime.parent.parent, copied)


if __name__ == '__main__':
    try:
        bundle(Path(sys.argv[1]).resolve(strict=True), [Path(arg) for arg in sys.argv[2:]])
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f'Cannot bundle KernelShark desktop runtime: {error}')
