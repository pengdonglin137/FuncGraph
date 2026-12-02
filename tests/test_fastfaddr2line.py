"""fastfaddr2line.py: symbol matching (pure) and, optionally, agreement with the kernel's faddr2line."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from collections import defaultdict
from unittest.mock import patch

import helpers
from fglib.inline import parse_chain
from fglib.resolver import AddressResolver

sys.path.insert(0, helpers.ROOT)
try:
    import fastfaddr2line as ff
except ImportError as e:      # pyelftools missing
    ff = None
    IMPORT_ERROR = str(e)


def table(entries, sec_end=0x2000):
    """entries: [(name, addr)] in one .text section."""
    sec = ff.Section('.text', 0x1000, sec_end)
    by_name = defaultdict(list)
    for name, addr in sorted(entries, key=lambda x: x[1]):
        s = ff.Symbol(name, addr, 0, '.text')
        sec.symbols.append(s)
        by_name[name].append(s)
    sec.addr_list = [s.addr for s in sec.symbols]
    return by_name, {'.text': sec}


@unittest.skipIf(ff is None, 'fastfaddr2line not importable (pyelftools?)')
class SymbolizerTest(unittest.TestCase):
    def test_toolchain_selection(self):
        cases = [('', '', 'addr2line'), ('aarch64-linux-gnu', '', 'aarch64-linux-gnu-addr2line'),
                 ('aarch64-linux-gnu-', '1', 'llvm-addr2line'), ('', '-20', 'llvm-addr2line-20'),
                 ('', '/opt/llvm/bin/', '/opt/llvm/bin/llvm-addr2line')]
        for cross_compile, llvm, command in cases:
            with self.subTest(llvm=llvm, cross_compile=cross_compile), patch.object(ff.subprocess, 'Popen') as start, \
                    patch.object(ff.select, 'poll'):
                with ff.Addr2Line('/build/vmlinux', cross_compile, env={'LLVM': llvm}):
                    self.assertEqual(start.call_args.args[0], [command, '--functions', '--pretty-print', '--inlines',
                                                               '--addresses', '--exe=/build/vmlinux'])
        with patch.dict(os.environ, {'LLVM': '-20'}), patch.object(ff.subprocess, 'Popen') as start, \
                patch.object(ff.select, 'poll'):
            with ff.Addr2Line('/build/vmlinux'):
                self.assertEqual(start.call_args.args[0][0], 'llvm-addr2line-20')

    def test_response_framing(self):
        script = '''
import sys
for line in sys.stdin:
    address = int(line, 16)
    print(f"0x{address:x}: {'inner at /src/entry.c:3' if address else '?? ??:0'}", flush=True)
    print(' (inlined by) outer at /src/entry.c:9', flush=True)
'''
        with patch.object(ff.subprocess, 'Popen', side_effect=self.symbolizer(script, subprocess.Popen)):
            with ff.Addr2Line('unused') as resolver:
                self.assertEqual(resolver.query(0)[0], '?? ??:0')
                self.assertEqual(resolver.query(42), ['inner at /src/entry.c:3', ' (inlined by) outer at /src/entry.c:9'])
                self.assertEqual(resolver.query(7)[0], 'inner at /src/entry.c:3')

    def test_bad_response_reaps_child(self):
        cases = [
            ('import time; time.sleep(30)', TimeoutError),
            ('pass', (EOFError, BrokenPipeError)),
            ('print("X" * 65537, flush=True)', ValueError),
        ]
        for script, error in cases:
            with self.subTest(error=error), \
                    patch.object(ff.subprocess, 'Popen', side_effect=self.symbolizer(script, subprocess.Popen)):
                with self.assertRaises(error), ff.Addr2Line('unused') as resolver:
                    resolver.query(42, timeout=1)
                self.assertIsNotNone(resolver.proc.poll())

    @staticmethod
    def symbolizer(script, popen):
        def start(_command, **kwargs):
            return popen([sys.executable, '-c', script], **kwargs)
        return start


@unittest.skipIf(ff is None, 'fastfaddr2line not importable (pyelftools?)')
class MatchTest(unittest.TestCase):
    def setUp(self):
        # foo: 0x1000-0x1100, foo_alias at same addr, bar.isra.0: 0x1100-0x1180, dup twice with different sizes
        self.by_name, self.secs = table([
            ('foo', 0x1000), ('foo_alias', 0x1000), ('bar.isra.0', 0x1100),
            ('dup', 0x1180), ('mid', 0x11c0), ('dup', 0x1200), ('tail', 0x1300)])

    def find(self, name, off, length, entry_offset=0):
        return ff.find_matching_symbol(name, off, length, self.by_name, self.secs, entry_offset=entry_offset)

    def test_exact_length(self):
        self.assertEqual(self.find('foo', 0x10, 0x100), (0x1000, '.text', 0x1010))

    def test_alias_length_uses_next_distinct_address(self):
        self.assertEqual(self.find('foo_alias', 0x20, 0x100)[2], 0x1020)

    def test_compiler_suffix_fuzzy(self):
        self.assertEqual(self.find('bar', 0x8, 0x80)[2], 0x1108)

    def test_duplicate_names_disambiguated_by_length(self):
        self.assertEqual(self.find('dup', 0x4, 0x40)[0], 0x1180)
        self.assertEqual(self.find('dup', 0x4, 0x100)[0], 0x1200)

    def test_entry_offset_only_at_entry(self):
        self.assertEqual(self.find('foo', 0, 0x100, entry_offset=8)[2], 0x1008)
        self.assertEqual(self.find('foo', 0x10, 0x100, entry_offset=8)[2], 0x1010)

    def test_last_symbol_length_from_section_end(self):
        self.assertEqual(self.find('tail', 0x4, 0xd00)[2], 0x1304)

    def test_unknown(self):
        self.assertIsNone(self.find('nope', 0, 0x10))


@unittest.skipUnless(ff is not None and all(shutil.which(tool) for tool in ['gcc', 'nm', 'objdump', 'addr2line']),
                     'GCC, binutils and pyelftools required for real inline DWARF')
class InlineDwarfTest(unittest.TestCase):
    def test_real_plain_and_listed_inline_chains_match_gnu_at_return_pc_minus_one(self):
        with tempfile.TemporaryDirectory(prefix='fg inline:123.') as directory:
            root = Path(directory)
            source = root / 'inline.c'
            source.write_text('''volatile int sink;
__attribute__((noinline, noclone)) int event(int value)
{
    sink = value;
    return value + 1;
}
static __attribute__((always_inline)) inline int helper_inner(int value)
{
    return event(value) + 2;
}
static __attribute__((always_inline)) inline int helper_outer(int value)
{
    return helper_inner(value) + 3;
}
__attribute__((noinline, noclone)) int traced(int value)
{
    return helper_outer(value) + 4;
}
int main(int count, char **values)
{
    return traced(count);
}
''', encoding='utf-8')
            binary = root / 'inline'
            subprocess.run(['gcc', '-O2', '-g', '-fno-optimize-sibling-calls',
                            '-o', str(binary), str(source)], check=True, capture_output=True, timeout=60)
            symbols = subprocess.check_output(['nm', '-S', str(binary)], text=True, timeout=30)
            symbol = re.search(r'^([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+\w\s+traced$', symbols, re.M)
            self.assertIsNotNone(symbol)
            entry, size = (int(part, 16) for part in symbol.groups())
            assembly = subprocess.check_output(['objdump', '-d', '--disassemble=traced', str(binary)],
                                               text=True, timeout=30).splitlines()
            call = next(index for index, line in enumerate(assembly)
                        if re.search(r'\b(?:callq?|bl)\b.*<event>', line))
            following = re.match(r'\s*([0-9a-fA-F]+):', assembly[call + 1])
            self.assertIsNotNone(following)
            address = int(following.group(1), 16) - 1
            reference = subprocess.check_output(['addr2line', '-afi', '-e', str(binary), hex(address)],
                                                text=True, timeout=30).splitlines()[1:]
            expected = []
            for function, location in zip(reference[0::2], reference[1::2]):
                match = re.fullmatch(r'(.+):([0-9]+)(?:\s+\(discriminator [0-9]+\))?', location)
                self.assertIsNotNone(match)
                expected.append([function, match.group(1), int(match.group(2))])
            expected.reverse()
            self.assertEqual([frame[0] for frame in expected], ['traced', 'helper_outer', 'helper_inner'])
            self.assertTrue(all(frame[1] == str(source) for frame in expected))
            selector = 'traced+' + hex(address - entry) + '/' + hex(size)
            resolver = AddressResolver(str(Path(helpers.ROOT) / 'fastfaddr2line.py'), str(binary))
            with patch.dict(os.environ, {'CROSS_COMPILE': ''}):
                for listed in [False, True]:
                    with self.subTest(listed=listed):
                        positions = resolver.resolve_batch([selector], use_list=listed)[selector]
                        self.assertEqual(parse_chain(positions), expected)
                        if listed:
                            self.assertIn('>' + str(expected[-1][2]) + '<', positions)


@unittest.skipIf(ff is None or not os.environ.get('FG_VMLINUX'), 'set FG_VMLINUX (and FG_KERNEL_SRC) to compare with scripts/faddr2line')
class AgainstKernelTest(unittest.TestCase):
    ADDRS = ['vfs_read+0x10', 'mutex_unlock+0x8', 'path_lookupat+0x84']

    def test_same_file_line_as_kernel_tool(self):
        vml = os.environ['FG_VMLINUX']
        src = os.environ.get('FG_KERNEL_SRC', os.path.dirname(vml))
        kernel_tool = os.path.join(src, 'scripts', 'faddr2line')
        if not os.path.exists(kernel_tool):
            self.skipTest('no scripts/faddr2line')
        def last_source(output):
            return [line.rsplit(' at ', 1)[-1].split('/')[-1].split()[0]
                    for line in output.splitlines() if ' at ' in line][-1:]

        for address in self.ADDRS:
            with self.subTest(addr=address):
                ref = subprocess.run([kernel_tool, vml, address], check=True,
                                     capture_output=True, text=True).stdout
                selector = re.search(r'^' + re.escape(address) + r'/0x[0-9a-fA-F]+:$', ref, re.M)
                self.assertIsNotNone(selector, f'kernel faddr2line supplied no symbol bounds: {ref!r}')
                fast = subprocess.run([sys.executable, os.path.join(helpers.ROOT, 'fastfaddr2line.py'),
                                       vml, selector.group(0)[:-1]], check=True,
                                      capture_output=True, text=True).stdout
                self.assertTrue(last_source(ref), f'kernel faddr2line resolved nothing: {ref!r}')
                self.assertEqual(last_source(fast), last_source(ref), f'fast={fast!r} ref={ref!r}')


if __name__ == '__main__':
    unittest.main()
