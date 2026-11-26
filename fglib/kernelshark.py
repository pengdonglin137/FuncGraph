"""On-demand preset metadata for the native Timeline, without rendering a report."""

import configparser
import contextlib
from functools import lru_cache
import io
import json
import os
import re
import sys
from threading import Lock, Timer
import time
from types import SimpleNamespace

from . import config
from .highlight import highlight_c_code
from .util import build_source_url, source_browser_url


SOURCE_CONTEXT_LINES = 12


def source_frames(output, base_url=None):
    frames = []
    for line in output.splitlines():
        code = re.fullmatch(r'(?:>(\d+)<| (\d+) )\t(.*)', line)
        if code:
            if frames and len(frames[-1]['code']) < SOURCE_CONTEXT_LINES * 2 + 1:
                number = int(code[1] or code[2])
                frames[-1]['code'].append([number, highlight_c_code(code[3][:2048].expandtabs(4))])
            continue
        location = re.fullmatch(r'(.+? at (?!\?\?:)(.+):(\d+))(?: \(discriminator \d+\))?', line.strip())
        if location:
            if len(frames) == 16:
                break
            path, number = location[2], int(location[3])
            frame = {'location': location[1], 'line': number, 'code': []}
            if base_url and number > 0 and not os.path.isabs(path) and '..' not in path.split('/'):
                frame['url'] = build_source_url(base_url, path, number)
            frames.append(frame)
    return frames


class Metadata:
    resolver_idle_seconds = 12

    def __init__(self, path, preset):
        from .cli import build_parser

        values, _ = config.load(path, preset) if os.path.isfile(path) else ({}, [])
        if preset and not os.path.isfile(path):
            raise config.ConfigError(f"config file '{path}' not found")
        parser = build_parser()
        self.environment = os.environ.copy()
        options = {'vmlinux', 'kernel-src', 'btf', 'no-btf', 'path-prefix', 'entry-offset',
                   'base-url', 'source-browser', 'source-browser-rev'}
        for key, value in values.items():
            key = key.strip().lower().replace('_', '-')
            if key in config.ENV_KEYS:
                self.environment.setdefault(config.ENV_KEYS[key], value.strip())
        config.apply(parser, {key: value for key, value in values.items()
                              if key.strip().lower().replace('_', '-') in options}, path)
        self.settings = parser.parse_args([])
        self.base_url = self.settings.base_url
        if self.base_url is None:
            self.base_url = source_browser_url(self.settings.source_browser or 'github', self.settings.source_browser_rev)
        self.database = None
        self.image = os.path.abspath(self.settings.vmlinux) if self.settings.vmlinux else None
        root = self.settings.kernel_src
        self.source_dir = os.path.abspath(root) if root and os.path.isdir(root) else None
        self.source_options = SimpleNamespace(basenames=False, path_prefix=self.settings.path_prefix,
                                              module_srcs=[], verbose=False)
        self.symbols = None
        self.resolver = None
        self.source_root = None
        self.source_error = ''
        self._resolver_lock = Lock()
        self._idle_timer = None
        self._last_query = 0.0

    def close(self):
        with self._resolver_lock:
            Metadata._lookup_source.cache_clear()
            self._close_resolver()

    def _close_resolver(self):
        if self._idle_timer is not None:
            self._idle_timer.cancel()
            self._idle_timer = None
        if self.resolver is not None:
            self.resolver.close()
            self.resolver = None

    def _expire_resolver(self, resolver):
        with self._resolver_lock:
            if resolver is not self.resolver:
                return
            remaining = self.resolver_idle_seconds - (time.monotonic() - self._last_query)
            if remaining <= 0:
                self._close_resolver()
            else:
                self._schedule_expiration(remaining)

    def _schedule_expiration(self, delay):
        self._idle_timer = Timer(delay, self._expire_resolver, (self.resolver,))
        self._idle_timer.daemon = True
        self._idle_timer.start()

    def lookup_source(self, site, entry=False):
        with self._resolver_lock:
            try:
                return self._lookup_source(site, entry)
            except TimeoutError:
                self.source_error = 'Source lookup timed out. Select the call again to retry.'
            except (EOFError, BrokenPipeError):
                self.source_error = 'The source resolver stopped. Select the call again to retry.'
            except (ImportError, OSError, ValueError):
                pass
            self._close_resolver()
            return []

    @lru_cache(maxsize=256)
    def _lookup_source(self, site, entry):
        if not self.image or not os.path.isfile(self.image):
            return []
        from elftools.common.exceptions import ELFError
        from fastfaddr2line import (Addr2Line, find_matching_symbol, format_locations,
                                    get_kernel_src_root, load_elf_data, print_source_code)

        if self.symbols is None:
            try:
                names, sections, _ = load_elf_data(self.image)
            except ELFError:
                return []
            self.symbols = names, sections
        name, _, suffix = site.partition('+')
        offset, length = suffix.split('/')
        match = find_matching_symbol(name, int(offset, 16), int(length, 16), *self.symbols,
                                     entry_offset=self.settings.entry_offset if entry else 0)
        if match is None:
            return []
        if self.resolver is None:
            self.resolver = Addr2Line(self.image, self.environment.get('CROSS_COMPILE', ''),
                                      env=self.environment, cwd=self.source_dir)
        if self.source_root is None:
            start_kernel = self.symbols[0].get('start_kernel')
            self.source_root = get_kernel_src_root(self.resolver, start_kernel[0].addr) if start_kernel else ''
        result = self.resolver.query(match[2])
        self._last_query = time.monotonic()
        if self._idle_timer is None:
            self._schedule_expiration(self.resolver_idle_seconds)
        lines = format_locations(result, self.source_root, self.source_options, self.source_dir)
        output = io.StringIO()
        print_source_code(lines, self.source_root, self.source_options, output=output, cwd=self.source_dir,
                          context_lines=SOURCE_CONTEXT_LINES)
        return source_frames(output.getvalue(), self.base_url)

    def inspect(self, request):
        name = request.get('function', '')
        self.source_error = ''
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
                    result['argument_names'] = self.database.argument_names(name, min(request.get('arguments', 0), 64))
                    argument_types = self.database.function_types(name) or {}
                    if 'argc' in argument_types:
                        result['argument_count'] = argument_types['argc']
        site = request.get('call_site', request.get('return_site', ''))
        if re.fullmatch(r'[\w.$]+\+0x[\da-f]+/0x[\da-f]+', site):
            result['caller_source'] = self.lookup_source(site)
        if self.source_error:
            result['error'] = self.source_error
        return result


def serve(config_path, default_preset):
    output = sys.stdout
    active = None
    metadata = None
    with contextlib.redirect_stdout(sys.stderr), contextlib.ExitStack() as session:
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
                              'default': preset, 'config_path': os.path.abspath(path)}
                elif request['op'] == 'inspect':
                    stamp = os.stat(path) if os.path.isfile(path) else None
                    key = path, preset, stamp and (stamp.st_dev, stamp.st_ino, stamp.st_mtime_ns, stamp.st_ctime_ns, stamp.st_size)
                    if key != active:
                        session.close()
                        metadata = active = None
                        metadata = Metadata(path, preset)
                        session.callback(metadata.close)
                        active = key
                    result = metadata.inspect(request)
                else:
                    raise ValueError('unknown request')
            except (config.ConfigError, configparser.Error, OSError, ValueError, TypeError, KeyError) as error:
                result = {'error': str(error)}
            print(json.dumps({'id': request_id, **result}), file=output, flush=True)
    return 0
