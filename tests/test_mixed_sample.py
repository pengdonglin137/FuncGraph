"""Validate the published mixed sample and its no-debug-image fallback."""

from collections import Counter
import csv
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import threading
import unittest

import helpers
from fglib import timeline, uftrace
from test_timeline import invariant_errors
from test_uftrace_import import invoke


ROOT = Path(helpers.ROOT)
TRACE = ROOT / 'samples/sample_mixed.jsonl'
REPORT = ROOT / 'sample_mixed.html'
COUNTS = {'user': 25, 'kernel': 689}
PAGE_FILES = {'index.html', 'sample.html', 'sample.png', 'sample_text.png',
              'sample_mixed.html', 'sample_mixed.png', '.nojekyll'}


def generate(trace, report):
    result = invoke('--timeline', '--enable-fold', '--filter', '--highlight-code', '--user-src', ROOT / 'samples',
                    '--report-mode', 'single', '--output', report, trace)
    if result.returncode:
        raise AssertionError(result.stderr)


def assemble(destination):
    subprocess.run(['bash', str(ROOT / 'site/build.sh'), str(destination)],
                   cwd=destination.parent, check=True, capture_output=True)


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

    def test_pages_stage_preserves_both_examples(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / 'pages output'
            assemble(output)
            self.assertEqual({path.name for path in output.iterdir()}, PAGE_FILES)
            for name in PAGE_FILES - {'.nojekyll'}:
                source = ROOT / ({'index.html': 'site/index.html', 'sample_text.png': 'samples/sample_text.png'}
                                 .get(name, name))
                self.assertTrue((output / name).read_bytes() == source.read_bytes(), name)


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
        self.assertEqual(errors, [])

    def test_wait_walkthrough_distinguishes_wake_request_from_readiness(self):
        page, errors, _requests = self.open_page((ROOT / 'sample_mixed.html').as_uri())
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
                page.evaluate("async () => { await fgSwitchView('timeline'); fgView('timeline').probe().inline(true); }")
                snapshot = page.evaluate("JSON.stringify(fgData.read('tlData'))")
                result = page.evaluate('''() => {
                    const model = fgView('timeline').probe();
                    const frames = model.SYN.map((frame,offset) => ({frame,index:model.N+offset}))
                        .filter(({frame}) => frame.chain?.[frame.k][0] === 'new_sync_read');
                    const calls = ['ext4_file_read_iter','generic_file_read_iter','filemap_read']
                        .map(name => Array.from(model.sName).slice(0,model.N).findIndex(index => model.S[index] === name));
                    model.select(calls[2]);
                    return {frames:frames.map(({index}) => index),calls};
                }''')
                self.assertEqual(len(result['frames']), 1)
                self.assertTrue(all(index >= 0 for index in result['calls']))
                names = page.locator('[data-context-list=stack] .tl-code-symbol').all_text_contents()
                self.assertEqual(names.count('new_sync_read'), 1)
                for name in ('ext4_file_read_iter', 'generic_file_read_iter', 'filemap_read'):
                    self.assertIn(name, names)
                for name in ('generic_file_read_iter', 'filemap_read'):
                    row = page.locator('[data-context-list=stack] [data-context-kind=traced]').filter(
                        has=page.locator('.tl-code-symbol', has_text=name))
                    self.assertEqual(row.locator('.tl-tail-tag').count(), 1 if report.name == 'sample.html' else 0)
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
                    self.assertEqual(page.get_by_role('link', name='Open the mixed sample').get_attribute('href'),
                                     'sample_mixed.html')
                    self.assertTrue(page.get_by_role('link', name='Try the KernelShark preview').is_visible())
                    page.get_by_role('link', name='Record a trace').click()
                    page.wait_for_url(base + '#quick-start')
                    self.assertTrue(page.get_by_role('heading', name='Record a trace and open your report').is_visible())
                    self.assertTrue(page.locator('#mixed-sample img').evaluate('img => img.complete && img.naturalWidth > 0'))
                    self.assertTrue(page.locator('#kernel-sample img').evaluate('img => img.complete && img.naturalWidth > 0'))
                    page.get_by_role('link', name='中文', exact=True).click()
                    self.assertEqual(page.locator('html').get_attribute('lang'), 'zh-CN')
                    self.assertTrue(page.get_by_role('link', name='试用 KernelShark 桌面包').is_visible())
                    self.assertTrue(page.get_by_role('heading', name='录制 trace 并打开报告').is_visible())
                    page.get_by_role('link', name='打开纯内核态示例', exact=True).click()
                    page.wait_for_url(base + 'sample.html')
                    page.get_by_role('button', name='Timeline', exact=True).click()
                    page.locator('.tl-canvas').wait_for(state='visible')
                    page.go_back()
                    page.get_by_role('link', name='打开用户态 + 内核态示例', exact=True).click()
                    page.wait_for_url(base + 'sample_mixed.html')
                    page.get_by_role('button', name='Timeline', exact=True).click()
                    page.locator('.tl-space-key', has_text='User → kernel').wait_for(state='visible')
                    self.assertEqual(errors, [])
                finally:
                    server.shutdown()
                    thread.join()
