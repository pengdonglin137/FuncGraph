"""Small synthetic trace-cmd v6 containers; no tracefs access or kernel required."""
import struct


def container(endian='<', width=8, clock='mono', lost=0, retaddr=False,
              symbols=True, bad_depth=False, args=True, module=False,
              sched=False, retval=True, dynamic_args=False, relative_args=False, fixed_args=False,
              address_base=0, kvm=False, kvm_only=False, entry_preempt=1, exit_preempt=1,
              wakeup_preempt=1, release=None, flag_cases=None, blocked_reason=False,
              instance=None, empty_top=False):
    def packed(layout, *values):
        return struct.pack(endian + layout, *values)

    def sized(data, layout='Q'):
        return packed(layout, len(data)) + data

    def event_format(name, identifier, fields, printing):
        common = [('unsigned short', 'common_type', 0, 2),
                  ('unsigned char', 'common_flags', 2, 1),
                  ('unsigned char', 'common_preempt_count', 3, 1),
                  ('int', 'common_pid', 4, 4)]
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
                                'REC->prev_state ? "D" : "R", REC->next_comm, '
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
    kallsyms = (f'{address_base + 0x1000:016x} T root\n'
                f'{address_base + 0x1100:016x} T child\n'
                f'{address_base + 0x1200:016x} T boundary\n').encode() if symbols else b''
    if module:
        kallsyms = kallsyms.replace(b'child\n', b'child\t[demo_mod]\n')
    clock_text = ('[' + clock + ']').encode()
    uname = ('Linux test-host ' + release + ' x86_64\0').encode() if release else None
    uname_option = packed('HI', 5, len(uname)) + uname if uname else b''
    buffer_option = b''
    if instance:
        name = instance.encode() + b'\0'
        buffer_option = packed('HI', 3, len(name) + 8) + packed('Q', 0) + name
    metadata = (b'\x17\x08Dtracing6\0' + bytes([int(endian == '>'), width]) + packed('I', 4096) +
                b'header_page\0' + sized(header) + b'header_event\0' + sized(b'') +
                packed('I', 2) + sized(entry) + sized(exiting) + systems +
                sized(kallsyms, 'I') + sized(b'', 'I') + sized(b'42 worker\n') + packed('I', 1) +
                b'options\0\0\0' + packed('HI', 4, len(clock_text)) + clock_text + uname_option + buffer_option + packed('H', 0) +
                b'flyrecord\0')
    base = 1000000000
    def entry_data(address, depth):
        values = packed(word * 2, address_base + address, 5000 if bad_depth else depth)
        if retaddr:
            values += packed(word, address_base + 0x1008)
        arguments = packed(word * 2, 0x123, 0x456) if args else b''
        if dynamic_args or relative_args:
            values += packed('I', len(arguments) << 16 | (0 if relative_args else 8 + len(values) + 4))
        values += arguments
        return packed('HBBi', 11, 0, entry_preempt, 42) + values

    def exit_data(address, depth, start, end, returned):
        return (packed('HBBi', 12, 0, exit_preempt, 42) + packed(word, address_base + address) +
                packed('IIQQ', depth, 0, base + start, base + end) +
                (packed(word, returned) if retval else b''))

    records = [(0, entry_data(0x1000, 0)), (101, entry_data(0x1100, 1)),
               (310, exit_data(0x1100, 1, 101, 310, (1 << (width * 8)) - 2)),
               (513, exit_data(0x1000, 0, 0, 513, 0))]
    if flag_cases is not None:
        records = []
        for index, (common_flags, preempt) in enumerate(flag_cases):
            for timestamp, record in ((index * 10, entry_data(0x1100, 0)),
                                      (index * 10 + 1, exit_data(0x1100, 0, index * 10, index * 10 + 1, 0))):
                updated = bytearray(record)
                updated[2:4] = bytes((common_flags, preempt))
                records.append((timestamp, bytes(updated)))
    if kvm_only:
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
        records.extend([(200, switching_data(42, 43, 2)), (250, switching_data(43, 42, 0)),
                        (225, packed('HBBi', 14, 0, wakeup_preempt, 43) + b'worker\0'.ljust(16, b'\0') +
                         packed('iii', 42, 120, 0))])
        if blocked_reason:
            records.append((220, packed('HBBii' + ('4x' if width == 8 else '') + word + 'B3x',
                                        17, 0, 1, 42, 42, address_base + 0x1100, 1)))
        records.sort(key=lambda item: item[0])
    payload = b''
    previous = 0
    for timestamp, data in records:
        length = len(data) // 4
        delta = timestamp - previous
        header_value = (length << 27 | delta) if endian == '>' else (delta << 5 | length)
        payload += packed('I', header_value) + data
        previous = timestamp
    flags = len(payload)
    trailer = b''
    if lost:
        flags |= 1 << 31
        if lost > 0:
            flags |= 1 << 30
            trailer = packed(word, lost)
    page = packed('Q' + word, base, flags) + payload + trailer
    offset = (len(metadata) + 16 + 8 + len(clock_text) + 4095) // 4096 * 4096
    metadata += packed('QQ', 0 if empty_top else offset, 0 if empty_top else 4096) + sized(clock_text)
    result = metadata.ljust(offset, b'\0') + (b'' if empty_top else page.ljust(4096, b'\0'))
    if instance:
        suboffset = len(result)
        marker = metadata.index(buffer_option) + 6
        result = result[:marker] + packed('Q', suboffset) + result[marker + 8:]
        result += b'flyrecord\0' + packed('QQ', suboffset + 4096, 4096)
        result += sized(clock_text)
        instance_page = packed('Q', base + 4096) + page[8:]
        result = result.ljust(suboffset + 4096, b'\0') + instance_page.ljust(4096, b'\0')
    return result
