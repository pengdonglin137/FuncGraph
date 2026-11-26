#!/usr/bin/env python3
"""Compare the first Timeline redraw after reversible CPU and depth changes."""
import argparse
import hashlib
import json
from pathlib import Path
import re
from statistics import median
import tempfile

from playwright.sync_api import sync_playwright


def fixture(template, destination, groups):
    html = template.read_text(encoding='utf-8')
    match = re.search(r'(<script type="application/json" id="tlData">)(.*?)(</script>)', html, re.S)
    if not match:
        raise ValueError('Expected a single-file Timeline report: ' + str(template))
    data = json.loads(match[2])
    count = groups * 3
    data.update(n=count, mode='abs', strings=['root', 'child', 'leaf'],
                tasks=[dict(pid=42, comm='worker', kind=0, cpu=0)],
                errs=[], chains=[], resched=[], irqoff=[], sections=[], atomic=[], inline={}, sources={},
                overhead=None, offcpu=[], wakeups=[], lost=[], initial_range='fit')
    for field in ('uftrace', 'tail_calls', 'kvm', 'process_events', 'initial_cpu', 'initial_depth', 'initial_call'):
        data.pop(field, None)
    offsets = [960, 20, 20] * groups
    offsets[0] = 0
    data['cols'] = dict(task=[0] * count, depth=[0, 1, 2] * groups, start=offsets,
                        dur=[180, 120, 20] * groups, name=[0, 1, 2] * groups,
                        parent=[parent for base in range(0, count, 3) for parent in (-1, base, base + 1)],
                        line=list(range(1, count + 1)), flags=[0] * count,
                        cpu=[group % 8 for group in range(groups) for _ in range(3)])
    destination.write_text(html[:match.start(2)] + json.dumps(data, separators=(',', ':')) + html[match.end(2):],
                           encoding='utf-8')


def measure(browser, path, groups, frames):
    page = browser.new_page(viewport={'width': 1500, 'height': 900})
    errors = []
    page.on('pageerror', lambda error: errors.append(str(error)))
    try:
        page.goto(path.as_uri(), wait_until='load', timeout=60000)
        result = page.evaluate('''async ({groups, frames}) => {
            await fgSwitchView('timeline');
            const probe = fgView('timeline').probe(), raf = window.requestAnimationFrame;
            const settle = () => new Promise(resolve => raf(() => raf(resolve)));
            const change = (picker, value) => new Promise((resolve, reject) => {
                let scheduled = false, dispatch;
                const start = performance.now();
                window.requestAnimationFrame = callback => {
                    if (scheduled) return raf(callback);
                    scheduled = true;
                    return raf(time => {
                        const begin = performance.now();
                        callback(time);
                        resolve({dispatch, frame: performance.now() - begin});
                    });
                };
                try {
                    picker.value = value;
                    picker.dispatchEvent(new Event('change', {bubbles: true}));
                    dispatch = performance.now() - start;
                } finally { window.requestAnimationFrame = raf; }
                if (!scheduled) reject(new Error('Scope change did not request a frame'));
            });
            const cpu = document.querySelector('#tlDisplayCpu'), depth = document.querySelector('#tlDisplayDepth');
            const middle = Math.floor(groups / 2) * 1000, result = {};
            for (const [mode, left, right] of [['narrow', middle - 23000, middle + 23000], ['full', 0, groups * 1000]]) {
                probe.zoomTo(left, right);
                await settle();
                for (let sample = 0; sample <= frames; sample++) {
                    for (const [label, picker, value] of [['cpu', cpu, '3'], ['depth_on_cpu', depth, '0'],
                            ['clear_depth', depth, '-1'], ['clear_cpu', cpu, '-1'],
                            ['depth', depth, '0'], ['clear_all', depth, '-1']]) {
                        const values = await change(picker, value);
                        const record = result[mode + '_' + label] ||= {first: values, samples: []};
                        if (sample) record.samples.push(values);
                        else record.pixels = document.querySelector('.tl-canvas').toDataURL();
                        await settle();
                    }
                }
            }
            return result;
        }''', dict(groups=groups, frames=frames))
        if errors:
            raise RuntimeError('\n'.join(errors))
        for values in result.values():
            values['pixels_sha256'] = hashlib.sha256(values.pop('pixels').encode()).hexdigest()
        return result
    finally:
        page.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reports', nargs='+', type=Path)
    parser.add_argument('--groups', type=int, default=200_000, help='three calls per group, distributed over eight CPUs')
    parser.add_argument('--frames', type=int, default=8, help='warm samples per scope change, after the first')
    args = parser.parse_args()
    if args.groups < 100 or args.frames < 1:
        parser.error('require at least 100 groups and one warm sample')
    results = {}
    with tempfile.TemporaryDirectory(prefix='fg-timeline-scope-') as directory, sync_playwright() as playwright:
        browser = playwright.chromium.launch()
        for index, report in enumerate(args.reports):
            path = Path(directory) / f'scope-{index}.html'
            fixture(report, path, args.groups)
            cases = measure(browser, path, args.groups, args.frames)
            results[str(report)] = {case: dict(first_ms=values['first'],
                                               median_ms={key: median(sample[key] for sample in values['samples'])
                                                          for key in ('dispatch', 'frame')},
                                               pixels_sha256=values['pixels_sha256'])
                                    for case, values in cases.items()}
    print(json.dumps(dict(calls=args.groups * 3, reports=results), indent=2))


if __name__ == '__main__':
    main()
