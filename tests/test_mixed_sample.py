"""Validate the published mixed sample and its no-debug-image fallback."""

from collections import Counter
import csv
from decimal import Decimal
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import threading
import unittest

import helpers
from fglib import timeline, uftrace, viewer
from test_capture_examples import shell_blocks
from test_timeline import invariant_errors
from test_uftrace_import import invoke


ROOT = Path(helpers.ROOT)
TRACE = ROOT / 'samples/sample_mixed.jsonl'
REPORT = ROOT / 'sample_mixed.html'
COUNTS = {'user': 25, 'kernel': 689}
PAGE_FILES = {'index.html', 'sample.html', 'sample.png', 'sample_text.png',
              'sample_mixed.html', 'sample_mixed.png', 'sample_compare.html', '.nojekyll'}


def generate(trace, report):
    result = invoke('--timeline', '--enable-fold', '--filter', '--highlight-code', '--user-src', ROOT / 'samples',
                    '--report-mode', 'single', '--output', report, trace)
    if result.returncode:
        raise AssertionError(result.stderr)


def assemble(destination, **environment):
    subprocess.run(['bash', str(ROOT / 'site/build.sh'), str(destination)],
                   cwd=destination.parent, check=True, capture_output=True, timeout=30,
                   env=dict(os.environ, **environment))


def stable_html(html):
    html = re.sub(r'^ +<div class="info-item"><div class="info-label">'
                  r'(?:Generated At|Parse Time|Vmlinux Time|Modules Time|Total Time|Ftrace File|Output|User Src):'
                  r'</div><div class="info-value">[^\n]*</div></div>\n', '', html, flags=re.M)
    return re.sub(r'("build_time"\s*:\s*)[0-9.eE+-]+', r'\g<1>0', html)


class MixedSampleTest(unittest.TestCase):
    def test_real_capture_and_no_debug_rebuild_preserve_recorded_model(self):
        with TRACE.open(encoding='utf-8') as source:
            metadata, records = uftrace.read_export(source)
        self.assertEqual(metadata['kernel_settings']['kernel_release'], '7.4.0-rc2')
        for space, count in COUNTS.items():
            for kind in ('entry', 'exit'):
                self.assertEqual(sum(record['space'] == space and record['type'] == kind for record in records), count)
        self.assertEqual({record['type'] for record in records}, {'entry', 'exit', 'event'})
        events = [record for record in records if record['type'] == 'event']
        self.assertEqual(len(events), 74)
        self.assertEqual(Counter((record['space'], record['name']) for record in events), {
            ('user', 'callsite'): 25, ('kernel', 'sched:sched_switch'): 14,
            ('kernel', 'sched:sched_waking'): 28, ('kernel', 'sched:sched_wakeup'): 7})
        sendto = next(record for record in records if record['name'] == '__x64_sys_sendto' and record['type'] == 'entry')
        self.assertTrue(sendto['args'])
        self.assertIn('retaddr', sendto)
        self.assertIn('0xfffffffffffffff5', [record.get('retval') for record in records
                                             if record['name'] == '__x64_sys_recvfrom'])
        dispatch = next(record for record in records if record['name'] == 'dispatch_datagram' and record['type'] == 'entry')
        self.assertEqual(dispatch['user_args'][2], '512')
        self.assertIn('payload_hex', dispatch)
        self.assertEqual([record['user_retval'] for record in records
                          if record['name'] == 'receive_frame' and record['type'] == 'exit'], ['512', '-1'])

        html = REPORT.read_text(encoding='utf-8')
        data = helpers.json_script(html, 'tlData')
        self.assertEqual(data['n'], sum(COUNTS.values()))
        self.assertEqual(invariant_errors(data), [])
        self.assertTrue(data['uftrace']['aligned'])
        self.assertEqual(data['uftrace']['spaces'], ['kernel', 'user'])
        for stat in ('lost', 'truncated', 'orphans', 'detached_kernel_roots'):
            self.assertEqual(data['stats'][stat], 0, stat)
        cols = data['cols']
        names = [data['strings'][index] for index in cols['name']]
        kernel_flags = [flags for flags in cols['flags'] if not flags & timeline.F_USER]
        self.assertEqual(sum(bool(flags & timeline.F_IRQOFF) for flags in kernel_flags), 51)
        self.assertEqual(sum(bool(flags & timeline.F_BHOFF) for flags in kernel_flags), 51)
        self.assertEqual(sum(flags & timeline.F_CTX_MASK == timeline.CTX_HARDIRQ for flags in kernel_flags), 0)
        self.assertEqual(sum(flags & timeline.F_CTX_MASK == timeline.CTX_SOFTIRQ for flags in kernel_flags), 45)
        self.assertTrue(all(flags & timeline.F_HAS_LAT for flags in kernel_flags))
        self.assertFalse(any(flags & timeline.F_HAS_LAT for flags in cols['flags'] if flags & timeline.F_USER))
        boundaries = [index for index, flags in enumerate(cols['flags']) if flags & timeline.F_BOUNDARY]
        self.assertEqual([(names[cols['parent'][index]], names[index]) for index in boundaries], [
            ('read', '__x64_sys_read'), ('write', '__x64_sys_write'), ('sendto', '__x64_sys_sendto'),
            ('recvfrom', '__x64_sys_recvfrom'), ('recvfrom', '__x64_sys_recvfrom')])
        index = names.index('loopback_xmit')
        ancestry = []
        while index >= 0:
            ancestry.append(names[index])
            index = cols['parent'][index]
        self.assertEqual(ancestry[-7:], ['__x64_sys_sendto', 'sendto', 'dispatch_datagram', 'send_frame',
                                         'exchange_loopback', 'run_round', 'main'])
        detail = data['uftrace']['user_details'][str(cols['line'][names.index('dispatch_datagram')])]
        self.assertEqual(detail['address'], dispatch['address'])
        self.assertEqual(detail['arg_names'], ['fd', 'buffer', 'length', 'peer', 'peer_size'])
        self.assertEqual(detail['args'], ', '.join(f'{name}={value}'
                                                 for name, value in zip(dispatch['user_arg_names'], dispatch['user_args'])))
        self.assertEqual(detail['retval'], '512')
        self.assertGreater(data['btf'], 0)
        self.assertEqual(len(data['chains']), 1)
        self.assertEqual(data['chains'][0][2], -11)
        self.assertTrue(data['chains'][0][3])
        self.assertEqual(len(re.findall(r'<div class="line-container [^>]+data-boundary="user-kernel"', html)), 5)
        with tempfile.TemporaryDirectory() as directory:
            rebuilt = Path(directory) / REPORT.name
            generate(TRACE, rebuilt)
            rebuilt_html = rebuilt.read_text(encoding='utf-8')
            rebuilt_data = helpers.json_script(rebuilt_html, 'tlData')
            self.assertTrue(data['btf_detail']['functions'])
            self.assertNotIn('btf_detail', rebuilt_data)
            for key in data.keys() - {'btf', 'btf_detail', 'cols', 'errs', 'chains', 'errnames', 'sources', 'stats', 'inline', 'uftrace'}:
                self.assertEqual(data[key], rebuilt_data[key], key)
            self.assertTrue(data['uftrace']['kernel_arg_names'])
            self.assertTrue(data['uftrace']['kernel_types'])
            self.assertNotIn('kernel_arg_names', rebuilt_data['uftrace'])
            self.assertNotIn('kernel_types', rebuilt_data['uftrace'])
            expected_uftrace = {key: value for key, value in data['uftrace'].items()
                               if key not in ('kernel_arg_names', 'kernel_types')}
            expected_details = {}
            for line, detail in data['uftrace']['user_details'].items():
                expected_detail = dict(detail)
                values = detail.get('args', '').split(', ')
                if 'args' in detail and not detail.get('arg_names') and all(uftrace.SCALAR.fullmatch(value) for value in values):
                    expected_detail['args'] = ', '.join(f'slot{position + 1}={value}' for position, value in enumerate(values))
                expected_details[line] = expected_detail
            expected_uftrace['user_details'] = expected_details
            self.assertEqual(expected_uftrace, rebuilt_data['uftrace'])
            for key in cols:
                if key == 'flags':
                    self.assertEqual([flags & ~timeline.F_NULL_RET for flags in cols[key]], rebuilt_data['cols'][key])
                else:
                    self.assertEqual(cols[key], rebuilt_data['cols'][key], key)
            for key in data['stats'].keys() - {'build_time'}:
                self.assertEqual(data['stats'][key], rebuilt_data['stats'][key], key)
            for key in ('user_lines', 'user_positions', 'user_callsites'):
                self.assertEqual(data['sources'][key], rebuilt_data['sources'][key])
            self.assertEqual(rebuilt_data['sources']['functions'], {})
            original_lines, rebuilt_lines = (helpers.json_script(content, 'fgSrcLines')
                                             for content in (html, rebuilt_html))
            for line in data['sources']['user_lines']:
                self.assertEqual(line in original_lines, line in rebuilt_lines)
                if line not in original_lines:
                    continue
                original_source = helpers.json_script(html, 'fgSrc')[original_lines[line]]
                rebuilt_source = helpers.json_script(rebuilt_html, 'fgSrc')[rebuilt_lines[line]]
                self.assertEqual(original_source, rebuilt_source)
            generate(TRACE, rebuilt)
            self.assertEqual(stable_html(rebuilt_html), stable_html(rebuilt.read_text(encoding='utf-8')))

    def test_published_kernel_entries_have_pinned_links_and_embedded_excerpts(self):
        html = REPORT.read_text(encoding='utf-8')
        data, pool, source_lines = (helpers.json_script(html, key) for key in ('tlData', 'fgSrc', 'fgSrcLines'))
        functions, cols = data['sources']['functions'], data['cols']
        self.assertEqual(len(functions), 306)
        self.assertEqual(len(data['sources']['callers']), 465)
        self.assertTrue(all(data['sources']['callers'].values()))
        self.assertEqual(len(data['inline']), 282)
        self.assertEqual(len(data['uftrace']['kernel_details']), COUNTS['kernel'])
        for index, flags in enumerate(cols['flags']):
            if flags & timeline.F_USER:
                continue
            position = functions[f'{cols["name"][index]}:-1']
            self.assertTrue(position[0] and position[1] > 0)
            self.assertEqual(position[2], f'https://github.com/torvalds/linux/blob/v7.4-rc2/{position[0]}#L{position[1]}')
            excerpt = pool[source_lines[str(cols['line'][index])]]
            self.assertNotIn('kernel function entry', excerpt)
            self.assertIn('source-line current-line', excerpt)
            chain = data['sources']['callers'][str(cols['caller'][index])]
            self.assertTrue(chain)
            self.assertTrue(all(frame[3] in excerpt for frame in chain))
            symbol = data['uftrace']['caller_symbols'][str(cols['caller'][index])]
            raw = data['uftrace']['kernel_details'][str(cols['line'][index])]['retaddr']
            self.assertEqual(int(symbol['address'], 16) + symbol['offset'], int(raw, 16))
        self.assertTrue(all(not position[2] for position in data['sources']['user_positions']))

    def test_published_argument_names_and_user_sites_match_original_records(self):
        with TRACE.open(encoding='utf-8') as source:
            _, records = uftrace.read_export(source)
        html = REPORT.read_text(encoding='utf-8')
        data, pool, source_lines = (helpers.json_script(html, key) for key in ('tlData', 'fgSrc', 'fgSrcLines'))
        cols, sources = data['cols'], data['sources']
        names = [data['strings'][index] for index in cols['name']]
        index = names.index('__sys_sendto')
        self.assertEqual(data['uftrace']['kernel_arg_names'][str(cols['name'][index])],
                         ['fd', 'buff', 'len', 'flags', 'addr', 'addr_len'])
        self.assertEqual(len(data['uftrace']['kernel_arg_names']), 283)
        signature = data['uftrace']['kernel_types'][str(cols['name'][index])]
        self.assertEqual(signature['argc'], 6)
        self.assertEqual(signature['args'], [['sint', 32], ['ptr', 64], ['uint', 64],
                                            ['uint', 32], ['ptr', 64], ['sint', 32]])
        entries = {line: record for line, record in enumerate(records, 3) if record['type'] == 'entry'}
        raw = entries[cols['line'][index]]['args']
        self.assertEqual(data['strings'][cols['args'][index]], ', '.join(raw))
        self.assertEqual(raw[2], '0x200')
        for name, parameters in (('__napi_poll.constprop.0', ['n', 'repoll']),
                                 ('__netif_receive_skb_core.constprop.0', ['pskb', 'pfmemalloc', 'ppt_prev']),
                                 ('selinux_parse_skb.constprop.0', ['skb', 'ad', '_addrp', 'src', 'proto'])):
            clone = names.index(name)
            symbol = str(cols['name'][clone])
            self.assertEqual(data['uftrace']['kernel_arg_names'][symbol], parameters)
            self.assertEqual(data['uftrace']['kernel_types'][symbol]['argc'], len(parameters))
            self.assertNotIn('ret', data['uftrace']['kernel_types'][symbol])
            self.assertEqual(data['strings'][cols['args'][clone]], ', '.join(entries[cols['line'][clone]]['args']))
        for name in ('inet_addr_hash.isra.0', 'validate_xmit_skb.constprop.0'):
            self.assertNotIn(str(cols['name'][names.index(name)]), data['uftrace']['kernel_types'])
        expected_counts = {'main': 2, 'run_round': 4, 'transfer_file': 4, 'read_block': 3,
                           'write_block': 3, 'exchange_loopback': 4, 'send_frame': 4,
                           'dispatch_datagram': 5, 'receive_frame': 4}
        for record in entries.values():
            if record['space'] == 'user' and record['name'] in expected_counts:
                self.assertEqual(len(record['user_args']), expected_counts[record['name']], record['name'])
                self.assertIn('payload_hex', record)
        self.assertEqual(sum('args' in detail for detail in data['uftrace']['user_details'].values()), 19)
        self.assertEqual(sum(bool(detail.get('arg_names')) for detail in data['uftrace']['user_details'].values()), 19)
        self.assertEqual(sum('retval' in detail for detail in data['uftrace']['user_details'].values()), 19)
        sites = {(record['tid'], record['time_ns'] + 1): record for record in records
                 if record['type'] == 'event' and record['space'] == 'user' and record['name'] == 'callsite'}
        self.assertEqual(len(sources['user_callsites']), len(sites))
        for line, record in entries.items():
            if record['space'] != 'user':
                continue
            detail = data['uftrace']['user_details'][str(line)]
            event = sites.get((record['tid'], record['time_ns']))
            if event is None:
                self.assertNotIn('callsite', detail)
                continue
            site = event['user_callsite']
            self.assertIn('symbol', site)
            self.assertEqual(int(site['symbol']['address'], 16) + site['symbol']['offset'], int(site['retaddr'], 16) - 1)
            self.assertLess(site['symbol']['offset'], site['symbol']['size'])
            self.assertEqual(detail['callsite'], {key: value for key, value in site.items() if key != 'source'})
            self.assertEqual(int.from_bytes(bytes.fromhex(event['payload_hex']), 'little'), int(site['retaddr'], 16))
            position = sources['user_positions'][sources['user_callsites'][str(line)]]
            self.assertEqual(position, [site['source']['file'], site['source']['line'], ''])
            if 'source' in record:
                entry_position = sources['user_positions'][sources['user_lines'][str(line)]]
                self.assertEqual(entry_position, [record['source']['file'], record['source']['line'], ''])
        receives = [str(cols['line'][index]) for index, name in enumerate(names) if name == 'receive_frame']
        self.assertEqual([sources['user_positions'][sources['user_callsites'][line]][1] for line in receives], [47, 49])
        self.assertEqual([sources['user_positions'][sources['user_lines'][line]][1] for line in receives], [36, 36])
        for line, number in zip(receives, (47, 49)):
            excerpt = pool[source_lines[line]]
            self.assertIn(f'demo_mixed.c:{number} · user call site (recorded return address - 1)', excerpt)
            self.assertNotIn('function entry (not call site)', excerpt)

    def test_open_has_named_string_arguments_and_real_bounded_call_sites(self):
        with TRACE.open(encoding='utf-8') as source:
            _, records = uftrace.read_export(source)
        data = helpers.json_script(REPORT.read_text(encoding='utf-8'), 'tlData')
        opens = [(line, record) for line, record in enumerate(records, 3)
                 if record['type'] == 'entry' and record['space'] == 'user' and record['name'] == 'open']
        self.assertEqual(len(opens), 2)
        for (line, record), filename, flags, offset in zip(opens, ('input.bin', 'output.bin'), ('0', '1'), (0x73, 0x8c)):
            detail = data['uftrace']['user_details'][str(line)]
            self.assertEqual(record['user_arg_names'], ['pathname', 'flags'])
            self.assertEqual(record['user_arg_name_sources'], ['prototype', 'prototype'])
            self.assertEqual(record['user_args'], [f'"/tmp/funcgraph-btf-values.OBCDn1/{filename}"', flags])
            self.assertEqual(detail['args'], f'pathname={record["user_args"][0]}, flags={flags}')
            self.assertEqual(detail['arg_names'], record['user_arg_names'])
            self.assertEqual(detail['arg_name_sources'], record['user_arg_name_sources'])
            self.assertEqual(detail['callsite']['name'], 'main')
            self.assertEqual(detail['callsite']['symbol'], {'address': '0x55d10752f616', 'offset': offset, 'size': 0x196})
            index = data['cols']['line'].index(line)
            self.assertEqual(data['strings'][data['cols']['args'][index]], record['payload_hex'])

    def test_pages_stage_preserves_source_enriched_examples_and_generates_comparison(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / 'pages output'
            assemble(output, PYTHONHASHSEED='11', TZ='UTC')
            self.assertEqual({path.name for path in output.iterdir()}, PAGE_FILES)
            for name in PAGE_FILES - {'.nojekyll', 'sample_compare.html'}:
                source = ROOT / ({'index.html': 'site/index.html', 'sample_text.png': 'samples/sample_text.png'}
                                 .get(name, name))
                self.assertTrue((output / name).read_bytes() == source.read_bytes(), name)

            second = Path(directory) / 'another build'
            second.mkdir()
            assemble(second / 'site', PYTHONHASHSEED='29', TZ='Pacific/Honolulu')
            sample = output / 'sample_compare.html'
            self.assertTrue(sample.read_bytes() == (second / 'site/sample_compare.html').read_bytes())
            staged = sample.read_text(encoding='utf-8')
            self.assertNotIn('class="info-label">Hostname:', staged)
            self.assertNotIn('class="info-label">Generated At:', staged)
            self.assertNotIn(str(ROOT), staged)

            replay = Path(directory) / 'compare-replay.html'
            result = invoke('--compare', ROOT / 'samples/sample_io.txt',
                            '--output', replay, ROOT / 'samples/sample_io_slow.txt')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            model = helpers.json_script(staged, 'cmpData')
            self.assertEqual(model['names'], ['sample_io.txt', 'sample_io_slow.txt'])
            self.assertEqual(model, helpers.json_script(replay.read_text(encoding='utf-8'), 'cmpData'))


class QuietHandler(SimpleHTTPRequestHandler):
    def log_message(self, *_args):
        pass


class MixedSampleBrowserTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            from playwright.sync_api import sync_playwright
            playwright = sync_playwright().start()
            cls.addClassCleanup(playwright.stop)
            cls.browser = playwright.chromium.launch()
            cls.addClassCleanup(cls.browser.close)
        except Exception as error:
            if os.environ.get('FG_SAMPLE_BROWSER_REQUIRED') == '1':
                raise
            raise unittest.SkipTest(str(error)) from error

    def open_page(self, url, dpr=1):
        page = self.browser.new_page(viewport={'width': 1600, 'height': 900}, device_scale_factor=dpr,
                                     locale='en-US', color_scheme='light')
        page.set_default_timeout(5000)
        self.addCleanup(page.close)
        errors, requests = [], []
        page.on('pageerror', lambda error: errors.append(str(error)))
        page.on('request', lambda request: requests.append(request.url))
        page.goto(url)
        return page, errors, requests

    def test_range_walkthrough_finds_an_invocation_without_knowing_its_name(self):
        page, errors, _requests = self.open_page((ROOT / 'sample.html').as_uri())
        for label in ('Timeline', 'Tools', 'Select range'):
            page.get_by_role('button', name=label, exact=True).click()
        picker = page.get_by_role('group', name='Select range', exact=True)
        self.assertEqual(picker.get_by_role('combobox', name='Range scope').input_value(), 'all')
        canvas = page.locator('.tl-canvas')
        width = canvas.bounding_box()['width']
        for fraction in (.1, .9):
            canvas.click(position={'x': width * fraction, 'y': 16})
        detail = page.locator('.tl-detail')
        table = detail.locator('.tl-range-table')
        table.wait_for(state='visible')
        self.assertIn('all tracks', detail.locator('.tl-range-head').inner_text())
        rows = table.locator('tbody tr')
        by_max = table.get_by_role('button', name='max', exact=True)
        by_max.click()
        self.assertEqual(rows.first.get_by_role('cell').all_text_contents()[:5],
                         ['__x64_sys_sendto', '1', '877 ns', '73.43 us', '73.43 us'])
        table.get_by_role('button', name='self', exact=True).click()
        self.assertEqual(rows.first.get_by_role('cell').first.text_content(), 'ip_rcv_finish')
        by_max.click()
        rows.first.click()
        search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
        self.assertEqual(search.input_value(), '^__x64_sys_sendto$')
        self.assertTrue(table.is_visible())
        search.press('Enter')
        self.assertEqual(page.locator('#tlSearchStatus').text_content(), '1 / 1 calls')
        self.assertIn('interrupts / softirq 32.07 us', detail.locator('.an-bd-legend').inner_text())
        self.assertEqual(errors, [])

    def test_partial_range_walkthrough_counts_starts_but_estimates_overlap(self):
        page, errors, _requests = self.open_page((ROOT / 'sample.html').as_uri())
        for label in ('Timeline', 'Tools', 'Go to…'):
            page.get_by_role('button', name=label, exact=True).click()
        position = page.get_by_role('dialog', name='Go to time')
        self.assertEqual(position.get_by_label('Coordinate basis').input_value(), 'offset')
        position.get_by_label('Start / center').fill('830 us')
        position.get_by_label('End (optional)').fill('870 us')
        position.get_by_role('button', name='Go', exact=True).click()
        position.wait_for(state='hidden')
        detail = page.locator('.tl-detail')
        table = detail.locator('.tl-range-table')
        self.assertFalse(table.is_visible())

        for label in ('Tools', 'Select range'):
            page.get_by_role('button', name=label, exact=True).click()
        picker = page.get_by_role('group', name='Select range', exact=True)
        self.assertEqual(picker.get_by_role('combobox', name='Range scope').input_value(), 'all')
        canvas = page.locator('.tl-canvas')
        width = canvas.bounding_box()['width']
        for fraction in (.25, .75):
            canvas.click(position={'x': width * fraction, 'y': 16})
        table.get_by_role('button', name='max', exact=True).click()
        first_row = table.locator('tbody tr').first
        self.assertEqual(first_row.get_by_role('cell').all_text_contents()[:3],
                         ['__x64_sys_sendto', '0', '239 ns'])
        self.assertEqual(first_row.get_by_role('cell').nth(4).text_content(), '73.43 us')

        def exported_sendto():
            with page.expect_download() as downloaded:
                detail.get_by_role('button', name='Export CSV', exact=True).click()
            with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                return next(row for row in csv.DictReader(exported) if row['function'] == '__x64_sys_sendto')

        row = exported_sendto()
        self.assertEqual((row['function'], row['calls'], row['max_call_ns'], row['duration_basis']),
                         ('__x64_sys_sendto', '0', '73434', 'measured'))
        self.assertEqual((row['scope'], row['filter'], row['time_mode']), ('all tracks', '', 'abs'))
        start, end = (float(row[f'range_{edge}_ns']) for edge in ('start', 'end'))
        self.assertAlmostEqual(start, 840_000, delta=50)
        self.assertAlmostEqual(end, 860_000, delta=50)
        self.assertAlmostEqual(float(row['inclusive_estimate_ns']), end - start)
        self.assertAlmostEqual(float(row['self_estimate_ns']), 877 * (end - start) / 73_434)

        saved = self.open_saved_views(page)
        view_name = 'Sendto range'
        saved.get_by_role('textbox', name='Name', exact=True).fill(view_name)
        saved.get_by_role('button', name='Save current view', exact=True).click()
        saved.get_by_role('button', name=view_name, exact=True).wait_for(state='visible')
        page.keyboard.press('Escape')
        saved.wait_for(state='hidden')
        for label in ('Tools', 'Go to…'):
            page.get_by_role('button', name=label, exact=True).click()
        self.assertEqual(position.get_by_label('Coordinate basis').input_value(), 'offset')
        position.get_by_label('Start / center').fill(f'{round(start)} ns')
        position.get_by_label('End (optional)').fill(f'{round(end)} ns')
        position.get_by_role('button', name='Go', exact=True).click()
        position.wait_for(state='hidden')
        self.assertEqual(page.evaluate("fgView('timeline').probe().view()"), [round(start), round(end)])
        self.assertEqual(exported_sendto(), row)

        detail.locator('.tl-range-head button.tl-close').click()
        table.wait_for(state='hidden')
        saved = self.open_saved_views(page)
        saved.get_by_role('button', name=view_name, exact=True).click()
        table.wait_for(state='visible')
        self.assertEqual(exported_sendto(), row)
        self.assertEqual(errors, [])

    def test_timing_walkthrough_selects_kernel_call_and_jumps_to_record(self):
        page, errors, _requests = self.open_page((ROOT / 'sample.html').as_uri())
        page.get_by_role('button', name='Timeline', exact=True).click()
        search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
        search.fill('^__x64_sys_sendto$')
        search.press('Enter')
        detail = page.locator('.tl-detail').filter(has_text='__x64_sys_sendto')
        detail.locator('.an-bd-legend').wait_for(state='visible')
        self.assertEqual(page.locator('#tlSearchStatus').text_content(), '1 / 1 calls')
        heading = detail.locator('.tl-sec', has_text='Where the time went')
        self.assertEqual(heading.text_content(), 'Where the time went (73.43 us measured)')
        breakdown = ' '.join(detail.locator('.an-bd-legend').inner_text().split())
        self.assertIn('own code 877 ns', breakdown)
        self.assertIn('traced callees 40.49 us', breakdown)
        self.assertIn('interrupts / softirq 32.07 us 44%', breakdown)
        detail.get_by_role('button', name='line 644', exact=True).click()
        return_row = page.locator('#L644')
        return_row.wait_for(state='visible')
        self.assertIn('__x64_sys_sendto', return_row.inner_text())
        self.assertIn('512', return_row.inner_text())
        self.assertIn('218.283057', return_row.inner_text())

        for label in ('Timeline', 'Tools', 'Go to…'):
            page.get_by_role('button', name=label, exact=True).click()
        dialog = page.get_by_role('dialog', name='Go to time')
        dialog.get_by_label('Coordinate basis').select_option(label='Recorded timestamp')
        start = dialog.get_by_label('Start / center')
        end = dialog.get_by_label('End (optional)')
        start.fill('218.282980')
        end.fill('218.283058')
        dialog.get_by_role('button', name='Go', exact=True).click()
        dialog.wait_for(state='hidden')
        self.assertEqual(page.evaluate("fgView('timeline').probe().view()"), [815000, 893000])
        self.assertTrue(heading.is_visible())

        for label in ('Tools', 'Go to…'):
            page.get_by_role('button', name=label, exact=True).click()
        self.assertEqual(dialog.get_by_label('Coordinate basis').input_value(), 'offset')
        start.fill('815 us')
        end.fill('893 us')
        dialog.get_by_role('button', name='Go', exact=True).click()
        dialog.wait_for(state='hidden')
        self.assertEqual(page.evaluate("fgView('timeline').probe().view()"), [815000, 893000])
        self.assertTrue(heading.is_visible())
        self.assertEqual(errors, [])

    def test_overhead_walkthrough_changes_estimates_not_the_recorded_evidence(self):
        page, errors, _requests = self.open_page((ROOT / 'sample.html').as_uri())
        page.get_by_role('button', name='Timeline', exact=True).click()
        search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
        search.fill('^__x64_sys_sendto$')
        search.press('Enter')
        detail = page.locator('.tl-detail').filter(has_text='__x64_sys_sendto')
        legend = detail.locator('.an-bd-legend')
        legend.wait_for(state='visible')
        heading = detail.locator('.tl-sec', has_text='Where the time went')
        breakdown = legend.inner_text()
        self.assertIn('21.24 us is tracing overhead', breakdown)
        viewport = page.evaluate("fgView('timeline').probe().view()")
        timings = detail.locator('.tl-kv')
        self.assertEqual(timings.inner_text().splitlines()[:4], ['duration', '73.43 us', 'self', '877 ns (1.2%)'])

        page.get_by_role('button', name='Tools', exact=True).click()
        display = page.get_by_role('group', name='Timeline display')
        display.get_by_role('button', name='Overhead: measured', exact=True).click()
        self.assertEqual(page.locator('[data-act=adj]').text_content(), 'Overhead: subtracted')
        self.assertEqual(timings.inner_text().splitlines()[:4], ['duration', '36.89 us', 'self', '734 ns (2.0%)'])
        self.assertEqual(heading.text_content(), 'Where the time went (73.43 us measured)')
        self.assertEqual(legend.inner_text(), breakdown)
        self.assertEqual(page.evaluate("fgView('timeline').probe().view()"), viewport)

        detail.get_by_role('button', name='line 644', exact=True).click()
        recorded = page.locator('#L644').inner_text()
        for token in ('218.283057', '73.434 us', '__x64_sys_sendto ret=512'):
            self.assertIn(token, recorded)
        self.assertEqual(errors, [])

    def test_scope_walkthrough_searches_filters_and_restores_calls(self):
        page, errors, _requests = self.open_page((ROOT / 'sample.html').as_uri())
        timeline = page.get_by_role('button', name='Timeline', exact=True)
        text = page.get_by_role('button', name='Text', exact=True)
        timeline.click()
        search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
        search.fill('^__x64_sys_recvfrom$')
        search.press('Enter')
        status = page.locator('#tlSearchStatus')
        self.assertEqual(status.text_content(), '1 / 2 calls')
        header = page.locator('.header-calls')
        self.assertEqual(header.text_content(), '485 recorded calls')

        tools = page.get_by_role('button', name='Tools')
        group = page.get_by_role('group', name='Filter calls', exact=True)
        udp_rows = page.locator('#content [data-func="udp_recvmsg"]:visible')
        for field, count, children in (('func', 2, 0), ('graph', 58, 4)):
            with self.subTest(field=field):
                if tools.get_attribute('aria-expanded') != 'true':
                    tools.click()
                group.get_by_role('textbox').fill(f'{field}:^__x64_sys_recvfrom$')
                group.get_by_role('button', name='Apply', exact=True).click()
                self.assertEqual(page.locator('#tlFilterCount').text_content(), f'{count} of 485 calls')
                text.click()
                self.assertEqual(page.locator('#content [data-func="__x64_sys_recvfrom"]:visible').count(), 4)
                self.assertEqual(udp_rows.count(), children)
                timeline.click()

        search.fill('^__x64_sys_sendto$')
        search.press('Enter')
        self.assertEqual(status.text_content(), '0 calls')
        if tools.get_attribute('aria-expanded') != 'true':
            tools.click()
        group.get_by_role('button', name='Clear', exact=True).click()
        self.assertEqual(status.text_content(), '1 calls')
        self.assertEqual(header.text_content(), '485 recorded calls')

        search.fill('^inet_addr_hash$')
        search.press('Enter')
        self.assertEqual(status.text_content(), '0 calls')
        search.fill('inet_addr_hash')
        search.press('Enter')
        self.assertEqual(status.text_content(), '1 / 1 calls')
        names = page.locator('[data-context-list=stack] .tl-code-symbol').all_text_contents()
        self.assertIn('inet_addr_hash', names)
        page.get_by_role('button', name='Selected call actions', exact=True).click()
        page.get_by_role('menuitem', name='Show recorded symbol', exact=True).click()
        symbol = page.get_by_role('region', name='Recorded symbol', exact=True)
        self.assertEqual(symbol.locator('code').text_content(), 'inet_addr_hash.isra.0')
        symbol.get_by_role('button', name='Hide symbol', exact=True).click()
        search.fill(r'^inet_addr_hash\.isra\.0$')
        search.press('Enter')
        self.assertEqual(status.text_content(), '1 / 1 calls')
        self.assertEqual(errors, [])

    def test_wakeup_filter_uses_recorded_event_name_and_pid_column(self):
        page, errors, _requests = self.open_page(REPORT.as_uri())
        self.assertTrue(page.get_by_role('button', name='Events: shown', exact=True).is_visible())
        filter_box = page.locator('#filterBox')
        field = filter_box.get_by_role('textbox', name='Filter trace lines', exact=True)
        if not field.is_visible():
            page.get_by_role('button', name='Filter', exact=True).click()
        wakeup = 'event:="sched:sched_wakeup"'
        field.fill(wakeup)
        apply = filter_box.get_by_role('button', name='Apply', exact=True)
        apply.click()
        self.assertEqual(page.locator('#content .line-container:visible').count(), 7)
        raw = page.locator('#L23').inner_text()
        self.assertRegex(raw, r'\|\s*9416\s*\|')
        self.assertIn('pid=9405', raw)
        self.assertFalse(page.locator('#L22').is_visible())
        field.fill(wakeup + ' AND pid:="9405"')
        apply.click()
        self.assertEqual(page.locator('#content .line-container:visible').count(), 0)
        filter_box.get_by_role('button', name='Clear', exact=True).click()
        for line in (22, 23, 24):
            self.assertTrue(page.locator(f'#L{line}').is_visible())
        self.assertEqual(errors, [])

    def test_shared_filter_walkthrough_keeps_both_calls_and_scheduler_events(self):
        page, errors, _requests = self.open_page(REPORT.as_uri())
        page.get_by_role('button', name='Events: shown', exact=True).wait_for()
        filter_box = page.locator('#filterBox')
        field = filter_box.get_by_role('textbox', name='Filter trace lines', exact=True)
        if not field.is_visible():
            page.get_by_role('button', name='Filter', exact=True).click()
        call = 'func:^__x64_sys_recvfrom$'
        switch = 'event:="sched:sched_switch"'
        either = f'{call} OR {switch}'
        apply = filter_box.get_by_role('button', name='Apply', exact=True)
        rows = page.locator('#content .line-container:visible')
        field.fill(f'{call} AND {switch}')
        apply.click()
        self.assertEqual(rows.count(), 0)

        field.fill(either)
        apply.click()
        self.assertEqual(rows.count(), 18)
        calls = page.locator('#content .line-container[data-func="__x64_sys_recvfrom"]:visible')
        switches = page.locator('#content .line-container[data-event="sched:sched_switch"]:visible')
        self.assertEqual(calls.evaluate_all('rows => rows.map(row => row.id)'), ['L1358', 'L1435', 'L1442', 'L1475'])
        self.assertEqual(calls.evaluate_all('rows => rows.map(row => row.dataset.cpu)'), ['4'] * 4)
        self.assertEqual(switches.count(), 14)

        field.fill(f'({either}) AND cpu:="7"')
        apply.click()
        self.assertEqual(calls.count(), 0)
        self.assertEqual(rows.count(), 8)
        self.assertEqual(switches.evaluate_all('rows => rows.map(row => row.dataset.cpu)'), ['7'] * 8)

        field.fill(either)
        apply.click()
        page.get_by_role('button', name='Timeline', exact=True).click()
        search = page.locator('.tl-search')
        search.fill('^__x64_sys_recvfrom$')
        search.press('Enter')
        page.get_by_text('1 / 2 calls', exact=True).wait_for()
        self.assertEqual(errors, [])

    def test_missing_event_walkthrough_checks_inventory_before_regenerating(self):
        page, errors, _requests = self.open_page(REPORT.as_uri())
        visible_switches = page.locator('#content .line-container:visible').filter(has_text='sched_switch:')
        visible_switches.first.wait_for(state='visible')
        count = visible_switches.count()
        self.assertEqual(count, 14)
        page.get_by_role('button', name='Events: shown', exact=True).click()
        self.assertEqual(visible_switches.count(), 0)
        page.get_by_role('button', name='Event type', exact=True).click()
        picker = page.get_by_role('dialog', name='Filter by event type', exact=True)
        row = picker.locator('label').filter(has_text='sched:sched_switch')
        self.assertEqual(row.inner_text().split(), ['sched:sched_switch', str(count)])
        picker.get_by_role('button', name='Cancel', exact=True).click()
        page.get_by_role('button', name='Events: hidden', exact=True).click()
        visible_switches.first.wait_for(state='visible')
        self.assertEqual(visible_switches.count(), count)
        self.assertEqual(errors, [])

    def test_return_walkthrough_distinguishes_syscall_error_from_caller_outcome(self):
        page, errors, _requests = self.open_page(REPORT.as_uri())
        for label in ('Timeline', 'Tools'):
            page.get_by_role('button', name=label, exact=True).click()
        analysis = page.get_by_role('group', name='Timeline analysis', exact=True)
        analysis.get_by_role('button', name='Errors', exact=True).click()
        detail = page.locator('.tl-detail')
        group = detail.get_by_role('row').filter(has_text='udp_recvmsg')
        group.wait_for(state='visible')
        self.assertEqual(group.get_by_role('cell').all_text_contents()[:8],
                         ['recvfrom', 'udp_recvmsg', '-11 EAGAIN', '1', '1', '0', '0', '1'])
        group.click()
        self.assertIn('1 / 1', group.inner_text())

        search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
        search.fill('^__x64_sys_recvfrom$')
        search.press('Enter')
        self.assertIn('512', detail.locator('.k:has-text("return (BTF)") + .v').inner_text())
        search.press('Enter')
        self.assertIn('-11 EAGAIN', detail.locator('.k:has-text("return (BTF)") + .v').inner_text())
        chain = detail.locator('[data-context-list=error]')
        self.assertIn('5 recorded frames', chain.text_content())
        self.assertIn('udp_recvmsg', chain.inner_text())
        detail.get_by_role('button', name='line 1475', exact=True).click()
        original_return = page.locator('#L1475').inner_text()
        self.assertIn('__x64_sys_recvfrom', original_return)
        self.assertIn('return -11', original_return)

        page.get_by_role('button', name='Timeline', exact=True).click()
        search.fill('^receive_frame$')
        search.press('Enter')
        search.press('Enter')
        self.assertEqual(page.locator('#tlSearchStatus').text_content(), '2 / 2 calls')
        self.assertIn('flags=64', detail.locator('.k:has-text("user args") + .v').inner_text())
        user_return = detail.locator('.k:has-text("user return") + .v')
        self.assertEqual(user_return.inner_text(), '-1')
        detail.locator('.tl-cs > summary', has_text='User call site source').scroll_into_view_if_needed()
        self.assertIn('demo_mixed.c:49', detail.locator('.tl-cs-src [data-source-position]').inner_text())
        source = detail.locator('.tl-cs-src .current-line').inner_text()
        self.assertIn('MSG_DONTWAIT) == -1 && errno == EAGAIN ? 0 : -1', source)
        detail.get_by_role('button', name='Parent').click()
        self.assertIn('exchange_loopback', detail.inner_text())
        self.assertEqual(user_return.inner_text(), '0')
        self.assertEqual(errors, [])

    def test_export_walkthrough_matches_error_origins_and_downloads_trace_lines(self):
        page, errors, _requests = self.open_page((ROOT / 'sample.html').as_uri())
        page.get_by_role('button', name='Timeline', exact=True).click()
        tools = page.get_by_role('button', name='Tools')
        filters = page.get_by_role('group', name='Filter calls', exact=True)
        analyze = page.get_by_role('group', name='Timeline analysis', exact=True)
        detail = page.locator('.tl-detail')

        def open_tools():
            if tools.get_attribute('aria-expanded') != 'true':
                tools.click()

        def show_errors(expression):
            open_tools()
            filters.get_by_role('textbox').fill(expression)
            filters.get_by_role('button', name='Apply', exact=True).click()
            open_tools()
            analyze.get_by_role('button', name='Errors', exact=True).click()

        def download_row(label):
            with page.expect_download() as downloaded:
                detail.get_by_role('button', name=label, exact=True).click()
            with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                row, = csv.DictReader(exported)
            return row

        show_errors('func:^__x64_sys_recvfrom$')
        self.assertIn('No visible error chains match the current filter', detail.inner_text())
        self.assertEqual(detail.get_by_role('button', name='Export occurrences CSV', exact=True).count(), 0)
        expression = 'func:^udp_recvmsg$'
        show_errors(expression)
        group = download_row('Export groups CSV')
        occurrence = download_row('Export occurrences CSV')
        self.assertEqual((group['origin'], group['chains'], group['to_user']), ('udp_recvmsg', '1', '1'))
        self.assertEqual(occurrence['group_id'], group['group_id'])
        self.assertEqual(occurrence['filter'], expression)
        self.assertEqual((occurrence['origin_line'], occurrence['top_line']), ('713', '705'))
        open_tools()
        filters.get_by_role('button', name='Clear', exact=True).click()
        page.get_by_role('button', name='Text', exact=True).click()
        self.assertIn('udp_recvmsg', page.locator('#L713').inner_text())
        self.assertIn('__x64_sys_recvfrom', page.locator('#L705').inner_text())
        self.assertEqual(errors, [])

    recvfrom_view_title = 'Second recvfrom'
    recvfrom_view_note = 'Kernel return -11. Check Text line 731.'

    def open_timeline_tools(self, page):
        tools = page.get_by_role('button', name=re.compile(r'^Tools(?:$| · )'))
        if tools.get_attribute('aria-expanded') != 'true':
            tools.click()

    def open_saved_views(self, page):
        self.open_timeline_tools(page)
        page.get_by_role('button', name='Saved views…', exact=True).click()
        return page.get_by_role('dialog', name='Saved views', exact=True)

    def save_named_view(self, dialog, name, note):
        dialog.get_by_role('textbox', name='Name', exact=True).fill(name)
        note_box = dialog.get_by_role('textbox', name='Note', exact=True)
        if not note_box.is_visible():
            dialog.get_by_text('Add a note (optional)', exact=True).click()
        note_box.fill(note)
        dialog.get_by_role('button', name='Save current view', exact=True).click()

    def export_view_file(self, page, dialog):
        button = dialog.get_by_role('button', name='Export views', exact=True)
        if not button.is_visible():
            dialog.get_by_text('Import / export', exact=True).click()
        with page.expect_download() as downloaded:
            button.click()
        return downloaded.value.path()

    def import_view_file(self, page, dialog, exported):
        button = dialog.get_by_role('button', name='Import views…', exact=True)
        if not button.is_visible():
            dialog.get_by_text('Import / export', exact=True).click()
        with page.expect_file_chooser() as uploaded:
            button.click()
        uploaded.value.set_files(exported)

    def export_recvfrom_view(self, report):
        sender, errors, _ = self.open_page(report)
        sender.get_by_role('button', name='Timeline', exact=True).click()
        self.open_timeline_tools(sender)
        filters = sender.get_by_role('group', name='Filter calls', exact=True)
        filters.get_by_role('textbox').fill('graph:^__x64_sys_recvfrom$')
        filters.get_by_role('button', name='Apply', exact=True).click()
        search = sender.get_by_role('textbox', name='Search traced function names (regular expression)')
        search.fill('^__x64_sys_recvfrom$')
        search.press('Enter')
        search.press('Enter')
        dialog = self.open_saved_views(sender)
        self.save_named_view(dialog, self.recvfrom_view_title, self.recvfrom_view_note)
        exported = self.export_view_file(sender, dialog)
        self.assertEqual(errors, [])
        return exported

    def check_recvfrom_view_import(self, report, exported, matches):
        receiver, errors, _ = self.open_page(report)
        receiver.get_by_role('button', name='Timeline', exact=True).click()
        dialog = self.open_saved_views(receiver)
        bookmark = dialog.get_by_role('button', name=self.recvfrom_view_title, exact=True)
        self.assertEqual(bookmark.count(), 0)
        self.import_view_file(receiver, dialog, exported)
        if matches:
            dialog.get_by_text('Imported 1 view', exact=False).wait_for()
            dialog.get_by_text(self.recvfrom_view_note, exact=True).wait_for()
            bookmark.click()
            receiver.locator('#tlSearchStatus', has_text='2 / 2 calls').wait_for()
            self.open_timeline_tools(receiver)
            receiver.locator('#tlFilterCount:visible', has_text='58 of 485 calls').wait_for()
            receiver.keyboard.press('Escape')
            receiver.get_by_role('button', name='line 731', exact=True).click()
            raw = receiver.locator('#L731').inner_text()
            self.assertIn('__x64_sys_recvfrom', raw)
            self.assertIn('ret=-11', raw)
        else:
            dialog.get_by_text('different report data', exact=False).wait_for()
            self.assertEqual(bookmark.count(), 0)
        self.assertEqual(errors, [])
        return receiver, errors

    def test_handoff_walkthrough_transfers_note_selection_and_filter(self):
        kernel = (ROOT / 'sample.html').as_uri()
        exported = self.export_recvfrom_view(kernel)
        for report, matches in ((kernel, True), (REPORT.as_uri(), False)):
            with self.subTest(matches=matches):
                self.check_recvfrom_view_import(report, exported, matches)

    def test_share_one_saved_view_does_not_change_the_senders_original_views(self):
        report = (ROOT / 'sample.html').as_uri()
        initial = self.export_recvfrom_view(report)
        sender, sender_errors, _ = self.open_page(report)
        sender.get_by_role('button', name='Timeline', exact=True).click()
        original_dialog = self.open_saved_views(sender)
        self.import_view_file(sender, original_dialog, initial)
        original_dialog.get_by_text('Imported 1 view; existing views were kept.', exact=True).wait_for()
        self.save_named_view(original_dialog, 'Internal view', 'Private debugging note')
        backup = self.export_view_file(sender, original_dialog)
        original = json.loads(backup.read_text(encoding='utf-8'))
        self.assertEqual([view['name'] for view in original['views']], [self.recvfrom_view_title, 'Internal view'])

        temporary, temporary_errors, _ = self.open_page(report)
        temporary.get_by_role('button', name='Timeline', exact=True).click()
        temporary_dialog = self.open_saved_views(temporary)
        self.assertEqual(temporary_dialog.get_by_role('listitem').count(), 0)
        self.import_view_file(temporary, temporary_dialog, backup)
        temporary_dialog.get_by_text('Imported 2 views; existing views were kept.', exact=True).wait_for()
        temporary_dialog.get_by_role('button', name='Remove view Internal view', exact=True).click()
        shared = self.export_view_file(temporary, temporary_dialog)
        exported = json.loads(shared.read_text(encoding='utf-8'))
        self.assertEqual(exported, {**original, 'views': original['views'][:1]})
        sender.reload()
        sender.get_by_role('button', name='Timeline', exact=True).click()
        original_dialog = self.open_saved_views(sender)
        self.assertEqual(json.loads(self.export_view_file(sender, original_dialog).read_text(encoding='utf-8')),
                         original)

        receiver, receiver_errors = self.check_recvfrom_view_import(report, shared, matches=True)
        receiver.get_by_role('button', name='Return to Timeline').click()
        receiver_dialog = self.open_saved_views(receiver)
        self.import_view_file(receiver, receiver_dialog, shared)
        receiver_dialog.get_by_text('Imported 0 views; existing views were kept.', exact=True).wait_for()
        self.assertEqual(receiver_dialog.get_by_role('listitem').count(), 1)
        self.assertEqual(sender_errors + temporary_errors + receiver_errors, [])

    def test_handoff_between_offline_html_and_sidecar_and_relocation_after_trimming(self):
        blocks = shell_blocks(ROOT / 'docs/examples.md')
        handoff, = [block for block in blocks if 'handoff.report' in block]
        trimmed, = [block for block in blocks if 'recv-only.html' in block]
        with tempfile.TemporaryDirectory(prefix='fg cross format handoff ') as directory:
            root = Path(directory)
            (root / 'samples').mkdir()
            (root / 'samples/sample_io.txt').symlink_to(ROOT / 'samples/sample_io.txt')
            tools = root / 'bin'
            tools.mkdir()
            launcher = tools / 'funcgraph'
            launcher.write_text('#!/bin/sh\nexec {} "$@"\n'.format(
                shlex.join([sys.executable, str(ROOT / 'funcgraph.py')])), encoding='utf-8')
            launcher.chmod(0o755)
            config = root / 'broken.ini'
            config.write_text('invalid INI\n', encoding='utf-8')
            old_html = root / 'handoff.html'
            old_html.write_bytes(b'old offline report')
            (root / 'handoff.report').mkdir()
            old_sidecar = root / 'handoff.report/index.html'
            old_sidecar.write_bytes(b'old sidecar shell')
            env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ.get('PATH', ''),
                       FG_CONFIG=str(config), FG_PRESET='missing-target')
            result = subprocess.run(['bash', '-c', handoff], cwd=root, env=env, text=True,
                                    capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            output, = root.glob('funcgraph-handoff.*')
            self.assertEqual(result.stdout.splitlines()[-1], f'Handoff directory: {output}')
            self.assertEqual(old_html.read_bytes(), b'old offline report')
            self.assertEqual(old_sidecar.read_bytes(), b'old sidecar shell')

            launcher, *arguments = shlex.split(trimmed)
            self.assertEqual(launcher, 'fgreport')
            result = subprocess.run([str(ROOT / launcher), *arguments], cwd=root, text=True,
                                    capture_output=True, timeout=30,
                                    env=dict(os.environ, FG_CONFIG=str(root / 'missing.ini')))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            offline = (output / 'handoff.html').as_uri()
            exported = self.export_recvfrom_view(offline)
            receiver, errors = self.check_recvfrom_view_import((root / 'recv-only.html').as_uri(), exported,
                                                               matches=False)
            receiver.get_by_role('button', name='Close saved views', exact=True).click()
            search = receiver.get_by_role('textbox', name='Search traced function names (regular expression)')
            search.fill('^__x64_sys_recvfrom$')
            search.press('Enter')
            receiver.locator('#tlSearchStatus', has_text='1 / 2 calls').wait_for()
            self.assertIn('512', receiver.locator('.tl-detail').inner_text())
            search.press('Enter')
            receiver.locator('#tlSearchStatus', has_text='2 / 2 calls').wait_for()
            detail = receiver.locator('.tl-detail')
            lines = detail.get_by_text('trace lines', exact=True).locator('xpath=following-sibling::span[1]')
            entry_button = lines.get_by_role('button').first
            entry = entry_button.get_attribute('data-line')
            self.assertNotEqual(entry, '705')
            entry_button.click()
            entry_text = receiver.locator(f'#L{entry}').inner_text()
            for value in ('218.283067', 'demo_io-613', '__x64_sys_recvfrom'):
                self.assertIn(value, entry_text)
            receiver.get_by_role('button', name='Return to Timeline').click()
            return_button = lines.get_by_role('button').last
            returned = return_button.get_attribute('data-line')
            self.assertNotEqual(returned, '731')
            return_button.click()
            return_text = receiver.locator(f'#L{returned}').inner_text()
            for value in ('218.283070', '__x64_sys_recvfrom', 'ret=-11'):
                self.assertIn(value, return_text)
            receiver.get_by_role('button', name='Return to Timeline').click()
            dialog = self.open_saved_views(receiver)
            dialog.get_by_role('textbox', name='Name', exact=True).fill('Verified in trimmed report')
            dialog.get_by_role('button', name='Save current view', exact=True).click()
            dialog.get_by_role('button', name='Verified in trimmed report', exact=True).wait_for()
            self.assertEqual(errors, [])
            with viewer.create_server(output / 'handoff.report') as server:
                worker = threading.Thread(target=server.serve_forever, daemon=True)
                worker.start()
                try:
                    self.check_recvfrom_view_import(server.url, exported, matches=True)
                    from_sidecar = self.export_recvfrom_view(server.url)
                finally:
                    server.shutdown()
                    worker.join()
            self.check_recvfrom_view_import(offline, from_sidecar, matches=True)

    def test_window_walkthrough_distinguishes_preemption_from_a_pending_request(self):
        report = (ROOT / 'sample.html').as_uri()
        page, errors, _requests = self.open_page(report)
        page.get_by_role('button', name='Timeline', exact=True).click()
        detail = page.locator('.tl-detail')
        tools = page.locator('button[data-act=options]')

        def show_tools():
            if tools.get_attribute('aria-expanded') != 'true':
                tools.click()

        def open_panel(name):
            show_tools()
            detail_tool = page.get_by_role('group', name='Timeline analysis').get_by_role('button', name=name, exact=True)
            detail_tool.click()

        def export_windows():
            with page.expect_download() as downloaded:
                detail.get_by_role('button', name='Export CSV', exact=True).click()
            with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                return list(csv.DictReader(exported))

        open_panel('Critical sections')
        detail.get_by_role('button', name='preempt off (11)', exact=True).click()
        duration = detail.get_by_role('columnheader', name='duration', exact=True)
        duration.get_by_role('button').click()
        self.assertEqual(duration.get_attribute('aria-sort'), 'descending')
        row = detail.locator('tr[data-sec]').first
        row.get_by_role('button', name=re.compile('34.00 us.*demo_io')).click()
        left, right = page.evaluate("fgView('timeline').probe().view()")
        self.assertLessEqual(left, 856000)
        self.assertGreaterEqual(right, 890000)
        self.assertLess(right - left, 50000)
        critical = export_windows()[0]
        self.assertEqual(tuple(critical[field] for field in ('pid', 'start_ns', 'end_ns', 'window_duration_ns')),
                         ('613', '856000', '890000', '34000'))
        self.assertEqual(critical['started_in'], critical['ended_in'])
        self.assertEqual(critical['started_in'], '__local_bh_enable_ip')
        self.assertEqual(critical['top_1_function'], 'ip_rcv_finish')
        self.assertEqual((critical['start_line'], critical['end_line']), ('464', '629'))

        page.get_by_role('button', name='Text', exact=True).click()
        for field, recorded in (('start_line', 'do_softirq() {'), ('end_line', '} /* __local_bh_enable_ip */')):
            anchor = 'L' + critical[field]
            page.goto(f'{report}#{anchor}')
            original = page.locator(f'#{anchor}')
            original.wait_for(state='visible')
            self.assertIn(recorded, original.inner_text())

        page.get_by_role('button', name='Timeline', exact=True).click()
        open_panel('Scheduling latency')
        start = detail.get_by_role('columnheader', name='start', exact=True)
        start.get_by_role('button').click()
        self.assertEqual(start.get_attribute('aria-sort'), 'ascending')
        self.assertEqual(detail.locator('tr[data-win]').first.locator('td').nth(5).inner_text(), '—')
        original_latency = export_windows()
        self.assertEqual(len(original_latency), 2)
        pending = original_latency[0]
        self.assertIn('CPU 6', pending['task'])
        self.assertEqual(tuple(pending[field] for field in ('pid', 'start_ns', 'end_ns', 'window_duration_ns')),
                         ('0', '10000', '13000', '3000'))
        self.assertEqual(pending['ended_by'], 'flag cleared')
        self.assertEqual(pending['top_1_function'], '')
        page.get_by_role('button', name='Text', exact=True).click()
        self.assertIn('sched_wakeup:', page.locator('#L19').inner_text())
        self.assertEqual(page.locator('#L19').get_attribute('data-resched'), 'N')
        self.assertIn('sched_switch:', page.locator('#L20').inner_text())

        page.get_by_role('button', name='Timeline', exact=True).click()
        open_panel('Scheduling latency')
        show_tools()
        filters = page.get_by_role('group', name='Filter calls', exact=True)
        expression = 'func:^ip_rcv_finish$'
        filters.get_by_role('textbox').fill(expression)
        filters.get_by_role('button', name='Apply', exact=True).click()
        detail.get_by_text('0 need-resched windows', exact=True).wait_for()
        self.assertTrue(detail.get_by_role('button', name='Export CSV', exact=True).is_disabled())

        open_panel('Critical sections')
        detail.get_by_role('button', name='preempt off (1)', exact=True).click()
        remaining, = export_windows()
        for field in ('section_index', 'start_ns', 'end_ns', 'window_duration_ns', 'top_1_function',
                      'top_1_self_estimate_ns'):
            self.assertEqual(remaining[field], critical[field], field)
        self.assertEqual(critical['top_2_function'], 'process_backlog')
        self.assertEqual(remaining['top_2_function'], '')
        self.assertEqual(remaining['filter'], expression)

        show_tools()
        filters.get_by_role('button', name='Clear', exact=True).click()
        open_panel('Scheduling latency')
        self.assertCountEqual(export_windows(), original_latency)

        find = page.locator('.tl-search')
        find.fill('^ip_rcv_finish$')
        find.press('Enter')
        page.get_by_text('1 / 1 calls', exact=True).wait_for()
        open_panel('Scheduling latency')
        self.assertCountEqual(export_windows(), original_latency)
        self.assertEqual(errors, [])

    def test_wait_walkthrough_distinguishes_wake_request_from_readiness(self):
        report_url = REPORT.as_uri()
        page, errors, _requests = self.open_page(report_url)
        for label in ('Timeline', 'Fit trace', 'Tools', 'Tasks'):
            page.get_by_role('button', name=label, exact=True).click()
        detail = page.locator('.tl-detail')
        detail.get_by_role('button', name='Show kworker/7:0 9405').click()
        point = page.evaluate('''async () => {
            await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
            const data = fgData.read('tlData');
            const wait = data.offcpu.find(record => data.tasks[record[0]].pid === 9405);
            return fgView('timeline').probe().offXY(wait);
        }''')
        page.mouse.move(*point)
        page.locator('.tl-tip').get_by_text('Switch-out → wakeup', exact=True).wait_for()
        page.mouse.click(*point)
        detail.get_by_text('Switch-out → wakeup · 239.9 ms', exact=True).wait_for()
        self.assertIn('Wait chain · kworker/7:0 9405', ' '.join(detail.inner_text().split()))
        table = detail.get_by_role('table', name='Wait chain', exact=True)
        row_text = ' '.join(table.locator('tbody').inner_text().split())
        self.assertIn('demo_mixed 9416 softirq', row_text)
        self.assertIn('14.69 us CPU 7', row_text)
        with page.expect_download() as downloaded:
            detail.get_by_role('button', name='Export chain CSV', exact=True).click()
        with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
            row, = csv.DictReader(exported)
        self.assertEqual(row['link_kind'], 'selected')
        self.assertEqual(row['terminal_reason'], 'interrupt-context')
        self.assertEqual(row['end_status'], 'recorded_resume')
        self.assertEqual(row['waited_ns'], '239917260')
        self.assertEqual(row['ready_time_ns'], '347551604')
        self.assertEqual(row['wait_end_ns'], '347566289')
        self.assertEqual(row['wake_latency_ns'], '14685')
        self.assertLess(int(row['wake_time_ns']), int(row['ready_time_ns']))
        self.assertEqual(int(row['wake_latency_ns']), int(row['wait_end_ns']) - int(row['ready_time_ns']))

        page.get_by_role('button', name='Text', exact=True).click()
        page.goto(report_url + '#L22')
        page.locator('#L22.keyboard-selected').wait_for(state='visible')
        timestamps = {}
        for line, time, pid, event, fields in (
            (11, '88350.920207175', '9405', 'sched_switch', ('prev_pid=9405', 'prev_state=I')),
            (22, '88351.160092216', '9416', 'sched_waking', ('pid=9405',)),
            (23, '88351.160109750', '9416', 'sched_wakeup', ('pid=9405',)),
            (24, '88351.160124435', '9416', 'sched_switch', ('next_pid=9405',)),
        ):
            rendered = page.locator(f'#L{line}').inner_text()
            columns = rendered.split()
            self.assertEqual(columns[:6], [str(line), time, '|', '7', '|', pid])
            self.assertIn(f'sched:{event}:', rendered)
            for field in fields:
                self.assertIn(field, columns)
            timestamps[line] = Decimal(columns[1]) * 10**9
        self.assertEqual(timestamps[24] - timestamps[11], int(row['waited_ns']))
        self.assertEqual(timestamps[24] - timestamps[23], int(row['wake_latency_ns']))
        self.assertEqual(timestamps[24] - timestamps[22], 32219)
        self.assertEqual(timestamps[24] - timestamps[22], int(row['wait_end_ns']) - int(row['wake_time_ns']))

        query = page.locator('#filterInput')
        query.fill('pid:="9405"')
        query.press('Enter')
        page.locator('#L22').wait_for(state='hidden')
        self.assertTrue(page.locator('#L11').is_visible())
        self.assertFalse(page.locator('#L23').is_visible())
        self.assertFalse(page.locator('#L24').is_visible())
        self.assertEqual(errors, [])

    def test_wait_replay_links_real_scheduler_events_and_preserves_time_scale(self):
        page, errors, _requests = self.open_page(REPORT.as_uri())
        page.get_by_role('button', name='Timeline', exact=True).click()
        page.evaluate('''() => {
            const probe = fgView('timeline').probe();
            probe.wait(probe.TRACKS.find(track => track.pid === 9405).off[0]);
        }''')
        page.get_by_role('button', name='Replay wait').click()
        current = page.locator('.an-replay-steps [aria-current=step]')
        self.assertIn('Switched out', current.inner_text())
        self.assertIn('Runnable wait: 14.69 us', page.locator('.an-replay-facts').inner_text())
        self.assertEqual(page.locator('.an-replay-steps small').all_text_contents(),
                         ['Wait start', '+239.9 ms', '+17.53 us', '+14.69 us'])
        view = page.evaluate("fgView('timeline').probe().view()")
        playhead = page.locator('.tl-wait-playhead')
        playhead.wait_for()
        page.evaluate('''() => {
            window.replayCanvasPaints = 0;
            for (const canvas of document.querySelectorAll('.tl-canvas, .tl-head-canvas')) {
                const context = canvas.getContext('2d');
                const fillRect = context.fillRect;
                context.fillRect = function (...args) {
                    window.replayCanvasPaints++;
                    return fillRect.apply(this, args);
                };
            }
        }''')
        positions = []
        for line, phase in ((11, 'out'), (22, 'wake'), (23, 'ready'), (24, 'run')):
            page.locator(f'[data-step][data-phase={phase}]').press('Enter')
            evidence = page.get_by_role('button', name=f'Open line {line} in Text')
            self.assertTrue(evidence.is_visible())
            page.evaluate('() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))')
            positions.append(playhead.bounding_box()['x'])
            self.assertEqual(page.evaluate("fgView('timeline').probe().view()"), view)
        self.assertEqual(page.evaluate('window.replayCanvasPaints'), 0)
        self.assertGreater(positions[1] - positions[0], 500)
        self.assertLess(positions[3] - positions[1], 2)
        self.assertIn('Recorded switch-in on CPU 7', page.locator('.an-replay-status').inner_text())
        page.get_by_role('button', name='Zoom to phase').click()
        start, end = page.evaluate("fgView('timeline').probe().view()")
        self.assertLess(end - start, 18000)
        page.get_by_role('button', name='Open line 24 in Text').click()
        page.locator('#L24.keyboard-selected').wait_for()
        self.assertIn('next_pid=9405', page.locator('#L24').inner_text())
        self.assertEqual(errors, [])

    def test_cpu_walkthrough_distinguishes_a_switch_from_an_observation_span(self):
        def hover_cpu(page, start, end):
            for label in ('Timeline', 'Tools', 'Go to…'):
                page.get_by_role('button', name=label, exact=True).click()
            dialog = page.get_by_role('dialog', name='Go to time')
            self.assertEqual(dialog.get_by_label('Coordinate basis').input_value(), 'offset')
            dialog.get_by_label('Start / center').fill(start)
            dialog.get_by_label('End (optional)').fill(end)
            dialog.get_by_role('button', name='Go', exact=True).click()
            dialog.wait_for(state='hidden')
            bounds = page.locator('.tl-canvas').bounding_box()
            point = (bounds['x'] + bounds['width'] / 2, bounds['y'] + 28)
            page.mouse.move(*point)
            tooltip = page.locator('.tl-tip')
            tooltip.wait_for(state='visible')
            return point, ' '.join(tooltip.inner_text().split())

        page, errors, _requests = self.open_page(REPORT.as_uri())
        point, tooltip = hover_cpu(page, '430.70 ms', '431.30 ms')
        self.assertIn('demo_mixed 9416', tooltip)
        self.assertIn('recorded on CPU 4 start 430.6 ms (88351.243153487)', tooltip)
        page.mouse.click(*point)
        tasks = page.locator('.an-task-table tbody tr')
        tasks.first.wait_for(state='visible')
        self.assertEqual(tasks.count(), 1)
        self.assertIn('demo_mixed 9416', ' '.join(tasks.first.inner_text().split()))
        self.assertEqual(page.evaluate("fgView('timeline').probe().view()"), [430700000, 431300000])
        self.assertEqual(page.evaluate("fgView('timeline').probe().sel()"), -1)

        page.get_by_role('button', name='Text', exact=True).click()
        page.goto(REPORT.as_uri() + '#L31')
        switch = page.locator('#L31.keyboard-selected')
        switch.wait_for(state='visible')
        switch_text = ' '.join(switch.inner_text().split())
        self.assertIn('88351.243153487 | 4 | 7142', switch_text)
        self.assertIn('sched:sched_switch:', switch_text)
        self.assertIn('next_comm=demo_mixed next_pid=9416', switch_text)
        self.assertEqual(errors, [])

        recipe, = [shlex.split(block) for block in shell_blocks(ROOT / 'docs/examples.md')
                   if 'cpu-observed.html' in block]
        with tempfile.TemporaryDirectory(prefix='fg-cpu-docs-') as directory:
            output_index = recipe.index('-o') + 1
            report = Path(directory) / recipe[output_index]
            recipe[output_index] = str(report)
            result = subprocess.run([sys.executable, str(ROOT / recipe[0]), *recipe[1:]], cwd=ROOT, text=True,
                                    capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            observed, observed_errors, _requests = self.open_page(report.as_uri())
            _, tooltip = hover_cpu(observed, '50 us', '150 us')
            self.assertIn('bash 736 198.2 us observation span on CPU 4', tooltip)
            self.assertIn('first observed 0 ns (672.994577) last observed 198.2 us (672.994775)', tooltip)
            self.assertIn('not continuous running time', tooltip)
            self.assertEqual(observed_errors, [])

    def test_cpu_walkthrough_uses_entry_cpu_even_when_the_return_cpu_differs(self):
        recipe, = [block for block in shell_blocks(ROOT / 'docs/examples.md')
                   if block.startswith("cat > migrated-call.txt <<'EOF'")]
        with tempfile.TemporaryDirectory(prefix='fg-migrated-call-docs-') as directory:
            launcher = shlex.join([sys.executable, str(ROOT / 'fgreport')])
            result = subprocess.run(['bash', '-eu', '-c', recipe.replace('fgreport ', launcher + ' ', 1)],
                                    cwd=directory, text=True, capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            report = Path(directory) / 'migrated-call.html'
            model = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
            self.assertEqual(model['cols']['cpu'], [0, 1, 1])
            self.assertEqual(model['cols']['dur'][0], 500000)
            self.assertEqual(model['offcpu'], [])
            page, errors, _ = self.open_page(report.as_uri())
            page.get_by_role('button', name='Timeline', exact=True).click()
            self.open_timeline_tools(page)
            page.get_by_role('combobox', name='Color', exact=True).select_option('cpu')
            page.keyboard.press('Escape')
            search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
            search.fill('^handle_job$')
            search.press('Enter')
            status = page.locator('#tlSearchStatus')
            status.get_by_text('1 / 1 calls', exact=True).wait_for()
            detail = page.locator('.tl-detail')
            self.assertIn('worker 42 on CPU 0', ' '.join(detail.inner_text().split()))
            for number, cpu in ((2, 0), (4, 1)):
                detail.get_by_role('button', name=f'line {number}', exact=True).click()
                trace_line = page.locator(f'#L{number}').inner_text()
                self.assertIn(f'| {cpu}) worker-42 |', ' '.join(trace_line.split()))
                self.assertIn('handle_job', trace_line)
                page.get_by_role('button', name='Return to Timeline').click()

            self.open_timeline_tools(page)
            cpu_picker = page.get_by_role('combobox', name='Show calls and waits on', exact=True)
            cpu_picker.select_option('1')
            page.keyboard.press('Escape')
            status.get_by_text('0 calls', exact=True).wait_for()
            search.fill('^after_job$')
            search.press('Enter')
            status.get_by_text('1 / 1 calls', exact=True).wait_for()
            self.open_timeline_tools(page)
            cpu_picker.select_option('-1')
            page.keyboard.press('Escape')
            search.fill('^handle_job$')
            search.press('Enter')
            status.get_by_text('1 / 1 calls', exact=True).wait_for()
            self.assertEqual(errors, [])

    def test_lifecycle_walkthrough_pairs_events_by_tid_and_times_main_separately(self):
        recipe, = [shlex.split(block) for block in shell_blocks(ROOT / 'docs/examples.md')
                   if 'samples/sample_lifecycle.jsonl' in block]
        with tempfile.TemporaryDirectory(prefix='fg-lifecycle-docs-') as directory:
            output_index = recipe.index('-o') + 1
            report = Path(directory) / recipe[output_index]
            recipe[output_index] = str(report)
            result = subprocess.run([sys.executable, str(ROOT / recipe[0]), *recipe[1:]], cwd=ROOT, text=True,
                                    capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            page, errors, _requests = self.open_page(report.as_uri())
            for label in ('Timeline', 'Fit trace', 'Tools', 'Exec / exit'):
                page.get_by_role('button', name=label, exact=True).click()
            events = page.locator('.tl-process-table tbody tr')
            self.assertEqual(events.count(), 3)
            self.assertEqual([row.get_by_role('cell').nth(2).inner_text() for row in events.all()],
                             ['+0 ns', '+900.0 us', '+1.500 ms'])
            with page.expect_download() as downloaded:
                page.get_by_role('button', name='Export CSV', exact=True).click()
            with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                rows = list(csv.DictReader(exported))
            self.assertEqual([(row['event'], row['pid']) for row in rows],
                             [('exec', '4200'), ('exit', '4201'), ('exit', '4200')])
            self.assertTrue(all(row['clock_aligned'] == 'true' for row in rows))
            start, end = [int(row['trace_time_ns']) for row in rows if row['pid'] == '4200']
            self.assertEqual(end - start, 1_500_000)

            events.last.get_by_role('button', name='line 7', exact=True).click()
            text = page.locator('#L7.keyboard-selected')
            text.wait_for(state='visible')
            self.assertIn('sched:sched_process_exit: comm=demo pid=4200', text.inner_text())

            page.get_by_role('button', name='Timeline', exact=True).click()
            search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
            search.fill('^main$')
            search.press('Enter')
            self.assertEqual(page.locator('#tlSearchStatus').text_content(), '1 / 1 calls')
            facts = ' '.join(page.locator('.tl-call-facts').inner_text().split())
            self.assertIn('start +200.0 us', facts)
            self.assertIn('duration 600.0 us', facts)
            self.assertEqual(errors, [])

    def test_wait_walkthrough_keeps_unrecorded_resume_and_latency_unknown(self):
        page, errors, _requests = self.open_page(REPORT.as_uri())
        for label in ('Timeline', 'Tools', 'Tasks'):
            page.get_by_role('button', name=label, exact=True).click()
        detail = page.locator('.tl-detail')
        detail.get_by_role('button', name='Show ksoftirqd/7 54').click()
        detail.locator('.tl-close').click()
        point = page.evaluate('''async () => {
            await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
            const model = fgView('timeline').probe();
            const task = model.TRACKS.find(track => track.pid === 54);
            return model.offXY(task.off.at(-1));
        }''')
        page.mouse.move(*point)
        page.locator('.tl-tip').get_by_text('CPU 7 → resume not recorded', exact=True).wait_for()
        page.mouse.click(*point)
        detail.get_by_text('blocked ≥ 416.9 ms', exact=True).wait_for()
        with page.expect_download() as downloaded:
            detail.get_by_role('button', name='Export chain CSV', exact=True).click()
        with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
            row, = csv.DictReader(exported)
        self.assertEqual((row['pid'], row['wait_start_ns'], row['waited_ns']), ('54', '287937036', '416903701'))
        self.assertEqual(row['end_status'], 'trace_end_lower_bound')
        for field in ('wait_end_ns', 'resume_cpu', 'wake_latency_ns'):
            self.assertEqual(row[field], '', field)
        self.assertEqual(errors, [])

    def test_wait_walkthrough_finds_an_already_runnable_task_by_time(self):
        page, errors, _requests = self.open_page(REPORT.as_uri())
        for label in ('Timeline', 'Fit trace', 'Tools', 'Tasks'):
            page.get_by_role('button', name=label, exact=True).click()
        detail = page.locator('.tl-detail')
        detail.get_by_role('button', name='Show demo_mixed 9416').click()
        for label in ('Tools', 'Go to…'):
            page.get_by_role('button', name=label, exact=True).click()
        dialog = page.get_by_role('dialog', name='Go to time')
        dialog.get_by_label('Start / center').fill('107.60 ms')
        dialog.get_by_label('End (optional)').fill('107.68 ms')
        dialog.get_by_role('button', name='Go', exact=True).click()
        dialog.wait_for(state='hidden')
        point = page.evaluate('''() => {
            const data = fgData.read('tlData');
            const wait = data.offcpu.find(record => data.tasks[record[0]].pid === 9416 && record[1] === 107624207);
            return fgView('timeline').probe().offXY(wait);
        }''')
        page.mouse.move(*point)
        page.locator('.tl-tip').get_by_text('Preempted', exact=True).wait_for()
        page.mouse.click(*point)
        detail.get_by_text('preempted 24.82 us', exact=True).wait_for()
        detail.get_by_text('state R+', exact=True).wait_for()
        with page.expect_download() as downloaded:
            detail.get_by_role('button', name='Export chain CSV', exact=True).click()
        with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
            row, = csv.DictReader(exported)
        self.assertEqual((row['state'], row['preempted'], row['waited_ns']), ('R+', '1', '24822'))
        self.assertEqual((row['end_status'], row['resume_cpu']), ('recorded_resume', '7'))
        self.assertEqual((row['ready_time_ns'], row['wake_latency_ns']), ('', ''))
        self.assertEqual(errors, [])

    def test_duration_walkthrough_checks_estimated_call_despite_csv_basis_label(self):
        recipe, = [block for block in shell_blocks(ROOT / 'docs/examples.md')
                   if 'diff -u timed.csv from-timestamps.csv' in block]
        with tempfile.TemporaryDirectory(prefix='fg-duration-evidence-docs-') as directory:
            converter = shlex.join([sys.executable, str(ROOT / 'funcgraph.py')])
            command = 'funcgraph() { ' + converter + ' "$@"; }\n' + recipe
            result = subprocess.run(['bash', '-eu', '-c', command],
                                    cwd=directory, text=True, capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            report = Path(directory) / 'build/export-timing/from-timestamps.html'
            page, errors, _ = self.open_page(report.as_uri())
            page.get_by_role('button', name='Timeline', exact=True).click()
            search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
            search.fill('^work$')
            search.press('Enter')
            detail = page.locator('.tl-detail')
            detail.get_by_text('(estimated)', exact=False).first.wait_for()

            with page.expect_download() as downloaded:
                detail.get_by_role('button', name='Export stack CSV', exact=True).click()
            with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                row, = csv.DictReader(exported)
            self.assertEqual((row['function'], row['time_mode'], row['duration_basis'], row['duration_ns']),
                             ('work', 'abs', 'measured_duration', '1000'))
            for field, timestamp in (('trace_line', '1.000000'), ('exit_trace_line', '1.000001')):
                number = row[field]
                detail.get_by_role('button', name=f'line {number}', exact=True).click()
                trace_line = page.locator(f'#L{number}').inner_text()
                self.assertIn(timestamp, trace_line)
                self.assertNotIn('us', trace_line)
                page.get_by_role('button', name='Return to Timeline').click()
            self.assertEqual(errors, [])

    def test_compare_walkthrough_distinguishes_self_and_total_time(self):
        with tempfile.TemporaryDirectory(prefix='fg-compare-docs-') as directory:
            report = Path(directory) / 'compare.html'
            command = [str(ROOT / 'fgreport'), '-P', '-c', 'samples/sample_io.txt',
                       'samples/sample_io_slow.txt', '-o', str(report), '--', '--no-config']
            result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            page, errors, _requests = self.open_page(report.as_uri())
            page.get_by_role('button', name='Compare', exact=True).click()
            search = page.get_by_role('textbox', name='Filter function names by regular expression')
            search.fill('^__x64_sys_read$')
            search.press('Enter')
            rows = page.locator('.cmp-table tbody tr')
            rows.first.locator('td[title="__x64_sys_read"]').wait_for(state='visible')
            self.assertEqual(rows.count(), 1)
            self.assertEqual(rows.first.locator('td').all_inner_texts()[:10], [
                '__x64_sys_read', '1', '1', '', '529 ns', '1.00 us', '+471 ns',
                '6.02 us', '5.84 us', '−182 ns',
            ])

            search.fill('^__mark_inode_dirty$')
            search.press('Enter')
            rows.first.locator('td[title="__mark_inode_dirty"]').wait_for(state='visible')
            cells = rows.first.locator('td').all_inner_texts()
            self.assertEqual(cells[1:4], ['1', '2', '+1'])
            self.assertEqual(cells[7:9], ['21.8 us', '23.3 us'])
            self.assertEqual(cells[10:12], ['21.8 us', '11.6 us'])

            search.fill('^(__)?netif_skb_features$')
            search.press('Enter')
            for name, tag, base, current in (('__netif_skb_features', 'gone', '1', '0'),
                                             ('netif_skb_features', 'new', '0', '1')):
                row = rows.filter(has=page.locator(f'td[title="{name}"]'))
                self.assertEqual(row.locator('.cmp-tag').inner_text(), tag)
                self.assertEqual(row.locator('td').all_inner_texts()[1:3], [base, current])
            self.assertEqual(rows.count(), 2)

            with page.expect_download() as downloaded:
                page.get_by_role('button', name='Export CSV', exact=True).click()
            with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                comparison = {row['function']: row for row in csv.DictReader(exported)}
            self.assertEqual(set(comparison), {'__netif_skb_features', 'netif_skb_features'})
            gone, new = (comparison[name] for name in ('__netif_skb_features', 'netif_skb_features'))
            self.assertEqual((gone['delta_calls'], gone['current_mean_ns']), ('-1', '0'))
            self.assertEqual((new['delta_calls'], new['base_mean_ns']), ('1', '0'))
            self.assertEqual(errors, [])

    def test_compare_walkthrough_counts_only_the_call_trees_retained_at_generation(self):
        with tempfile.TemporaryDirectory(prefix='fg-compare-scope-docs-') as directory:
            reports = [(Path(directory) / 'compare.html', [], ['25', '28']),
                       (Path(directory) / 'compare-sendto.html', ['--graph', '^__x64_sys_sendto$'], ['18', '19'])]
            for report, options, expected in reports:
                with self.subTest(report=report.name):
                    result = subprocess.run([str(ROOT / 'fgreport'), '-P', '-c', 'samples/sample_io.txt',
                                             'samples/sample_io_slow.txt', '-o', str(report), '--', '--no-config',
                                             *options], cwd=ROOT, text=True, capture_output=True, timeout=20)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    page, errors, _requests = self.open_page(report.as_uri())
                    compare = page.get_by_role('button', name='Compare', exact=True)
                    compare.click()
                    search = page.get_by_role('textbox', name='Filter function names by regular expression')
                    search.fill('^__rcu_read_lock$')
                    search.press('Enter')
                    row = page.locator('.cmp-table tbody tr').filter(has=page.locator('td[title="__rcu_read_lock"]'))
                    self.assertEqual(row.get_by_role('cell').all_inner_texts()[1:3], expected)
                    if not options:
                        page.get_by_role('button', name='Timeline', exact=True).click()
                        page.get_by_role('button', name='Tools', exact=True).click()
                        group = page.get_by_role('group', name='Filter calls', exact=True)
                        group.get_by_role('textbox').fill('graph:^__x64_sys_sendto$')
                        group.get_by_role('button', name='Apply', exact=True).click()
                        self.assertRegex(page.locator('#tlFilterCount').text_content(), r'^\d+ of \d+ calls$')
                        compare.click()
                        self.assertEqual(row.get_by_role('cell').all_inner_texts()[1:3], expected)

                    with page.expect_download() as downloaded:
                        page.get_by_role('button', name='Export CSV', exact=True).click()
                    with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                        record, = csv.DictReader(exported)
                    self.assertEqual(record['function'], '__rcu_read_lock')
                    self.assertEqual([record['base_calls'], record['current_calls']], expected)
                    self.assertEqual(errors, [])

    def test_published_samples_keep_preempt_correction_internal_without_losing_flags(self):
        for report in (ROOT / 'sample.html', REPORT):
            with self.subTest(report=report.name):
                page, errors, _ = self.open_page(report.as_uri())
                page.evaluate("async () => { await fgSwitchView('timeline'); }")
                original = page.evaluate('JSON.stringify(fgData.read("tlData"))')
                indices = page.evaluate('''() => {
                    const data = fgData.read('tlData'), base = data.preempt_base || 0;
                    return [false, true].map(disabled => data.cols.flags.findIndex(flags =>
                        (flags & (1 << 15)) && !(flags & (1 << 17)) &&
                        ((((flags >> 7) & 15) > base) === disabled)));
                }''')
                for index, disabled in zip(indices, (False, True)):
                    self.assertGreaterEqual(index, 0)
                    page.evaluate("index => fgView('timeline').probe().select(index)", index)
                    flags = page.locator('.tl-call-facts > .k').filter(has_text='flags')
                    value = flags.locator('xpath=following-sibling::span[1]').inner_text()
                    self.assertIn('preempt ', value)
                    self.assertNotIn('baseline', value)
                    self.assertNotIn('preemptible', value)
                    badge = page.locator('.tl-slice-head .tl-pill').filter(has_text='preempt off')
                    self.assertEqual(badge.count(), int(disabled))
                    if disabled:
                        self.assertIn('(inferred)', badge.get_attribute('title'))
                    self.assertNotIn('baseline', ' '.join(page.locator('.tl-note').all_text_contents()))
                self.assertEqual(page.evaluate('JSON.stringify(fgData.read("tlData"))'), original)
                self.assertEqual(errors, [])

    def test_published_samples_toggle_events_without_changing_calls_or_evidence(self):
        for report, rows, events in ((ROOT / 'sample.html', 739, 10), (REPORT, 1504, 74)):
            with self.subTest(report=report.name):
                page, errors, _ = self.open_page(report.as_uri())
                page.evaluate("async () => { await fgSwitchView('text'); }")
                before = page.evaluate('''() => ({
                    data:JSON.stringify(fgData.read('tlData')),
                    functions:Array.from(document.querySelectorAll('#content .line-container[data-func]'))
                        .filter(row => row.style.display !== 'none').map(row => row.dataset.lineNumber)
                })''')
                self.assertEqual(page.locator('#content .line-container').count(), rows)
                self.assertEqual(page.locator('[data-trace-event="1"]:visible').count(), events)
                button = page.locator('#textEventsBtn')
                button.focus()
                button.press('Space')
                self.assertEqual(button.inner_text(), 'Events: hidden')
                self.assertEqual(page.locator('[data-trace-event="1"]:visible').count(), 0)
                after = page.evaluate('''() => ({
                    data:JSON.stringify(fgData.read('tlData')),
                    functions:Array.from(document.querySelectorAll('#content .line-container[data-func]'))
                        .filter(row => row.style.display !== 'none').map(row => row.dataset.lineNumber)
                })''')
                self.assertEqual(before, after)
                self.assertEqual(page.locator('#content .line-container').count(), rows)
                button.press('Enter')
                self.assertEqual(button.inner_text(), 'Events: shown')
                self.assertEqual(page.locator('[data-trace-event="1"]:visible').count(), events)
                self.assertEqual(errors, [])

    def test_published_read_paths_share_one_inline_context_without_losing_recorded_calls(self):
        for report in (ROOT / 'sample.html', REPORT):
            with self.subTest(report=report.name):
                page, errors, _requests = self.open_page(report.as_uri())
                page.get_by_role('button', name='Timeline', exact=True).click()
                inline_toggle = page.get_by_role('button', name='Inline frames', exact=True)
                inline_toggle.click()
                self.assertEqual(inline_toggle.get_attribute('aria-pressed'), 'true')
                snapshot = page.evaluate("JSON.stringify(fgData.read('tlData'))")
                search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
                search.fill('^new_sync_read$')
                search.press('Enter')
                self.assertEqual(page.locator('#tlSearchStatus').text_content(), '0 calls')
                search.fill('^filemap_read$')
                search.press('Enter')
                page.locator('.tl-cs > summary').filter(has_text='Shared return-site source').wait_for(state='visible')
                static_badge = page.locator('.tl-detail .tl-pill').filter(has_text='tail jump (static)')
                kernel_only = report.name == 'sample.html'
                self.assertEqual(static_badge.count(), int(kernel_only))
                if kernel_only:
                    self.assertIn('actual branch site not captured', page.locator('.tl-tail-note').last.inner_text())
                entry_line = 39 if kernel_only else 83
                calls = ('ext4_file_read_iter', 'generic_file_read_iter', 'filemap_read')
                entry_lines = range(entry_line - 2, entry_line + 1)
                with page.expect_download() as downloaded:
                    page.get_by_role('button', name='Export stack CSV', exact=True).click()
                with downloaded.value.path().open(encoding='utf-8-sig', newline='') as exported:
                    csv_rows = list(csv.DictReader(exported))
                inline_row, = [row for row in csv_rows if row['function'] == 'new_sync_read']
                self.assertEqual((inline_row['kind'], inline_row['source_file'], inline_row['source_line']),
                                 ('inline', 'fs/read_write.c', '493'))
                for field in ('recorded_slice_index', 'trace_line', 'exit_trace_line',
                              'duration_ns', 'self_ns', 'start_ns', 'end_ns'):
                    self.assertEqual(inline_row[field], '', field)
                stack_window = csv_rows[csv_rows.index(inline_row) + 1:][:len(calls)]
                self.assertEqual([(row['function'], row['kind'], row['trace_line'], row['call_site'])
                                  for row in stack_window],
                                 [(call, 'traced', str(line), 'vfs_read+0x208/0x330')
                                  for call, line in zip(calls, entry_lines)])
                self.assertEqual(len({row['recorded_slice_index'] for row in stack_window} - {''}), len(calls))
                context_owner = stack_window[0]['recorded_slice_index']
                self.assertEqual([row['source_context_owner_slice_index'] for row in stack_window],
                                 [context_owner] * len(calls))
                self.assertEqual([row['source_context_basis'] for row in stack_window],
                                 ['recorded_return_site', 'shared_recorded_return_site',
                                  'shared_recorded_return_site'])

                inline_toggle.click()
                self.assertEqual(inline_toggle.get_attribute('aria-pressed'), 'false')
                stack_names = page.locator('[data-context-list=stack] .tl-code-symbol').all_text_contents()
                self.assertEqual(stack_names.count('new_sync_read'), 1)
                self.assertTrue(all(call in stack_names for call in calls))
                with page.expect_download() as downloaded_hidden:
                    page.get_by_role('button', name='Export stack CSV', exact=True).click()
                with downloaded_hidden.value.path().open(encoding='utf-8-sig', newline='') as exported:
                    self.assertEqual(list(csv.DictReader(exported)), csv_rows)
                inline_toggle.click()

                selected = stack_window[-1]
                if kernel_only:
                    self.assertEqual((selected['relationship'], selected['relationship_basis']),
                                     ('tail_jump_evidence', 'supplied_binary_static'))
                else:
                    self.assertNotEqual(selected['relationship'], 'tail_jump_evidence')
                expected_exit, expected_pid = ('57', '613') if kernel_only else ('668', '9416')
                self.assertEqual((selected['exit_trace_line'], selected['pid'], selected['return']),
                                 (expected_exit, expected_pid, '4096'))
                entry_url = report.as_uri() + '#L' + selected['trace_line']
                receiver, receiver_errors, _receiver_requests = self.open_page(entry_url)
                for field, marker in (
                    ('trace_line', '218.282940' if kernel_only else '88351.489548861'),
                    ('exit_trace_line', 'ret=4096' if kernel_only else 'return 4096'),
                ):
                    anchor = '#L' + selected[field]
                    receiver.goto(report.as_uri() + anchor)
                    highlighted = receiver.locator(anchor + '.keyboard-selected')
                    highlighted.wait_for(state='visible')
                    raw = highlighted.inner_text()
                    self.assertIn(selected['function'], raw)
                    self.assertRegex(raw, rf"\b{selected['pid']}\b")
                    self.assertIn(marker, raw)
                self.assertEqual(receiver_errors, [])

                page.locator('.tl-detail').get_by_role('button', name=f'line {entry_line}', exact=True).click()
                for line, call in zip(entry_lines, calls):
                    raw = page.locator(f'#L{line}').inner_text()
                    self.assertIn(call, raw)
                    self.assertIn('vfs_read+0x208/0x330', raw)
                page.get_by_role('button', name='Timeline', exact=True).click()
                result = page.evaluate('''() => {
                    const model = fgView('timeline').probe();
                    const frames = model.SYN.map((frame,offset) => ({frame,index:model.N+offset}))
                        .filter(({frame}) => frame.chain?.[frame.k][0] === 'new_sync_read');
                    const calls = ['ext4_file_read_iter','generic_file_read_iter','filemap_read']
                        .map(name => Array.from(model.sName).slice(0,model.N).findIndex(index => model.S[index] === name));
                    return {frames:frames.map(({index}) => index),calls};
                }''')
                self.assertEqual(len(result['frames']), 1)
                self.assertTrue(all(index >= 0 for index in result['calls']))
                names = page.locator('[data-context-list=stack] .tl-code-symbol').all_text_contents()
                self.assertEqual(names.count('new_sync_read'), 1)
                for name in calls:
                    self.assertIn(name, names)
                for name in ('generic_file_read_iter', 'filemap_read'):
                    row = page.locator('[data-context-list=stack] [data-context-kind=traced]').filter(
                        has=page.locator('.tl-code-symbol', has_text=name))
                    self.assertEqual(row.locator('.tl-tail-tag').count(), int(kernel_only))
                page.evaluate("index => fgView('timeline').probe().select(index)", result['frames'][0])
                page.locator('.tl-cs .source-line').first.wait_for(state='attached')
                self.assertEqual(page.locator('.tl-cs .src-frame[open] summary b').all_text_contents(), ['new_sync_read'])
                self.assertEqual(page.evaluate("JSON.stringify(fgData.read('tlData'))"), snapshot)
                self.assertEqual(errors, [])

    def test_offline_report_timeline_text_filter_fold_and_source(self):
        page, errors, requests = self.open_page(REPORT.as_uri(), dpr=1.25)
        page.get_by_role('button', name='Timeline', exact=True).click()
        page.locator('.tl-space-key', has_text='User → kernel').wait_for(state='visible')
        point, painted = page.evaluate('''async () => {
            const timeline = fgView('timeline'), model = timeline.probe();
            const index = Array.from({length: model.N}, (unused, candidate) => candidate)
                .find(candidate => model.nameOf(candidate) === '__x64_sys_sendto');
            const canvas = document.querySelector('.tl-canvas'), context = canvas.getContext('2d');
            const original = context.fillRect, strokes = [];
            context.fillRect = function (left, top, width, height) {
                if (this.fillStyle === '#5b6573' && height === 1 / devicePixelRatio) strokes.push([left, width]);
                return original.call(this, left, top, width, height);
            };
            try {
                timeline.draw();
                await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
            } finally { context.fillRect = original; }
            const [start, end] = model.view(), scale = canvas.clientWidth / (end - start);
            const left = (model.sStart[index] - start) * scale;
            const width = (model.sEnd[index] - model.sStart[index]) * scale;
            const painted = strokes.some(([strokeLeft, strokeWidth]) =>
                Math.abs(strokeLeft - left) < 2 && Math.abs(strokeWidth - width) < 2);
            return [model.xyOf(index), painted];
        }''')
        self.assertTrue(painted, 'Expected a one-device-pixel boundary spanning the recorded sendto root')
        page.mouse.click(*point)
        stack = page.locator('[data-context-list=stack]')
        divider = stack.locator('[data-space-boundary=user-kernel]', has_text='do_syscall_x64')
        divider.wait_for(state='visible')
        self.assertEqual(divider.evaluate('row => getComputedStyle(row).borderTopWidth'), '1px')
        self.assertEqual(divider.locator('.tl-stack-space').inner_text(), 'K')
        self.assertEqual(divider.get_attribute('data-context-kind'), 'inline')
        self.assertEqual(divider.evaluate('row => row.previousElementSibling.querySelector(".tl-stack-space").textContent'), 'U')
        arguments = page.locator('.k:text-is("args (BTF)") + .v')
        self.assertEqual(arguments.inner_text().splitlines()[0].count('='), 1)
        self.assertTrue(arguments.inner_text().startswith('__unused=0x'))
        raw_slots = arguments.locator('details:has(summary:text-is("Raw argument slots"))')
        self.assertEqual(raw_slots.get_attribute('open'), None)
        self.assertEqual(raw_slots.text_content().count(', '), 5)
        returned = page.locator('.k:text-is("return (BTF)") + .v')
        self.assertEqual(returned.locator(':scope > .tl-code-number').inner_text(), '512')
        self.assertEqual(page.locator('.k:text-is("raw return")').count(), 0)
        return_evidence = returned.locator('.tl-return-evidence')
        self.assertIsNone(return_evidence.get_attribute('open'))
        self.assertFalse(return_evidence.locator('.tl-code-raw').is_visible())
        return_evidence.locator('summary').click()
        self.assertEqual(return_evidence.locator('.tl-code-raw').inner_text(), '0x200')
        stack.locator('.tl-source-open', has_text='demo_mixed.c:33').click()
        page.locator('.tl-cs > summary').scroll_into_view_if_needed()
        page.locator('.tl-cs-src .current-line', has_text='return dispatch_datagram').wait_for(state='visible')
        page.evaluate('''() => {
            const model = fgView('timeline').probe();
            const index = Array.from({length: model.N}, (unused, candidate) => candidate)
                .find(candidate => model.nameOf(candidate) === 'dispatch_datagram');
            model.select(index);
        }''')
        page.locator('.k', has_text='user args').wait_for(state='visible')
        self.assertIn('512', page.locator('.k:has-text("user args") + .v').inner_text())
        self.assertEqual(page.locator('.k:has-text("user return") + .v').inner_text(), '512')
        self.assertEqual(page.get_by_text('BH off', exact=True).count(), 0)
        data = helpers.json_script(REPORT.read_text(encoding='utf-8'), 'tlData')
        irq_bh = next(index for index, flags in enumerate(data['cols']['flags'])
                      if flags & timeline.F_IRQOFF and flags & timeline.F_BHOFF)
        page.evaluate('index => fgView("timeline").probe().select(index)', irq_bh)
        page.locator('.tl-pill').get_by_text('BH off', exact=True).wait_for(state='visible')
        page.locator('.tl-pill').get_by_text('irqs off', exact=True).wait_for(state='visible')

        page.get_by_role('button', name='Text', exact=True).click()
        marker = page.locator('#content [data-boundary=user-kernel][data-func=__x64_sys_sendto] .trace-space')
        dispatch = page.locator('#content .fold-entry[data-func=dispatch_datagram]')
        self.assertIn('512', dispatch.inner_text())
        self.assertIn('recorded address 0x', dispatch.inner_text())
        self.assertEqual(marker.inner_text().strip(), 'K')
        self.assertEqual(marker.evaluate('tag => getComputedStyle(tag).borderBottomWidth'), '1px')
        main = page.locator('#content .fold-entry[data-space=user][data-func=main] .fold-icon')
        main.click()
        marker.wait_for(state='hidden')
        main.click()
        marker.wait_for(state='visible')
        page.locator('#filterInput').fill('space:user')
        page.locator('#filterInput').press('Enter')
        marker.wait_for(state='hidden')
        self.assertGreater(page.locator('.line-container[data-space=user]:visible').count(), 0)
        self.assertEqual(page.locator('.line-container[data-space=kernel]:visible').count(), 0)
        page.locator('#filterInput').fill('space:kernel AND irqs:^d$')
        page.locator('#filterInput').press('Enter')
        irq_rows = page.locator('#content .line-container:is([data-irqs=d],[data-irqs=D]):visible')
        irq_rows.first.wait_for(state='visible')
        self.assertEqual(page.locator('.line-container[data-space=user]:visible').count(), 0)
        self.assertEqual(page.locator('.line-container[data-space=kernel]:visible').count(), irq_rows.count())
        self.assertEqual(errors, [])
        self.assertEqual(requests, [REPORT.as_uri()])

    def test_timeline_only_walkthrough_keeps_source_without_restoring_text(self):
        def recipe(filename):
            block, = [block for block in shell_blocks(ROOT / 'docs' / filename) if 'timeline-positions.html' in block]
            return block

        commands = recipe('viewer.md')
        self.assertEqual(commands, recipe('viewer.cn.md'))
        with tempfile.TemporaryDirectory(prefix='fg-timeline-source-docs-') as directory:
            for command in commands.replace('\\\n', '').splitlines():
                launcher, *arguments = shlex.split(command)
                self.assertEqual(launcher, 'fgreport')
                output = arguments.index('-o') + 1
                report = Path(directory) / arguments[output]
                arguments[output] = str(report)
                with self.subTest(report=report.name):
                    result = subprocess.run([str(ROOT / launcher), *arguments], cwd=ROOT, text=True,
                                            capture_output=True, timeout=30)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    page, errors, requests = self.open_page(report.as_uri())
                    search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
                    search.fill('^receive_frame$')
                    search.press('Enter')
                    search.press('Enter')
                    self.assertEqual(page.locator('#tlSearchStatus').text_content(), '2 / 2 calls')
                    detail = page.locator('.tl-detail')
                    self.assertIn('demo_mixed.c:49', detail.inner_text())
                    excerpt = detail.locator('.tl-cs')
                    if '--keep-source' in arguments:
                        excerpt.locator('summary', has_text=re.compile('User call site source', re.I)).scroll_into_view_if_needed()
                        excerpt.locator('.current-line', has_text='MSG_DONTWAIT').wait_for()
                    else:
                        self.assertEqual(excerpt.count(), 0)
                    detail.locator('[data-call-actions]').click()
                    self.assertTrue(page.get_by_role('menuitem', name='Open in Text').is_disabled())
                    page.get_by_text('Text view is not included in this report.', exact=True).wait_for(state='visible')
                    page.keyboard.press('Escape')
                    detail.get_by_role('button', name='line 1439', exact=True).click()
                    page.locator('.tl-toast.show', has_text='no text view (trace line 1439)').wait_for()
                    self.assertEqual(errors, [])
                    self.assertEqual(requests, [report.as_uri()])

    def test_offline_kernel_entry_links_and_excerpts_in_both_views(self):
        page, errors, requests = self.open_page(REPORT.as_uri())
        page.get_by_role('button', name='Timeline', exact=True).click()
        line = page.evaluate('''() => {
            const model = fgView('timeline').probe();
            const index = Array.from({length: model.N}, (unused, candidate) => candidate)
                .find(candidate => model.nameOf(candidate) === '__x64_sys_sendto');
            model.select(index);
            return fgData.read('tlData').cols.line[index];
        }''')
        summary = page.locator('.tl-cs > summary', has_text='Call site source')
        summary.wait_for(state='visible')
        page.locator('.tl-cs > summary').scroll_into_view_if_needed()
        page.locator('.tl-cs-src .current-line', has_text='regs->ax = x64_sys_call').wait_for(state='visible')
        source = page.locator('[data-context-list=stack] [data-context-kind=traced]', has_text='__x64_sys_sendto').locator('.tl-context-source a')
        self.assertEqual(source.get_attribute('href'), 'https://github.com/torvalds/linux/blob/v7.4-rc2/net/socket.c#L2286')
        self.assertIn('function entry, not the calling line', source.get_attribute('title'))
        callsite_url = 'https://github.com/torvalds/linux/blob/v7.4-rc2/arch/x86/entry/syscall_64.c#L61'
        excerpt_link = page.locator('.tl-cs-src .src-call summary a.src-at')
        self.assertEqual(excerpt_link.get_attribute('href'), callsite_url)
        callsite_link = page.locator('.tl-cs-at [data-callsite-position]')
        self.assertEqual(callsite_link.get_attribute('href'), callsite_url)
        self.assertIn('do_syscall_64+0xb7/0x580', page.locator('.k:text-is("caller site") + .v').inner_text())
        self.assertEqual(page.locator('.k:has-text("return address")').count(), 0)
        self.assertEqual(page.evaluate('line => fgData.read("tlData").uftrace.kernel_details[String(line)].retaddr', line),
                         '0xffffffff82129117')
        page.context.route('https://github.com/torvalds/linux/**', lambda route: route.fulfill(
            status=200, content_type='text/html', body='<title>Kernel source</title>'))
        for link in (source, excerpt_link, callsite_link):
            expected = link.get_attribute('href')
            with page.expect_popup() as opened:
                link.click()
            popup = opened.value
            popup.wait_for_load_state()
            self.assertEqual(popup.url, expected)
            popup.close()
        self.assertEqual(page.locator('.tl-cs-at [data-callsite-position]').count(), 1)
        page.get_by_role('button', name='Text', exact=True).click()
        entry = page.locator(f'#L{line}')
        self.assertEqual(entry.locator('a.func-name-link').get_attribute('href'), source.get_attribute('href'))
        entry.click()
        self.assertIn('do_syscall_64+0xb7/0x580', entry.inner_text())
        page.locator('.expanded-content:visible .current-line', has_text='regs->ax = x64_sys_call').wait_for(state='visible')
        self.assertEqual(errors, [])
        self.assertEqual(requests, [REPORT.as_uri()])

    def test_offline_open_arguments_and_caller_offsets_are_readable(self):
        page, errors, requests = self.open_page(REPORT.as_uri())
        page.get_by_role('button', name='Timeline', exact=True).click()
        for occurrence, filename, flags, offset in ((0, 'input.bin', '0', '73'), (1, 'output.bin', '1', '8c')):
            page.evaluate('''occurrence => {
                const model = fgView('timeline').probe();
                const indices = Array.from({length: model.N}, (unused, index) => index)
                    .filter(index => model.nameOf(index) === 'open');
                model.select(indices[occurrence]);
            }''', occurrence)
            detail = page.locator('.tl-detail')
            self.assertEqual(detail.locator('.tl-argument').all_text_contents(), [
                f'pathname="/tmp/funcgraph-btf-values.OBCDn1/{filename}",', f'flags={flags}'])
            self.assertIn(f'main+0x{offset}/0x196', detail.locator('.k:text-is("caller site") + .v').inner_text())
            self.assertNotIn('offset unavailable', detail.inner_text())
            self.assertEqual(detail.locator('.k:text-is("raw argument bytes")').count(), 0)
            self.assertEqual(detail.locator('.k:text-is("caller return")').count(), 0)
            raw = detail.get_by_text('Original argument bytes', exact=True)
            self.assertFalse(raw.locator('..').evaluate('element => element.open'))
            raw.click()
            self.assertIn('uftrace built-in prototypes', detail.inner_text())
        self.assertEqual(errors, [])
        self.assertEqual(requests, [REPORT.as_uri()])

    def test_offline_named_kernel_arguments_and_distinct_user_call_sites(self):
        page, errors, requests = self.open_page(REPORT.as_uri())
        page.get_by_role('button', name='Timeline', exact=True).click()
        for occurrence, number in enumerate((47, 49)):
            line = page.evaluate('''occurrence => {
                const model = fgView('timeline').probe();
                const indices = Array.from({length: model.N}, (unused, candidate) => candidate)
                    .filter(candidate => model.nameOf(candidate) === 'receive_frame');
                model.select(indices[occurrence]);
                return fgData.read('tlData').cols.line[indices[occurrence]];
            }''', occurrence)
            page.locator('.tl-cs > summary', has_text='User call site source').scroll_into_view_if_needed()
            self.assertIn(f'demo_mixed.c:{number}', page.locator('.tl-cs-src [data-source-position]').inner_text())
            stack = page.locator('[data-context-list=stack]')
            caller = stack.locator('[data-context-kind=traced]', has_text='exchange_loopback')
            self.assertIn(f'demo_mixed.c:{number}', caller.locator('.tl-source-open').text_content())
            callee = stack.locator('[data-context-kind=traced]', has_text='receive_frame')
            self.assertIn('demo_mixed.c:36', callee.text_content())
            self.assertEqual(callee.locator('.tl-source-open').count(), 0)
            self.assertEqual(page.locator('.k:has-text("user return") + .v').inner_text(), ('512', '-1')[occurrence])
            page.get_by_role('button', name='Text', exact=True).click()
            entry = page.locator(f'#L{line}')
            entry.click()
            position = page.locator('.expanded-content:visible [data-source-position]',
                                    has_text=f'demo_mixed.c:{number}')
            position.wait_for(state='visible')
            self.assertIn('user call site', position.inner_text())
            page.get_by_role('button', name='Timeline', exact=True).click()
        index = page.evaluate('''() => {
            const model = fgView('timeline').probe();
            const index = Array.from({length: model.N}, (unused, candidate) => candidate)
                .find(candidate => model.nameOf(candidate) === '__sys_sendto');
            model.select(index);
            return index;
        }''')
        arguments = page.locator('.k:has-text("args (BTF)") + .v')
        self.assertIn('len=0x200', arguments.inner_text())
        for name in ('fd', 'buff', 'len', 'flags', 'addr', 'addr_len'):
            self.assertIn(name + '=', arguments.inner_text())
        arguments.get_by_text('Raw argument slots', exact=True).click()
        data = helpers.json_script(REPORT.read_text(encoding='utf-8'), 'tlData')
        raw = data['strings'][data['cols']['args'][index]]
        self.assertIn(raw, arguments.locator('details').inner_text())
        clone = page.evaluate('''() => {
            const model = fgView('timeline').probe();
            const index = Array.from({length: model.N}, (unused, candidate) => candidate)
                .find(candidate => model.nameOf(candidate) === '__napi_poll.constprop.0');
            model.select(index);
            return index;
        }''')
        self.assertIn('n=', arguments.inner_text())
        self.assertIn('repoll=', arguments.inner_text())
        arguments.get_by_text('Raw argument slots', exact=True).click()
        self.assertIn(data['strings'][data['cols']['args'][clone]], arguments.locator('details').inner_text())
        self.assertEqual(errors, [])
        self.assertEqual(requests, [REPORT.as_uri()])

    def test_both_single_space_reports_have_no_dividers(self):
        with TRACE.open(encoding='utf-8') as source:
            metadata, records = uftrace.read_export(source)
        with tempfile.TemporaryDirectory() as directory:
            for space, count in COUNTS.items():
                with self.subTest(space=space):
                    trace = Path(directory) / (space + '.jsonl')
                    report = trace.with_suffix('.html')
                    rows = [metadata] + [record for record in records if record['space'] == space]
                    rows.append({'type': 'end', 'complete': True})
                    trace.write_text(''.join(json.dumps(row) + '\n' for row in rows), encoding='utf-8')
                    generate(trace, report)
                    data = helpers.json_script(report.read_text(encoding='utf-8'), 'tlData')
                    self.assertEqual(data['uftrace']['spaces'], [space])
                    self.assertEqual(data['n'], count)
                    self.assertEqual(invariant_errors(data), [])
                    self.assertFalse(any(flags & timeline.F_BOUNDARY for flags in data['cols']['flags']))
                    page, errors, _requests = self.open_page(report.as_uri())
                    self.assertGreater(page.locator(f'#content [data-space={space}]').count(), 0)
                    self.assertEqual(page.locator('#content [data-boundary]').count(), 0)
                    page.get_by_role('button', name='Timeline', exact=True).click()
                    page.locator('.tl-canvas').wait_for(state='visible')
                    self.assertEqual(page.locator('.tl-space-key').count(), 0)
                    self.assertEqual(errors, [])

    def test_bilingual_pages_links_under_project_prefix(self):
        with tempfile.TemporaryDirectory() as directory:
            assemble(Path(directory) / 'FuncGraph')
            with ThreadingHTTPServer(('127.0.0.1', 0), partial(QuietHandler, directory=directory)) as server:
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    base = f'http://127.0.0.1:{server.server_port}/FuncGraph/'
                    page, errors, _requests = self.open_page(base)

                    def check_doc_link(label, path):
                        link = page.get_by_role('link', name=label, exact=True)
                        self.assertTrue(link.is_visible(), label)
                        self.assertEqual(link.get_attribute('href'), 'https://github.com/pengdonglin137/FuncGraph' + path)

                    self.assertEqual(page.get_by_role('link', name='Open the mixed sample').get_attribute('href'),
                                     'sample_mixed.html')
                    page.get_by_role('link', name='Try the UDP walkthrough', exact=True).click()
                    page.wait_for_url(base + '#mixed-sample')
                    self.assertTrue(page.get_by_role('heading', name='User → kernel: follow a UDP send').is_visible())
                    self.assertEqual(page.get_by_role('link', name='Open the mixed report for this walkthrough')
                                     .get_attribute('href'), 'sample_mixed.html')
                    check_doc_link('Check the return and what the boundary proves',
                                   '/blob/master/docs/examples.md#follow-a-udp-send-from-user-to-kernel')
                    check_doc_link('Examples by task', '/blob/master/docs/examples.md#choose-a-starting-point')
                    page.get_by_role('link', name='Follow a worked example', exact=True).click()
                    page.wait_for_url(base + '#walkthroughs')
                    self.assertTrue(page.get_by_role('heading', name='Try a real analysis task').is_visible())
                    check_doc_link('Read the timing breakdown', '/blob/master/docs/examples.md#go-from-elapsed-time-to-evidence')
                    check_doc_link('compare measured and corrected durations',
                                   '/blob/master/docs/examples.md#compare-measured-and-corrected-durations')
                    check_doc_link('Follow the wait chain', '/blob/master/docs/examples.md#read-an-off-cpu-wait')
                    check_doc_link('check the raw events in Text', '/blob/master/docs/examples.md#verify-the-wait-in-text')
                    check_doc_link('Trace the error to its caller', '/blob/master/docs/examples.md#trace-a-return-to-its-caller')
                    check_doc_link('Read calls and durations in Compare',
                                   '/blob/master/docs/examples.md#read-calls-and-durations-in-compare')
                    self.assertEqual(page.get_by_role('link', name='Open the sample comparison').get_attribute('href'),
                                     'sample_compare.html')
                    page.get_by_role('link', name='Open an existing file', exact=True).click()
                    page.wait_for_url(base + '#existing-file')
                    self.assertTrue(page.get_by_role('heading', name='What do you already have?').is_visible())
                    check_doc_link('fgview capture.report --open', '/blob/master/docs/viewer.md#usage')
                    check_doc_link('See input requirements',
                                   '/blob/master/README.md#already-have-a-trace-generate-a-report-directly')
                    check_doc_link('convert it with your installed wheel and decoder', '/blob/master/docs/raw-input.md#quick-start')
                    page.get_by_role('link', name='open it in KernelShark', exact=True).click()
                    page.wait_for_url(base + '#desktop')
                    self.assertTrue(page.get_by_role('heading', name='Open a trace-cmd recording in KernelShark').is_visible())
                    check_doc_link('check whether Qt is bundled',
                                   '/blob/master/integrations/kernelshark/preview-guide.en.md#check-whether-your-archive-bundles-qt')
                    check_doc_link('Import the entire directory',
                                   '/blob/master/docs/uftrace.md#open-a-recording-you-already-have')
                    check_doc_link('Check the recording header', '/blob/master/README.md#identify-an-unfamiliar-recording')
                    check_doc_link('Find a slow call in this sample', '/blob/master/docs/examples.md#find-a-slow-call-in-a-time-range')
                    page.get_by_role('link', name='Record a trace').click()
                    page.wait_for_url(base + '#quick-start')
                    self.assertTrue(page.get_by_role('heading', name='Record a trace and open your report').is_visible())
                    self.assertTrue(page.locator('#mixed-sample img').evaluate('img => img.complete && img.naturalWidth > 0'))
                    self.assertTrue(page.locator('#kernel-sample img').evaluate('img => img.complete && img.naturalWidth > 0'))
                    page.get_by_role('link', name='中文', exact=True).click()
                    self.assertEqual(page.locator('html').get_attribute('lang'), 'zh-CN')
                    page.set_viewport_size({'width': 320, 'height': 820})
                    page.get_by_role('link', name='跟着示例做分析', exact=True).click()
                    page.wait_for_url(base + '#walkthroughs')
                    self.assertTrue(page.get_by_role('heading', name='挑一个问题，动手分析').is_visible())
                    self.assertFalse(page.get_by_role('heading', name='Try a real analysis task').is_visible())
                    check_doc_link('读懂耗时拆分', '/blob/master/docs/examples.cn.md#从总耗时找到证据')
                    check_doc_link('对照实测耗时与扣开销后的估算', '/blob/master/docs/examples.cn.md#对照实测耗时和修正估算')
                    check_doc_link('沿等待链核对', '/blob/master/docs/examples.cn.md#读懂一次-off-cpu-等待')
                    check_doc_link('到 Text 核对原始事件', '/blob/master/docs/examples.cn.md#在-text-核对等待边界')
                    check_doc_link('沿调用链核对错误返回', '/blob/master/docs/examples.cn.md#沿错误链核对返回值')
                    check_doc_link('读 Compare 的次数和耗时', '/blob/master/docs/examples.cn.md#读-compare-的次数和耗时')
                    page.get_by_role('link', name='打开已有文件', exact=True).click()
                    page.wait_for_url(base + '#existing-file')
                    self.assertTrue(page.get_by_role('heading', name='你手头是哪种文件？').is_visible())
                    self.assertFalse(page.get_by_role('heading', name='What do you already have?').is_visible())
                    self.assertTrue(page.evaluate('document.documentElement.scrollWidth === window.innerWidth'))
                    check_doc_link('按任务选用例', '/blob/master/docs/examples.cn.md#选择一个起点')
                    check_doc_link('fgview capture.report --open', '/blob/master/docs/viewer.cn.md#使用')
                    check_doc_link('查看输入要求', '/blob/master/README.cn.md#已有记录直接生成报告')
                    check_doc_link('用已安装的 wheel 和解码器转成 HTML', '/blob/master/docs/raw-input.cn.md#使用方法')
                    page.get_by_role('link', name='用 KernelShark 打开', exact=True).click()
                    page.wait_for_url(base + '#desktop')
                    self.assertTrue(page.get_by_role('heading', name='在 KernelShark 中打开 trace-cmd 记录').is_visible())
                    check_doc_link('核对是否自带 Qt',
                                   '/blob/master/integrations/kernelshark/preview-guide.md#检查手头的包是否自带-qt')
                    self.assertEqual(shlex.split(page.locator('#desktop pre').inner_text()),
                                     ['./start', '--no-preset', '--', '/path/to/trace.dat'])
                    check_doc_link('导入整个目录', '/blob/master/docs/uftrace.cn.md#打开已有记录')
                    check_doc_link('检查记录的文件头', '/blob/master/README.cn.md#识别来源不明的记录')
                    check_doc_link('从一段时间里找出慢调用', '/blob/master/docs/examples.cn.md#在一段时间内找慢调用')
                    self.assertTrue(page.get_by_role('heading', name='录制 trace 并打开报告').is_visible())
                    page.set_viewport_size({'width': 1600, 'height': 900})
                    page.get_by_role('link', name='打开纯内核报告看耗时', exact=True).click()
                    page.wait_for_url(base + 'sample.html')
                    page.get_by_role('button', name='Timeline', exact=True).click()
                    search = page.get_by_role('textbox', name='Search traced function names (regular expression)')
                    search.fill('^__x64_sys_sendto$')
                    search.press('Enter')
                    timing = page.locator('.tl-sec', has_text='Where the time went (73.43 us measured)')
                    timing.wait_for()
                    self.assertEqual(page.locator('#tlSearchStatus').text_content(), '1 / 1 calls')
                    legend = page.locator('.tl-detail .an-bd-legend')
                    self.assertIn('own code 877 ns', ' '.join(legend.inner_text().split()))
                    page.go_back()
                    page.get_by_role('link', name='打开混合报告看等待', exact=True).click()
                    page.wait_for_url(base + 'sample_mixed.html')
                    for label in ('Timeline', 'Fit trace', 'Tools', 'Tasks'):
                        page.get_by_role('button', name=label, exact=True).click()
                    detail = page.locator('.tl-detail')
                    detail.get_by_role('button', name='Show kworker/7:0 9405').click()
                    point = page.evaluate('''async () => {
                        await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
                        const data = fgData.read('tlData');
                        const wait = data.offcpu.find(record => data.tasks[record[0]].pid === 9405);
                        return fgView('timeline').probe().offXY(wait);
                    }''')
                    page.mouse.click(*point)
                    detail.get_by_text('Switch-out → wakeup · 239.9 ms', exact=True).wait_for()
                    wait_row = detail.get_by_role('table', name='Wait chain', exact=True).locator('tbody')
                    self.assertIn('14.69 us CPU 7', ' '.join(wait_row.inner_text().split()))
                    page.go_back()
                    page.get_by_role('link', name='打开混合报告看错误', exact=True).click()
                    page.wait_for_url(base + 'sample_mixed.html')
                    for label in ('Timeline', 'Tools'):
                        page.get_by_role('button', name=label, exact=True).click()
                    analysis = page.get_by_role('group', name='Timeline analysis', exact=True)
                    analysis.get_by_role('button', name='Errors', exact=True).click()
                    group = detail.get_by_role('row').filter(has_text='udp_recvmsg')
                    group.wait_for(state='visible')
                    self.assertEqual(group.get_by_role('cell').all_text_contents()[:3],
                                     ['recvfrom', 'udp_recvmsg', '-11 EAGAIN'])
                    page.go_back()
                    page.get_by_role('link', name='打开对比样例', exact=True).click()
                    page.wait_for_url(base + 'sample_compare.html')
                    page.get_by_role('button', name='Compare', exact=True).click()
                    compare_search = page.get_by_role('textbox', name='Filter function names by regular expression')
                    compare_search.fill('^__mark_inode_dirty$')
                    compare_search.press('Enter')
                    row = page.locator('.cmp-table tbody tr')
                    row.locator('td[title="__mark_inode_dirty"]').wait_for()
                    cells = row.locator('td').all_inner_texts()
                    self.assertEqual(cells[1:4], ['1', '2', '+1'])
                    self.assertEqual(cells[7:9], ['21.8 us', '23.3 us'])
                    self.assertEqual(cells[10:12], ['21.8 us', '11.6 us'])
                    page.go_back()
                    page.get_by_role('link', name='跟着示例追踪 UDP 发送', exact=True).click()
                    page.wait_for_url(base + '#mixed-sample')
                    self.assertTrue(page.get_by_role('heading', name='从用户态到内核态：追踪一次 UDP 发送').is_visible())
                    check_doc_link('核对返回值和边界能说明什么',
                                   '/blob/master/docs/examples.cn.md#沿一次-udp-发送从用户态追到内核')
                    page.get_by_role('link', name='打开本练习的混合报告', exact=True).click()
                    page.wait_for_url(base + 'sample_mixed.html')
                    page.get_by_role('button', name='Timeline', exact=True).click()
                    search.fill('^dispatch_datagram$')
                    search.press('Enter')
                    detail.locator('.tl-cs > summary', has_text='User call site source').wait_for(state='visible')
                    self.assertIn('length=512', detail.locator('.k:text-is("user args") + .v').inner_text())
                    self.assertEqual(detail.locator('.k:text-is("user return") + .v').inner_text(), '512')
                    search.fill('^__x64_sys_sendto$')
                    search.press('Enter')
                    stack = detail.locator('[data-context-list=stack]')
                    boundary = stack.locator('[data-space-boundary=user-kernel]')
                    boundary.wait_for(state='visible')
                    self.assertIn('sendto', boundary.evaluate('row => row.previousElementSibling.innerText'))
                    self.assertEqual(boundary.evaluate(
                        'row => row.previousElementSibling.querySelector(".tl-stack-space").textContent'), 'U')
                    self.assertEqual(boundary.locator('.tl-stack-space').inner_text(), 'K')
                    detail.get_by_role('button', name='line 991', exact=True).click()
                    entry = page.locator('#L991.keyboard-selected')
                    entry.wait_for(state='visible')
                    self.assertIn('__x64_sys_sendto', entry.inner_text())
                    self.assertIn('9416', entry.inner_text())
                    self.assertEqual(entry.locator('.trace-space').evaluate(
                        'tag => getComputedStyle(tag).borderBottomWidth'), '1px')
                    page.get_by_role('button', name='Timeline', exact=True).click()
                    kernel_return = detail.locator('.k:text-is("return (BTF)") + .v')
                    kernel_return.get_by_text('Original return bits', exact=True).click()
                    self.assertEqual(kernel_return.locator('.tl-code-raw').inner_text(), '0x200')
                    detail.get_by_role('button', name='line 1350', exact=True).click()
                    returned = page.locator('#L1350.keyboard-selected')
                    returned.wait_for(state='visible')
                    self.assertIn('__x64_sys_sendto', returned.inner_text())
                    self.assertIn('return 512', returned.inner_text())
                    self.assertEqual(errors, [])
                finally:
                    server.shutdown()
                    thread.join()
