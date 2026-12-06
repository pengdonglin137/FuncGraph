"""Optionally stage native runtimes into a Linux platform wheel."""
import os
import importlib.util
from pathlib import Path
import platform
import shutil

from setuptools import Distribution, setup
from setuptools.command.build_py import build_py
from wheel.bdist_wheel import bdist_wheel


def native_tools():
    specification = importlib.util.spec_from_file_location('uftrace_dist', Path(__file__).parent / 'scripts/uftrace_dist.py')
    module = importlib.util.module_from_spec(specification)
    specification.loader.exec_module(module)
    return module


class NativeDistribution(Distribution):
    def has_ext_modules(self):
        return bool(os.environ.get('FG_UFTRACE_PREFIX') or os.environ.get('FG_DESKTOP_PACKAGE'))


def stage_desktop(package, destination):
    if platform.system() != 'Linux' or platform.machine() != 'x86_64':
        raise ValueError('The desktop wheel is supported on Linux x86_64 only')
    runtime = package / 'build/kernelshark'
    for executable in ('bin/kernelshark', 'bin/funcgraph-raw-decode'):
        path = runtime / executable
        if not path.is_file() or not os.access(path, os.X_OK):
            raise ValueError(f'Cannot stage missing desktop executable: {path}')
    for relative in ('bin/qt.conf', 'lib/plugin-funcgraph.so', 'lib/libQt5Core.so.5',
                     'qt-plugins/platforms/libqxcb.so'):
        if not (runtime / relative).is_file():
            raise ValueError(f'Cannot stage incomplete desktop package: {runtime / relative}')
    shutil.copytree(runtime, destination)
    for notices in ('KernelShark-LICENSES', 'Desktop-Runtime-LICENSES'):
        shutil.copytree(package / notices, destination / notices)


class BuildPy(build_py):
    def run(self):
        super().run()
        destination = Path(self.build_lib) / 'fglib' / '_native'
        if destination.exists():
            shutil.rmtree(destination)
        prefix = os.environ.get('FG_UFTRACE_PREFIX')
        if prefix:
            native_tools().stage_payload(Path(prefix), destination / 'uftrace')
        desktop = os.environ.get('FG_DESKTOP_PACKAGE')
        if desktop:
            stage_desktop(Path(desktop), destination / 'kernelshark')


class NativeWheel(bdist_wheel):
    def get_tag(self):
        if os.environ.get('FG_DESKTOP_PACKAGE'):
            return 'py3', 'none', 'linux_x86_64'
        if os.environ.get('FG_UFTRACE_PREFIX'):
            return 'py3', 'none', 'linux_' + native_tools().host_architecture()
        return super().get_tag()


setup(distclass=NativeDistribution, cmdclass={'build_py': BuildPy, 'bdist_wheel': NativeWheel})
