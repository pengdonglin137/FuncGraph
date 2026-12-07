"""Small synthetic trace-cmd v6 containers; no tracefs access or kernel required."""
import struct


def container(endian='<', width=8, clock='mono', lost=0, retaddr=False,
              symbols=True, bad_depth=False, args=True, module=False,
              sched=False, retval=True, dynamic_args=False, relative_args=False, fixed_args=False,
              address_base=0, kvm=False, kvm_only=False, entry_preempt=1, exit_preempt=1,
              wakeup_preempt=1, release=None, flag_cases=None, blocked_reason=False,
              instance=None, empty_top=False, warmup_pages=0, repeated_child=False, dense_pages=0,
              sched_only=False, sched_scale=1, interleaved_task=False, extra_graph_tasks=0,
              dense_interleaved=False, dense_sparse=False, dense_tree=False, dense_depth=0,
              child_duration=209, tied_child_calls=0, gap_wait=False, sched_noise_pages=0, sched_noise_lost=0,
              child_name='child', wake_at_switch_out=False, dense_wait_pages=0, child_spacing=0,
              entry_flags=0, exit_flags=0, scheduling_fields=True, switch_out_before_return=False, wait_search=False,
              nested_tied_child=False, stack_frames=0, dense_wait_cpus=2, dense_cpus=1, dense_cpu_step=1,
              migrate_wait=False, stack_base_depth=0, incomplete_child_gap=0, root_on_second_cpu=False,
              timestamp_base=1000000000, sched_noise_early_wait=False, dense_sparse_symbols=0, migrate_child=False,
              dense_tree_context=False, cpu_activity=None, analysis_ranking_groups=0, migrated_cpu_call=False,
              sparse_event_cpu_pages=0, dense_duration_variation=False, dense_duration_scale=1,
              distinct_child_sites=False, repeated_block_reasons=False, stack_depth_step=1,
              switch_state_format='default', child_return_address=0x1008, warmup_pid=7, task_name=b'worker',
              adjacent_calls=False, waking_flags=None, record_wakeup=True, shared_inline_site=False,
              mixed_inline_branches=False, inline_tail=None, sched_in_instance=False,
              blocked_reason_only=False, waker_call=False, paged_waker_requests=False):
    assert not sched_in_instance or (instance and sched and not (empty_top or kvm_only or sched_only))
    assert not blocked_reason_only or (sched and blocked_reason and sched_only and not migrate_wait)
    assert not waker_call or (sched and waking_flags is not None and not (migrate_wait or sched_in_instance))
    assert not paged_waker_requests or (waker_call and waking_flags == 0 and record_wakeup and not wake_at_switch_out)
    assert switch_state_format in ('default', 'flags', 'priority')
    assert switch_state_format != 'priority' or (sched and sched_only and wait_search and not dense_wait_pages)

    def packed(layout, *values):
        return struct.pack(endian + layout, *values)

    def sized(data, layout='Q'):
        return packed(layout, len(data)) + data

    def event_format(name, identifier, fields, printing):
        common = [('unsigned short', 'common_type', 0, 2)]
        if scheduling_fields:
            common.extend([('unsigned char', 'common_flags', 2, 1),
                           ('unsigned char', 'common_preempt_count', 3, 1)])
        common.append(('int', 'common_pid', 4, 4))
        def field_text(field):
            datatype, field_name, offset, size = field
            return f'\tfield:{datatype} {field_name};\toffset:{offset};\tsize:{size};\tsigned:0;\n'
        return (f'name: {name}\nID: {identifier}\nformat:\n' +
                ''.join(map(field_text, common)) + '\n' +
                ''.join(map(field_text, fields)) + f'\nprint fmt: {printing}\n').encode()

    word = 'Q' if width == 8 else 'I'
    entry_name = 'fgraph_retaddr_entry' if retaddr else 'funcgraph_entry'
    entry_fields = [('unsigned long', 'func', 8, width),
                    ('unsigned long', 'depth', 8 + width, width)]
    if retaddr:
        entry_fields.append(('unsigned long', 'retaddr', 8 + 2 * width, width))
    argument_type = ('__rel_loc unsigned long' if relative_args else
                     '__data_loc unsigned long' if dynamic_args else 'unsigned long')
    entry_fields.append((argument_type, 'args[]', 8 + width * (3 if retaddr else 2),
                         4 if dynamic_args or relative_args else width * 2 if fixed_args else 0))
    entry = event_format(entry_name, 11, entry_fields, '"entry"')
    exit_fields = [('unsigned long', 'func', 8, width),
                   ('unsigned int', 'depth', 8 + width, 4),
                   ('unsigned int', 'overrun', 12 + width, 4),
                   ('unsigned long long', 'calltime', 16 + width, 8),
                   ('unsigned long long', 'rettime', 24 + width, 8),
                   ('unsigned long', 'retval', 32 + width, width)]
    exiting = event_format('funcgraph_exit', 12, exit_fields if retval else exit_fields[:-1], '"exit"')
    system_formats = []
    if sched:
        switch_fields = [('char', 'prev_comm[16]', 8, 16), ('int', 'prev_pid', 24, 4),
                         ('int', 'prev_prio', 28, 4), ('long', 'prev_state', 32, width),
                         ('char', 'next_comm[16]', 32 + width, 16),
                         ('int', 'next_pid', 48 + width, 4), ('int', 'next_prio', 52 + width, 4)]
        state_conversion, state_arguments = '%s', 'REC->prev_state == 256 ? "R+" : (REC->prev_state ? "D" : "R")'
        if switch_state_format == 'flags':
            state_conversion = '%s%s'
            state_arguments = ('(REC->prev_state & 255) ? '
                               '__print_flags(REC->prev_state & 255, "|", {1, "S"}, {2, "D"}, {16, "X"}, {32, "Z"}) : "R", '
                               'REC->prev_state & 256 ? "+" : ""')
        elif switch_state_format == 'priority':
            state_arguments = 'REC->prev_prio == 100 ? "R+" : (REC->prev_prio == 101 ? "R" : "D")'
        switching = event_format('sched_switch', 13, switch_fields,
                                f'"prev_comm=%s prev_pid=%d prev_prio=%d prev_state={state_conversion} ==> '
                                'next_comm=%s next_pid=%d next_prio=%d", REC->prev_comm, '
                                f'REC->prev_pid, REC->prev_prio, {state_arguments}, '
                                'REC->next_comm, REC->next_pid, REC->next_prio')
        wake_fields = [('char', 'comm[16]', 8, 16), ('int', 'pid', 24, 4),
                       ('int', 'prio', 28, 4), ('int', 'target_cpu', 32, 4)]
        wake_format = ('"comm=%s pid=%d prio=%d target_cpu=%d", REC->comm, '
                       'REC->pid, REC->prio, REC->target_cpu')
        wakeup = event_format('sched_wakeup', 14, wake_fields, wake_format)
        sched_formats = [switching, wakeup]
        if waking_flags is not None:
            sched_formats.append(event_format('sched_waking', 18, wake_fields, wake_format))
        if blocked_reason:
            sched_formats.append(event_format('sched_blocked_reason', 17,
                [('int', 'pid', 8, 4), ('unsigned long', 'caller', 8 + width, width),
                 ('bool', 'io_wait', 8 + 2 * width, 1)],
                '"pid=%d iowait=%d caller=%pS", REC->pid, REC->io_wait, REC->caller'))
        system_formats.append(b'sched\0' + packed('I', len(sched_formats)) + b''.join(map(sized, sched_formats)))
    if kvm or kvm_only:
        kvm_fields = [('unsigned int', 'vcpu_id', 8, 4)]
        kvm_entry = event_format('kvm_entry', 15, kvm_fields, '"vcpu %u, rip 0x1234", REC->vcpu_id')
        kvm_exit = event_format('kvm_exit', 16, kvm_fields, '"vcpu %u reason CPUID rip 0x5678", REC->vcpu_id')
        system_formats.append(b'kvm\0' + packed('I', 2) + sized(kvm_entry) + sized(kvm_exit))
    systems = packed('I', len(system_formats)) + b''.join(system_formats)
    header_size = 8 + width
    header = (f'field:u64 timestamp; offset:0; size:8; signed:0;\n'
              f'field:local_t commit; offset:8; size:{width}; signed:1;\n'
              f'field:int overwrite; offset:8; size:1; signed:1;\n'
              f'field:char data; offset:{header_size}; size:{4096 - header_size}; signed:1;\n').encode()
    child_symbol = child_name + ('\t[demo_mod]' if module else '')
    kallsyms = (f'{address_base + 0x1000:016x} T root\n'
                f'{address_base + 0x1100:016x} T {child_symbol}\n'
                f'{address_base + 0x1200:016x} T boundary\n').encode() if symbols else b''
    if inline_tail:
        assert symbols and retaddr and inline_tail in ('shared', 'distinct', 'recursive')
        kallsyms = ''.join(f'{address_base + address:016x} T {name}\n' for address, name in (
            (0x1000, 'vfs_read'), (0x1100, 'ext4_file_read_iter'), (0x1200, 'generic_file_read_iter'),
            (0x1300, 'filemap_read'), (0x1400, 'sentinel'))).encode()
    if analysis_ranking_groups:
        assert symbols and 301 <= analysis_ranking_groups <= 10000
        kallsyms += (f'{address_base + 0x2000:016x} T rare_peak\n'
                    f'{address_base + 0x2020:016x} T frequent_short\n').encode()
        kallsyms += ''.join(f'{address_base + 0x4000 + index * 32:016x} T workload_{index:05d}\n'
                           for index in range(analysis_ranking_groups)).encode()
    if dense_sparse_symbols:
        assert symbols and dense_sparse and dense_interleaved and dense_pages > dense_sparse_symbols + 3
        kallsyms += f'{address_base + 0x1300:016x} T root_aux\n'.encode()
        kallsyms += ''.join(f'{address_base + 0x1400 + index * 0x100:016x} T child_aux{index}\n'
                           for index in range(dense_sparse_symbols)).encode()
    clock_text = ('[' + clock + ']').encode()
    uname = ('Linux test-host ' + release + ' x86_64\0').encode() if release else None
    uname_option = packed('HI', 5, len(uname)) + uname if uname else b''
    buffer_option = b''
    if instance:
        name = instance.encode() + b'\0'
        buffer_option = packed('HI', 3, len(name) + 8) + packed('Q', 0) + name
    split_cpus = repeated_child or migrate_wait or root_on_second_cpu or migrate_child or adjacent_calls
    cpu_count = dense_wait_cpus if dense_wait_pages else 2 if split_cpus else dense_cpus
    assert not migrate_wait or (sched and not (instance or repeated_child or dense_wait_pages or dense_pages))
    assert cpu_activity is None or (migrate_wait and cpu_activity in ('complete', 'mismatch', 'lost'))
    assert 0 <= sparse_event_cpu_pages <= sched_noise_pages
    assert not sparse_event_cpu_pages or cpu_activity == 'complete'
    assert not (root_on_second_cpu or migrate_child) or not (
        sched or kvm or kvm_only or sched_only or flag_cases is not None or stack_frames or tied_child_calls or repeated_child
        or dense_pages or dense_wait_pages or instance or empty_top or warmup_pages or (root_on_second_cpu and migrate_child))
    assert 2 <= dense_wait_cpus <= 128 and (dense_wait_pages or dense_wait_cpus == 2)
    assert 1 <= dense_cpu_step <= dense_cpus <= 256
    assert dense_cpus == 1 or (dense_pages and not (dense_wait_pages or repeated_child or instance or empty_top))
    metadata = (b'\x17\x08Dtracing6\0' + bytes([int(endian == '>'), width]) + packed('I', 4096) +
                b'header_page\0' + sized(header) + b'header_event\0' + sized(b'') +
                packed('I', 2) + sized(entry) + sized(exiting) + systems +
                sized(kallsyms, 'I') + sized(b'', 'I') + sized(b'42 ' + task_name + b'\n') + packed('I', cpu_count) +
                b'options  \0' + packed('HI', 4, len(clock_text)) + clock_text + uname_option + buffer_option + packed('H', 0) +
                b'flyrecord\0')
    base = timestamp_base
    def entry_data(address, depth, pid=42, return_address=0x1008):
        values = packed(word * 2, address_base + address, 5000 if bad_depth else depth)
        if retaddr:
            values += packed(word, address_base + return_address)
        arguments = packed(word * 2, 0x123, 0x456) if args else b''
        if dynamic_args or relative_args:
            values += packed('I', len(arguments) << 16 | (0 if relative_args else 8 + len(values) + 4))
        values += arguments
        return packed('HBBi', 11, entry_flags, entry_preempt, pid) + values

    def exit_data(address, depth, start, end, returned, pid=42):
        return (packed('HBBi', 12, exit_flags, exit_preempt, pid) + packed(word, address_base + address) +
                packed('IIQQ', depth, 0, base + start, base + end) +
                (packed(word, returned) if retval else b''))

    child_end = 101 + child_duration
    records = [(0, entry_data(0x1000, 0)), (101, entry_data(0x1100, 1, return_address=child_return_address)),
               (child_end, exit_data(0x1100, 1, 101, child_end, (1 << (width * 8)) - 2)),
               (513, exit_data(0x1000, 0, 0, 513, 0))]
    if shared_inline_site:
        assert retaddr and child_end < 500 and not repeated_child
        records[-1:] = [(500, entry_data(0x1200, 1, return_address=child_return_address)),
                        (700, exit_data(0x1200, 1, 500, 700, 0)),
                        (900, entry_data(0x1200, 1, return_address=child_return_address + 16)),
                        (1100, exit_data(0x1200, 1, 900, 1100, 0)),
                        (1400, exit_data(0x1000, 0, 0, 1400, 0))]
    if mixed_inline_branches:
        assert retaddr and not shared_inline_site
        records = [(0, entry_data(0x1000, 0, return_address=0)),
                   (100, entry_data(0x1100, 1, return_address=0x1008)),
                   (150, entry_data(0x1200, 2, return_address=0x1108)),
                   (250, exit_data(0x1200, 2, 150, 250, 0)),
                   (350, exit_data(0x1100, 1, 100, 350, 0)),
                   (500, entry_data(0x1200, 1, return_address=0x1028)),
                   (550, entry_data(0x1100, 2, return_address=0x1208)),
                   (650, exit_data(0x1100, 2, 550, 650, 0)),
                   (750, exit_data(0x1200, 1, 500, 750, 0)),
                   (850, exit_data(0x1000, 0, 0, 850, 0))]
    if inline_tail:
        nested_address = 0x1100 if inline_tail == 'recursive' else 0x1200
        nested_site = 0x1018 if inline_tail == 'distinct' else 0x1008
        records = [(0, entry_data(0x1000, 0, return_address=0)),
                   (100, entry_data(0x1100, 1, return_address=0x1008)),
                   (200, entry_data(nested_address, 2, return_address=nested_site)),
                   (300, entry_data(0x1300, 3, return_address=nested_site)),
                   (500, exit_data(0x1300, 3, 300, 500, 0)),
                   (600, exit_data(nested_address, 2, 200, 600, 0)),
                   (700, exit_data(0x1100, 1, 100, 700, 0)),
                   (800, exit_data(0x1000, 0, 0, 800, 0))]
    if root_on_second_cpu:
        second_cpu = [records[0], records[-1]]
        records = records[1:-1]
    if migrate_child:
        assert child_end < 513
        second_cpu = [records.pop(2), (700, entry_data(0x1100, 0)), (900, exit_data(0x1100, 0, 700, 900, 0))]
    if adjacent_calls:
        def branch(start):
            return [(start, entry_data(0x1000, 0)), (start + 101, entry_data(0x1100, 1)),
                    (start + 310, exit_data(0x1100, 1, start + 101, start + 310, 0)),
                    (start + 513, exit_data(0x1000, 0, start, start + 513, 0))]
        records = branch(0) + branch(40000)
        second_cpu = branch(20000)
    if tied_child_calls:
        tied = []
        gap = [(101, entry_data(0x1200, 1))] * incomplete_child_gap
        for index in range(tied_child_calls):
            if index in (0, 32):
                tied.extend(gap)
            address = 0x1200 if index % 2 else 0x1100
            tied.extend([(101, entry_data(address, 1)), (101, exit_data(address, 1, 101, 101, index))])
        if nested_tied_child:
            nested_at = incomplete_child_gap + 1
            tied[nested_at:nested_at] = [(101, entry_data(0x1100, 2)), (101, exit_data(0x1100, 2, 101, 101, 0))]
            tied.append((101, entry_data(0x1200, 1)))
        tied.extend(gap)
        records[1:3] = tied
    if repeated_child:
        records[-1] = (180000, exit_data(0x1000, 0, 0, 180000, 0))
    if child_spacing:
        assert repeated_child and child_duration < child_spacing and not tied_child_calls
        for index in (1, 2):
            start = 101 + index * child_spacing
            end = start + child_duration
            return_address = 0x1008 + (index * 8 if distinct_child_sites else 0)
            records[-1:-1] = [(start, entry_data(0x1100, 1, return_address=return_address)),
                              (end, exit_data(0x1100, 1, start, end, 0))]
    if interleaved_task:
        records.extend([(75, entry_data(0x1200, 1, pid=7)), (250, exit_data(0x1200, 1, 75, 250, 123, pid=7))])
        records.sort(key=lambda item: item[0])
    if flag_cases is not None:
        records = []
        for index, (common_flags, preempt) in enumerate(flag_cases):
            for timestamp, record in ((index * 10, entry_data(0x1100, 0)),
                                      (index * 10 + 1, exit_data(0x1100, 0, index * 10, index * 10 + 1, 0))):
                updated = bytearray(record)
                updated[2:4] = bytes((common_flags, preempt))
                records.append((timestamp, bytes(updated)))
    if kvm_only or sched_only:
        records = []
    if kvm or kvm_only:
        records.extend((timestamp, packed('HBBiI', identifier, 0, 1, 42, 4))
                       for timestamp, identifier in ((100, 15), (200, 16), (300, 15), (400, 16)))
        records.sort(key=lambda item: item[0])
    if sched:
        def switching_data(previous, following, prev_state):
            priority = {256: 100, 0: 101}.get(prev_state, 120) if switch_state_format == 'priority' else 120
            if switch_state_format == 'priority':
                prev_state = 2
            return (packed('HBBi', 13, 1, 2, previous) + b'worker\0'.ljust(16, b'\0') +
                    packed('ii' + word, previous, priority, prev_state) +
                    b'worker\0'.ljust(16, b'\0') + packed('ii', following, 120))

        def blocked_data(caller, reporter=42):
            return packed('HBBii' + ('4x' if width == 8 else '') + word + 'B3x',
                          17, 0, 1, reporter, 42, address_base + caller, 1)

        scheduled = [(200, switching_data(42, 43, 2))]
        if blocked_reason:
            scheduled.append((200 if wake_at_switch_out else 220, blocked_data(0x1100, 43 if gap_wait else 42)))
        scheduled.extend([(200 if wake_at_switch_out else 225,
                           packed('HBBi', 14, 0, wakeup_preempt, 43) + b'worker\0'.ljust(16, b'\0') +
                           packed('iii', 42, 120, 0)), (250, switching_data(43, 42, 0))])
        if wait_search:
            scheduled.extend([(400, switching_data(42, 43, 256)), (500, switching_data(43, 42, 0)),
                              (800, switching_data(42, 43, 0)), (1000, switching_data(43, 42, 0))])
        if repeated_block_reasons:
            assert blocked_reason and sched_only and not (wait_search or gap_wait or migrate_wait)
            scheduled.extend([(400, switching_data(42, 43, 2)), (420, blocked_data(0x1108)),
                              (460, switching_data(43, 42, 0)), (600, switching_data(42, 43, 2)),
                              (620, blocked_data(0x1100)), (800, switching_data(43, 42, 0)),
                              (900, switching_data(42, 43, 2)), (940, switching_data(43, 42, 0))])
        scheduled = [(timestamp * sched_scale, entry) for timestamp, entry in scheduled]
        if migrate_wait:
            first, second = (200 if wake_at_switch_out else 225) * sched_scale, 250 * sched_scale
            migrated = [(first, packed('HBBi', 14, 0, wakeup_preempt, 57) + b'worker\0'.ljust(16, b'\0') +
                         packed('iii', 42, 120, 1)), (second, switching_data(57, 42, 0))]
            wake_index = 1 + int(blocked_reason)
            del scheduled[wake_index:wake_index + 2]
            if not record_wakeup:
                migrated.pop(0)
            if cpu_activity:
                migrated.insert(0, (190 * sched_scale, switching_data(0, 57, 0)))
                migrated.extend([(300 * sched_scale, switching_data(42, 0, 0)),
                                 (330 * sched_scale, switching_data(0, 59, 0))])
                cpu0_end = (270 * sched_scale, switching_data(99 if cpu_activity == 'mismatch' else 43, 0, 0))
                if cpu_activity != 'lost':
                    scheduled.append(cpu0_end)
            if migrated_cpu_call:
                assert not sched_only
                start, end = 260 * sched_scale, 265 * sched_scale
                migrated.extend([(start, entry_data(0x1100, 0)),
                                 (end, exit_data(0x1100, 0, start, end, 0))])
                migrated.sort(key=lambda item: item[0])
        elif not record_wakeup:
            del scheduled[1 + int(blocked_reason)]
        def waking_data(flags, target=42):
            return (packed('HBBi', 18, flags, 1, 43) + b'worker\0'.ljust(16, b'\0') +
                    packed('iii', target, 120, int(migrate_wait)))

        if paged_waker_requests:
            start, end = 210 * sched_scale, 222 * sched_scale
            scheduled.extend([(start, waking_data(0, 197)), (start, entry_data(0x1200, 0, pid=43))])
            scheduled.extend((start, waking_data(0, 200 + request)) for request in range(16))
            scheduled.extend((221 * sched_scale, waking_data(8, 216 + request)) for request in range(64))
            scheduled.extend([(end, waking_data(0)), (end, exit_data(0x1200, 0, start, end, 0, pid=43)),
                              (end, waking_data(0, 198))])
        elif waking_flags is not None:
            scheduled.append((222 * sched_scale, waking_data(waking_flags)))
        if waker_call and not paged_waker_requests:
            start, end = 210 * sched_scale, 240 * sched_scale
            scheduled.extend([(start, entry_data(0x1200, 0, pid=43)),
                              (end, exit_data(0x1200, 0, start, end, 0, pid=43))])
        if blocked_reason_only:
            scheduled = [(220 * sched_scale, blocked_data(0x1100))]
        if sched_in_instance:
            scheduled.sort(key=lambda item: item[0])
        elif switch_out_before_return:
            records[:0] = scheduled
        else:
            records.extend(scheduled)
        records.sort(key=lambda item: item[0])
    if stack_frames:
        assert not (dense_pages or dense_wait_pages or gap_wait or repeated_child or sched or kvm or kvm_only)
        records = [(index * 32, entry_data(0x1000 if index == 0 else 0x1100, stack_base_depth + index * stack_depth_step))
                   for index in range(stack_frames)]
        for index in reversed(range(stack_frames)):
            start, end = index * 32, (2 * stack_frames - index) * 32
            address = 0x1000 if index == 0 else 0x1100
            records.append((end, exit_data(address, stack_base_depth + index * stack_depth_step, start, end, 0)))
    if extra_graph_tasks:
        peer_start = records[-1][0] + 32 if stack_frames else 1000
        for index in range(extra_graph_tasks):
            start, pid = peer_start + index * 30, 51 + index
            records.extend([(start, entry_data(0x1200, 0, pid=pid)),
                            (start + 10, exit_data(0x1200, 0, start, start + 10, 0, pid=pid))])
        records.sort(key=lambda item: item[0])
    if analysis_ranking_groups:
        assert not (sched or dense_pages or repeated_child or extra_graph_tasks or kvm or kvm_only or sched_only)
        durations = [(0x2000, 100)] + [(0x2020, 2)] * 12
        durations.extend((0x4000 + index * 32, duration) for index in range(analysis_ranking_groups)
                         for duration in ((69, 71) if index == 0 else (70, 70)))
        records = []
        start = 0
        for address, duration in durations:
            records.extend([(start, entry_data(address, 0)),
                            (start + duration, exit_data(address, 0, start, start + duration, 0))])
            start += duration + 32
    def make_page(events, lost_count=0, start=0):
        payload = b''
        previous = start
        for timestamp, data in events:
            length = len(data) // 4
            delta = timestamp - previous
            header_value = (length << 27 | delta) if endian == '>' else (delta << 5 | length)
            payload += packed('I', header_value) + data
            previous = timestamp
        flags = len(payload)
        trailer = b''
        if lost_count:
            flags |= 1 << 31
            if lost_count > 0:
                flags |= 1 << 30
                trailer = packed(word, lost_count)
        return packed('Q' + word, base + start, flags) + payload + trailer

    tree_context = []
    if dense_tree_context:
        assert dense_pages and dense_tree and sched and not args
        tree_context = [(timestamp, packed('HBBi', 14, 0, 1, waker) + b'worker\0'.ljust(16, b'\0') +
                         packed('iii', 57, 120, 0))
                        for timestamp, waker in ((50, 42), (69, 42), (70, 7), (100, 42))]

    def with_tree_context(events):
        return sorted(events + tree_context, key=lambda item: item[0]) if tree_context else events

    if dense_pages:
        assert not (instance or empty_top or warmup_pages or repeated_child)
        assert not dense_tree or (dense_pages >= 2 and not dense_interleaved and not dense_sparse)
        assert not dense_depth or (1 <= dense_depth <= 48 and not (dense_tree or dense_sparse))
        assert dense_duration_scale >= 1
        assert dense_duration_scale == 1 or (dense_duration_variation and not (dense_tree or dense_depth or dense_sparse))
        records = []
        if dense_depth:
            for depth in range(dense_depth):
                start, end = depth * 16, (95 - depth) * 16
                records.extend([(start, entry_data(0x1100, depth)), (end, exit_data(0x1100, depth, start, end, 0))])
            if dense_interleaved:
                records.extend([(4, entry_data(0x1200, 0, pid=7)), (12, exit_data(0x1200, 0, 4, 12, 0, pid=7))])
            records.sort(key=lambda item: item[0])
        else:
            for index in range(48):
                peer = dense_interleaved and (index % 2 or 8 <= index < 16)
                pid, address = (7, 0x1200) if peer else (42, 0x1100)
                start = index * 32 * dense_duration_scale
                duration = (1 + (index * 17) % 31) * dense_duration_scale if dense_duration_variation else 12
                records.extend([(start, entry_data(address, int(dense_tree), pid=pid)),
                                (start + duration, exit_data(address, int(dense_tree), start, start + duration, 0, pid=pid))])
    if gap_wait:
        assert sched and blocked_reason and not (dense_pages or warmup_pages or repeated_child or instance or empty_top)
        pages = []
        pending = records
        for pivot in (210, 240):
            border = pivot * sched_scale
            before = [record for record in pending if record[0] < border]
            pending = [record for record in pending if record[0] >= border]
            pages.append(make_page(before).ljust(4096, b'\0'))
            padding = [(0, entry_data(0x1000, 0, pid=57))] * 64
            for index in range(5):
                fill = make_page(padding, lost if pivot == 240 and not index else 0)
                pages.append(packed('Q', base + border) + fill[8:].ljust(4088, b'\0'))
        pages.append(make_page(pending).ljust(4096, b'\0'))
        page = b''.join(pages)
    elif ((extra_graph_tasks or stack_frames or incomplete_child_gap or analysis_ranking_groups) and
          header_size + (width if lost > 0 else 0) + sum(4 + len(data) for _, data in records) > 4096):
        assert not (repeated_child or instance or dense_pages or empty_top)
        pages, pending = [], []
        overhead = header_size + (width if lost > 0 else 0)
        used = overhead
        for event in records:
            space = 4 + len(event[1])
            if used + space > 4096:
                pages.append(make_page(pending, lost if not pages else 0, pending[0][0]).ljust(4096, b'\0'))
                pending = []
                used = overhead
            pending.append(event)
            used += space
        pages.append(make_page(pending, 0, pending[0][0]).ljust(4096, b'\0'))
        page = b''.join(pages)
    else:
        page = make_page(with_tree_context(records), lost)
    if cpu_activity == 'lost':
        page = page.ljust(4096, b'\0') + make_page([cpu0_end], 2, cpu0_end[0]).ljust(4096, b'\0')
    if dense_pages:
        assert len(page) <= 4096, 'dense fixture records exceed one trace page'
        template = page.ljust(4096, b'\0')[8:]
        special_templates = {}
        if dense_sparse:
            def first_call_template(address):
                sparse = [(0, entry_data(address, 0)), (12, exit_data(address, 0, 0, 12, 0))] + records[2:]
                return make_page(sparse, lost).ljust(4096, b'\0')[8:]

            sparse_template = first_call_template(0x1000)
            special_templates = dict.fromkeys((0, dense_pages // 2, dense_pages - 1), sparse_template)
            if dense_sparse_symbols:
                peer_pages = (page for page in range(1, dense_pages - 1) if page != dense_pages // 2)
                for index, peer_page in zip(range(dense_sparse_symbols), peer_pages):
                    special_templates[peer_page] = first_call_template(0x1400 + index * 0x100)
                special_templates[dense_pages // 2] = first_call_template(0x1300)
        if dense_tree:
            end = records[-1][0]
            first = [(0, entry_data(0x1000, 0))] + records[2:]
            last = records[:-2] + [(end, exit_data(0x1000, 0, 0, (dense_pages - 1) * 48 * 32 + end, 0))]
            special_templates = {0: make_page(with_tree_context(first), lost).ljust(4096, b'\0')[8:],
                                 dense_pages - 1: make_page(with_tree_context(last), lost).ljust(4096, b'\0')[8:]}
        page = b''.join(packed('Q', base + index * 48 * 32 * dense_duration_scale) +
                        special_templates.get(index, template)
                        for index in range(dense_pages))
    if warmup_pages:
        assert not instance and not empty_top
        event = entry_data(0x1000, 0, pid=warmup_pid)
        units = len(event) // 4
        header = packed('I', (units << 27 | 1) if endian == '>' else (1 << 5 | units))
        repeats = (4096 - 8 - width) // (len(header) + len(event))
        warmup = (header + event) * repeats
        warmup = (packed(word, len(warmup)) + warmup).ljust(4096 - 8, b'\0')
        start = base - warmup_pages * (repeats + 1)
        page = b''.join(packed('Q', start + index * (repeats + 1)) + warmup for index in range(warmup_pages)) + page.ljust(4096, b'\0')
    if sched_noise_pages:
        assert sched and not (dense_pages or warmup_pages or repeated_child or instance or empty_top)
        switch_count = 50
        noise = [(index * 16, switching_data(101 + index % 2, 102 - index % 2, 0))
                 for index in range(switch_count)]
        template = make_page(noise).ljust(4096, b'\0')[8:]
        step = switch_count * 16
        start = base - sched_noise_pages * step
        first = make_page(noise, sched_noise_lost).ljust(4096, b'\0')[8:] if sched_noise_lost else template
        page = (packed('Q', start) + first + b''.join(packed('Q', start + index * step) + template
                                                     for index in range(1, sched_noise_pages)) + page)
        if sched_noise_early_wait:
            duration = 16000
            early = [(0, switching_data(42, 107, 0)), (duration, switching_data(107, 42, 0))]
            page = packed('Q', start - duration - step) + make_page(early).ljust(4096, b'\0')[8:] + page
    if dense_wait_pages:
        assert sched and sched_only and not (dense_pages or warmup_pages or repeated_child or instance or empty_top
                                             or gap_wait or sched_noise_pages)

        def wait_pages(cpu):
            events = []
            for slot in range(cpu % 2, 40, 2):
                start = slot * 32
                events.append((start, switching_data(42, 43, 2)))
                if slot % 4 < 2:
                    events.append((start + 8, packed('HBBi', 14, 0, wakeup_preempt, 43) + b'worker\0'.ljust(16, b'\0') +
                                   packed('iii', 42, 120, cpu)))
                end = start + 16 + (slot % 8 if wait_search else 0)
                events.append((end, switching_data(43, 42, 0)))
            payload = make_page(events).ljust(4096, b'\0')[8:]
            assert len(payload) == 4088
            return b''.join(packed('Q', base + index * 40 * 32 + cpu // 2) + payload for index in range(dense_wait_pages))

        page = wait_pages(0)
    offset = (len(metadata) + 16 * cpu_count + 8 + len(clock_text) + 4095) // 4096 * 4096
    data_size = (len(page) + 4095) // 4096 * 4096
    metadata += packed('QQ', 0 if empty_top else offset, 0 if empty_top else data_size)
    if split_cpus:
        assert not instance and not empty_top and not warmup_pages
        metadata += packed('QQ', offset + data_size, (1 + sparse_event_cpu_pages) * 4096)
    elif dense_wait_pages:
        for cpu in range(1, cpu_count):
            metadata += packed('QQ', offset + cpu * len(page), len(page))
    elif dense_cpus > 1:
        for cpu in range(1, cpu_count):
            metadata += (packed('QQ', offset + cpu // dense_cpu_step * data_size, data_size)
                         if cpu % dense_cpu_step == 0 else packed('QQ', 0, 0))
    metadata += sized(clock_text)
    result = metadata.ljust(offset, b'\0') + (b'' if empty_top else page.ljust(data_size, b'\0'))
    if repeated_child:
        second_cpu = [(90000, entry_data(0x1100, 1))]
        for depth in range(2, 31):
            second_cpu.append((90000 + 100 * depth, entry_data(0x1200 if depth == 30 else 0x1000, depth)))
        for depth in reversed(range(2, 31)):
            end = 97000 - 100 * depth
            second_cpu.append((end, exit_data(0x1200 if depth == 30 else 0x1000, depth, 90000 + 100 * depth, end, 0)))
        second_cpu.append((98000, exit_data(0x1100, 1, 90000, 98000, 0)))
        result += make_page(second_cpu).ljust(4096, b'\0')
    elif root_on_second_cpu or migrate_child or adjacent_calls:
        result += make_page(second_cpu).ljust(4096, b'\0')
    elif migrate_wait:
        if sparse_event_cpu_pages:
            step = sched_noise_pages * 800 // sparse_event_cpu_pages
            early = -sched_noise_pages * 800 - 1000
            switch = switching_data(0, 57, 0)
            result += b''.join(make_page([(time, switch)], start=time).ljust(4096, b'\0')
                               for time in range(early, early + sparse_event_cpu_pages * step, step))
        result += make_page(migrated).ljust(4096, b'\0')
    elif dense_wait_pages:
        result = b''.join([result] + [wait_pages(cpu) for cpu in range(1, cpu_count)])
    elif dense_cpus > 1:
        result += page.ljust(data_size, b'\0') * (len(range(0, cpu_count, dense_cpu_step)) - 1)
    if instance:
        suboffset = len(result)
        marker = metadata.index(buffer_option) + 6
        result = result[:marker] + packed('Q', suboffset) + result[marker + 8:]
        result += b'flyrecord\0' + packed('QQ', suboffset + 4096, 4096)
        result += sized(clock_text)
        instance_page = packed('Q', base + 4096) + (make_page(scheduled) if sched_in_instance else page)[8:]
        result = result.ljust(suboffset + 4096, b'\0') + instance_page.ljust(4096, b'\0')
    return result
