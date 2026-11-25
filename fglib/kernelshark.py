"""On-demand preset metadata for the native Timeline, without rendering a report."""

import configparser
import contextlib
from functools import lru_cache
import json
import os
import re
import subprocess
import sys

from . import config
from .constants import PROJECT_DIR


class Metadata:
    def __init__(self, path, preset):
        from .cli import build_parser

        values, _ = config.load(path, preset) if os.path.isfile(path) else ({}, [])
        if preset and not os.path.isfile(path):
            raise config.ConfigError(f"config file '{path}' not found")
        parser = build_parser()
        self.environment = os.environ.copy()
        options = {'vmlinux', 'kernel-src', 'btf', 'no-btf', 'path-prefix', 'entry-offset'}
        for key, value in values.items():
            key = key.strip().lower().replace('_', '-')
            if key in config.ENV_KEYS:
                self.environment.setdefault(config.ENV_KEYS[key], value.strip())
        config.apply(parser, {key: value for key, value in values.items()
                              if key.strip().lower().replace('_', '-') in options}, path)
        self.settings = parser.parse_args([])
        self.database = None

    @lru_cache(maxsize=256)
    def lookup_source(self, site, entry=False):
        image = self.settings.vmlinux
        if not image or not os.path.isfile(image):
            return []
        command = [sys.executable, os.path.join(PROJECT_DIR, 'fastfaddr2line.py'), '--list']
        if entry:
            command += ['--entry-offset', str(self.settings.entry_offset)]
        for prefix in self.settings.path_prefix or ():
            command += ['--path-prefix', prefix]
        root = self.settings.kernel_src
        try:
            result = subprocess.run([*command, os.path.abspath(image), '--', site], capture_output=True,
                                    text=True, errors='replace', timeout=8, env=self.environment,
                                    cwd=root if root and os.path.isdir(root) else None)
        except (OSError, subprocess.TimeoutExpired):
            return []
        return [match.group(1) for line in result.stdout.splitlines()
                if (match := re.match(r'^(.+ at (?!\?\?:).+:\d+)(?: \(discriminator \d+\))?$', line.strip()))][:16]

    def inspect(self, request):
        name = request.get('function', '')
        result = {}
        if re.fullmatch(r'[a-zA-Z_.$][\w.$]*', name):
            result['source'] = self.lookup_source(name + '+0x0/0x1', True)
            if not self.settings.no_btf and (self.settings.vmlinux or self.settings.btf):
                from .btf import ReturnTypeLoader

                if self.database is None:
                    self.database = ReturnTypeLoader(self.settings.vmlinux, self.settings.btf).build()
                info, prototype, symbol, _ = self.database.display_prototype(name, None) or (None, None, None, None)
                if info:
                    result['prototype'] = info.prototype(prototype, symbol)
                    if symbol == name:
                        result['argument_names'] = self.database.argument_names(name, min(request.get('arguments', 0), 64))
        site = request.get('return_site', '')
        if re.fullmatch(r'[\w.$]+\+0x[\da-f]+/0x[\da-f]+', site):
            result['caller_source'] = self.lookup_source(site)
        return result


def serve(config_path, default_preset):
    output = sys.stdout
    active = None
    metadata = None
    with contextlib.redirect_stdout(sys.stderr):
        for line in sys.stdin:
            request_id = None
            try:
                request = json.loads(line)
                request_id = request['id']
                path = config_path()
                preset = default_preset() if request.get('preset') is None else request['preset'] or None
                if request['op'] == 'presets':
                    settings = configparser.ConfigParser(interpolation=None, inline_comment_prefixes=('#', ';'))
                    settings.read(path, encoding='utf-8')
                    result = {'presets': [section[7:] for section in settings.sections() if section.startswith('preset ')],
                              'default': preset}
                elif request['op'] == 'inspect':
                    key = path, os.stat(path).st_mtime_ns if os.path.isfile(path) else None, preset
                    if key != active:
                        Metadata.lookup_source.cache_clear()
                        metadata = Metadata(path, preset)
                        active = key
                    result = metadata.inspect(request)
                else:
                    raise ValueError('unknown request')
            except (config.ConfigError, configparser.Error, OSError, ValueError, TypeError, KeyError) as error:
                result = {'error': str(error)}
            print(json.dumps({'id': request_id, **result}), file=output, flush=True)
    return 0
