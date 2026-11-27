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
              migrate_wait=False, stack_base_depth=0, incomplete_child_gap=0):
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
        switching = event_format('sched_switch', 13, switch_fields,
                                '"prev_comm=%s prev_pid=%d prev_prio=%d prev_state=%s ==> '
                                'next_comm=%s next_pid=%d next_prio=%d", REC->prev_comm, '
                                'REC->prev_pid, REC->prev_prio, '
                                'REC->prev_state == 256 ? "R+" : (REC->prev_state ? "D" : "R"), REC->next_comm, '
                                'REC->next_pid, REC->next_prio')
        wakeup = event_format('sched_wakeup', 14, [('char', 'comm[16]', 8, 16),
                             ('int', 'pid', 24, 4), ('int', 'prio', 28, 4), ('int', 'target_cpu', 32, 4)],
                             '"comm=%s pid=%d prio=%d target_cpu=%d", REC->comm, '
                             'REC->pid, REC->prio, REC->target_cpu')
        sched_formats = [switching, wakeup]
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
    clock_text = ('[' + clock + ']').encode()
    uname = ('Linux test-host ' + release + ' x86_64\0').encode() if release else None
    uname_option = packed('HI', 5, len(uname)) + uname if uname else b''
    buffer_option = b''
    if instance:
        name = instance.encode() + b'\0'
        buffer_option = packed('HI', 3, len(name) + 8) + packed('Q', 0) + name
    cpu_count = dense_wait_cpus if dense_wait_pages else 2 if repeated_child or migrate_wait else dense_cpus
    assert not migrate_wait or (sched and sched_only and not (instance or repeated_child or dense_wait_pages or dense_pages))
    assert 2 <= dense_wait_cpus <= 128 and (dense_wait_pages or dense_wait_cpus == 2)
    assert 1 <= dense_cpu_step <= dense_cpus <= 128
    assert dense_cpus == 1 or (dense_pages and not (dense_wait_pages or repeated_child or instance or empty_top))
    metadata = (b'\x17\x08Dtracing6\0' + bytes([int(endian == '>'), width]) + packed('I', 4096) +
                b'header_page\0' + sized(header) + b'header_event\0' + sized(b'') +
                packed('I', 2) + sized(entry) + sized(exiting) + systems +
                sized(kallsyms, 'I') + sized(b'', 'I') + sized(b'42 worker\n') + packed('I', cpu_count) +
                b'options\0\0\0' + packed('HI', 4, len(clock_text)) + clock_text + uname_option + buffer_option + packed('H', 0) +
                b'flyrecord\0')
    base = 1000000000
    def entry_data(address, depth, pid=42):
        values = packed(word * 2, address_base + address, 5000 if bad_depth else depth)
        if retaddr:
            values += packed(word, address_base + 0x1008)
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
    records = [(0, entry_data(0x1000, 0)), (101, entry_data(0x1100, 1)),
               (child_end, exit_data(0x1100, 1, 101, child_end, (1 << (width * 8)) - 2)),
               (513, exit_data(0x1000, 0, 0, 513, 0))]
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
            records[-1:-1] = [(start, entry_data(0x1100, 1)), (end, exit_data(0x1100, 1, start, end, 0))]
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
            return (packed('HBBi', 13, 1, 2, previous) + b'worker\0'.ljust(16, b'\0') +
                    packed('ii' + word, previous, 120, prev_state) +
                    b'worker\0'.ljust(16, b'\0') + packed('ii', following, 120))
        scheduled = [(200, switching_data(42, 43, 2))]
        if blocked_reason:
            scheduled.append((200 if wake_at_switch_out else 220,
                              packed('HBBii' + ('4x' if width == 8 else '') + word + 'B3x',
                                          17, 0, 1, 43 if gap_wait else 42, 42, address_base + 0x1100, 1)))
        scheduled.extend([(200 if wake_at_switch_out else 225,
                           packed('HBBi', 14, 0, wakeup_preempt, 43) + b'worker\0'.ljust(16, b'\0') +
                           packed('iii', 42, 120, 0)), (250, switching_data(43, 42, 0))])
        if wait_search:
            scheduled.extend([(400, switching_data(42, 43, 256)), (500, switching_data(43, 42, 0)),
                              (800, switching_data(42, 43, 0)), (1000, switching_data(43, 42, 0))])
        scheduled = [(timestamp * sched_scale, entry) for timestamp, entry in scheduled]
        if migrate_wait:
            first, second = (200 if wake_at_switch_out else 225) * sched_scale, 250 * sched_scale
            migrated = [(first, packed('HBBi', 14, 0, wakeup_preempt, 57) + b'worker\0'.ljust(16, b'\0') +
                         packed('iii', 42, 120, 1)), (second, switching_data(57, 42, 0))]
            wake_index = 1 + int(blocked_reason)
            del scheduled[wake_index:wake_index + 2]
        if switch_out_before_return:
            records[:0] = scheduled
        else:
            records.extend(scheduled)
        records.sort(key=lambda item: item[0])
    if stack_frames:
        assert not (dense_pages or dense_wait_pages or gap_wait or repeated_child or sched or kvm or kvm_only)
        records = [(index * 32, entry_data(0x1000 if index == 0 else 0x1100, stack_base_depth + index))
                   for index in range(stack_frames)]
        for index in reversed(range(stack_frames)):
            start, end = index * 32, (2 * stack_frames - index) * 32
            address = 0x1000 if index == 0 else 0x1100
            records.append((end, exit_data(address, stack_base_depth + index, start, end, 0)))
    if extra_graph_tasks:
        peer_start = records[-1][0] + 32 if stack_frames else 1000
        for index in range(extra_graph_tasks):
            start, pid = peer_start + index * 30, 51 + index
            records.extend([(start, entry_data(0x1200, 0, pid=pid)),
                            (start + 10, exit_data(0x1200, 0, start, start + 10, 0, pid=pid))])
        records.sort(key=lambda item: item[0])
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

    if dense_pages:
        assert not (instance or empty_top or warmup_pages or repeated_child)
        assert not dense_tree or (dense_pages >= 2 and not dense_interleaved and not dense_sparse)
        assert not dense_depth or (1 <= dense_depth <= 48 and not (dense_tree or dense_sparse))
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
                start = index * 32
                records.extend([(start, entry_data(address, int(dense_tree), pid=pid)),
                                (start + 12, exit_data(address, int(dense_tree), start, start + 12, 0, pid=pid))])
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
    elif ((extra_graph_tasks or stack_frames or incomplete_child_gap) and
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
        page = make_page(records, lost)
    if dense_pages:
        assert len(page) <= 4096, 'dense fixture records exceed one trace page'
        template = page.ljust(4096, b'\0')[8:]
        special_templates = {}
        if dense_sparse:
            sparse = [(0, entry_data(0x1000, 0)), (12, exit_data(0x1000, 0, 0, 12, 0))] + records[2:]
            sparse_template = make_page(sparse, lost).ljust(4096, b'\0')[8:]
            special_templates = dict.fromkeys((0, dense_pages // 2, dense_pages - 1), sparse_template)
        if dense_tree:
            end = records[-1][0]
            first = [(0, entry_data(0x1000, 0))] + records[2:]
            last = records[:-2] + [(end, exit_data(0x1000, 0, 0, (dense_pages - 1) * 48 * 32 + end, 0))]
            special_templates = {0: make_page(first, lost).ljust(4096, b'\0')[8:],
                                 dense_pages - 1: make_page(last, lost).ljust(4096, b'\0')[8:]}
        page = b''.join(packed('Q', base + index * 48 * 32) +
                        special_templates.get(index, template)
                        for index in range(dense_pages))
    if warmup_pages:
        assert not instance and not empty_top
        event = bytearray(entry_data(0x1000, 0))
        event[4:8] = packed('i', 7)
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
    if repeated_child or migrate_wait:
        assert not instance and not empty_top and not warmup_pages
        metadata += packed('QQ', offset + 4096, 4096)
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
    elif migrate_wait:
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
        instance_page = packed('Q', base + 4096) + page[8:]
        result = result.ljust(suboffset + 4096, b'\0') + instance_page.ljust(4096, b'\0')
    return result
