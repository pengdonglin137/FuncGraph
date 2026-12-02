"""Run one zero-based shard of the standard unittest discovery suite."""

import sys
import unittest


def flatten(suite):
    for test in suite:
        if isinstance(test, unittest.TestSuite):
            yield from flatten(test)
        else:
            yield test


def main(shard):
    index, count = map(int, shard.split('/'))
    if not 0 <= index < count:
        raise ValueError('expected zero-based INDEX/COUNT')
    loader = unittest.TestLoader()
    tests = list(flatten(loader.discover('.', 'test_*.py')))
    if loader.errors:
        raise SystemExit('\n'.join(loader.errors))
    selected = tests[index::count]
    if not selected:
        raise SystemExit('empty test shard: ' + shard)
    return unittest.TextTestRunner(verbosity=2).run(unittest.TestSuite(selected)).wasSuccessful()


if __name__ == '__main__':
    sys.exit(0 if main(sys.argv[1]) else 1)
