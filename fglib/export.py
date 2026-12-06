"""--export: analysis results as JSON (everything) or CSV (per-function statistics) for scripts/CI.

JSON layout (durations in ns, times relative to the first event):
    meta        trace, mode, caps, overhead, lost_markers
    functions   [{name, calls, total, self, max, p50, p90, p99, errors, estimated_calls, incomplete_calls}]
    errors      [{origin, top, entry, errno, name, fate, verified, frames, task, pid, start}]
    user_api_failures optional symbol-matched user API hints, separate from kernel chains
    sections    [{kind, duration, task, pid, start, started_in, ended_in, max_depth}]
    sched_latency [{task, pid, start, duration, max_preempt, irqs_off}]
    atomic_sleep  [{function, reasons, parent, task, pid, start}]
    off_cpu     [{task, pid, start, duration, waiting_in, state, preempted, woken_by}]
"""
import csv
import json

from .compare import function_key, function_stats
from .timeline import F_ESTIMATED, F_ORPHAN, F_TRUNCATED

FATES = ['handled', 'user', 'escaped']
SECTION_KINDS = ['irqs_off', 'preempt_off', 'bh_off']
ATOMIC_BITS = [(1, 'irqs_off'), (2, 'preempt_off'), (4, 'interrupt'), (8, 'bh_off')]


def _q(sorted_vals, p):
    return sorted_vals[min(len(sorted_vals) - 1, int(p * (len(sorted_vals) - 1) + 0.5))] if sorted_vals else 0


def build(d, errno_map=None, trace_name=''):
    c, S, T = d['cols'], d['strings'], d['tasks']
    n = d['n']
    start, acc, pt = [], 0, -1
    for i in range(n):
        if c['task'][i] != pt:
            pt, acc = c['task'][i], 0
        acc += c['start'][i]
        start.append(acc)
    name = lambda i: S[c['name'][i]] if i >= 0 else None  # noqa: E731
    task = lambda t: (T[t]['comm'], T[t]['pid'])          # noqa: E731
    by_space = 'uftrace' in d
    by_name = {}
    estimated, incomplete = {}, {}
    for index, (duration, flags) in enumerate(zip(c['dur'], c['flags'])):
        key = function_key(d, index, by_space)
        by_name.setdefault(key, []).append(duration)
        if flags & F_ESTIMATED:
            estimated[key] = estimated.get(key, 0) + 1
        if flags & (F_TRUNCATED | F_ORPHAN):
            incomplete[key] = incomplete.get(key, 0) + 1
    functions = []
    for key, st in function_stats(d, by_space=by_space).items():
        durations = sorted(by_name[key])
        row = {'name': key[1] if by_space else key, 'calls': st[0], 'total': st[1], 'self': st[2], 'max': st[3],
               'p50': _q(durations, .5), 'p90': _q(durations, .9), 'p99': _q(durations, .99), 'errors': st[4],
               'estimated_calls': estimated.get(key, 0), 'incomplete_calls': incomplete.get(key, 0)}
        if by_space:
            row['space'] = key[0]
        functions.append(row)
    functions.sort(key=lambda r: -r['self'])
    errno_map = errno_map or {}

    def entry_of(i):
        k = i
        while k >= 0:
            nm = name(k)
            if 'sys_' in nm:
                return nm
            if c['parent'][k] < 0:
                return nm
            k = c['parent'][k]
        return None
    errors = []
    for ch in d['chains']:
        o, top, e, fate, ln, ver = ch[:6]
        minor = bool(ch[6]) if len(ch) > 6 else False
        comm, pid = task(c['task'][o])
        errors.append({'origin': name(o), 'top': name(top), 'entry': entry_of(top), 'errno': e,
                       'name': errno_map.get(e, ''), 'fate': FATES[fate], 'verified': bool(ver), 'frames': ln, 'minor': minor,
                       'task': comm, 'pid': pid, 'start': start[o]})
    sections = []
    for r in d.get('sections', []):
        comm, pid = task(r[0])
        sections.append({'kind': SECTION_KINDS[r[1]], 'duration': r[3] - r[2], 'task': comm, 'pid': pid, 'start': r[2],
                         'started_in': name(r[4]), 'ended_in': name(r[5]), 'max_depth': r[6]})
    sections.sort(key=lambda r: -r['duration'])
    lat = []
    for r in d.get('resched', []):
        comm, pid = task(r[0])
        lat.append({'task': comm, 'pid': pid, 'start': r[1], 'duration': r[2] - r[1], 'max_preempt': r[3], 'irqs_off': bool(r[4])})
    lat.sort(key=lambda r: -r['duration'])
    atomic = []
    for i, bits in d.get('atomic', []):
        comm, pid = task(c['task'][i])
        atomic.append({'function': name(i), 'reasons': [nm for b, nm in ATOMIC_BITS if bits & b],
                       'parent': name(c['parent'][i]), 'task': comm, 'pid': pid, 'start': start[i]})
    off = []
    for r in d.get('offcpu', []):
        comm, pid = task(r[0])
        off.append({'task': comm, 'pid': pid, 'start': r[1], 'duration': (r[2] - r[1]) if r[2] is not None else None,
                    'waiting_in': S[r[4]] if r[4] >= 0 else None, 'state': S[r[5]] if r[5] >= 0 else None,
                    'preempted': bool(r[8]), 'woken_by': ('%s %d' % task(r[9])) if r[9] >= 0 else None})
    result = {
        'meta': {'trace': trace_name, 'mode': d['mode'], 'caps': {k: v for k, v in d['caps'].items() if v},
                 'overhead': d.get('overhead'), 'calls': n, 'lost_markers': len(d.get('lost', ()))},
        'functions': functions, 'errors': errors, 'sections': sections, 'sched_latency': lat,
        'atomic_sleep': atomic, 'off_cpu': off,
    }
    if by_space:
        result['meta']['uftrace'] = d['uftrace']
        user_failures = []
        details = d['uftrace'].get('user_details', {})
        for index, line in enumerate(c['line']):
            detail = details.get(line, details.get(str(line), {}))
            failure = detail.get('failure')
            if not failure:
                continue
            comm, pid = task(c['task'][index])
            user_failures.append(dict(failure, function=name(index), recorded_return=detail['retval'],
                                      slice_index=index, entry_line=line,
                                      exit_line=c['eline'][index] if c.get('eline') else None,
                                      task=comm, pid=pid, start=start[index]))
        if user_failures:
            result['user_api_failures'] = user_failures
    if d.get('kvm'):
        kvm = d['kvm']
        result['kvm'] = {
            'origin_ns': kvm['origin_ns'], 'clock': kvm['clock'],
            'events': [{'task_index': record[0], 'host_tid': d['tasks'][record[0]]['pid'],
                        'time_ns': record[1], 'timestamp_ns': str(int(kvm['origin_ns']) + record[1]),
                        'cpu': record[2], 'line': record[3], 'name': S[record[4]], 'payload': S[record[5]],
                        'vcpu': record[6] if record[6] >= 0 else None, 'flags': record[7]}
                       for record in kvm['events']],
            'intervals': [{'task_index': record[0], 'start_ns': record[1], 'end_ns': record[2],
                           'kind': 'host_window' if record[3] else 'guest_window',
                           'vcpu': record[4] if record[4] >= 0 else None, 'start_event': record[5],
                           'end_event': record[6] if record[6] >= 0 else None, 'open_end': bool(record[7])}
                          for record in kvm['intervals']],
            'issues': kvm['issues'], 'losses': kvm['losses'],
        }
    if 'tail_calls' in d:
        evidence = d['tail_calls']
        result['tail_calls'] = dict(evidence, pairs=[dict(pair, parent=S[pair['parent']], child=S[pair['child']],
            parent_module=S[pair['parent_module']] if pair['parent_module'] >= 0 else None,
            child_module=S[pair['child_module']] if pair['child_module'] >= 0 else None) for pair in evidence['pairs'].values()])
    return result


def write(path, d, errno_map=None, trace_name=''):
    data = build(d, errno_map, trace_name)
    if path.endswith('.csv'):
        cols = ['name', 'calls', 'total', 'self', 'max', 'p50', 'p90', 'p99', 'errors']
        if 'uftrace' in d:
            cols.insert(1, 'space')
        with open(path, 'w', newline='') as f:
            w = csv.DictWriter(f, fieldnames=cols, extrasaction='ignore')
            w.writeheader()
            w.writerows(data['functions'])
    else:
        with open(path, 'w') as f:
            json.dump(data, f, indent=1)
    return data
