"""Check release packaging diagnostics without building KernelShark."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class KernelSharkPackageTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which('bash') and hasattr(os, 'geteuid'), 'requires a Unix shell')
    def test_portable_package_rejects_shared_trace_build(self):
        script = Path(__file__).resolve().parents[1] / 'integrations/kernelshark/package.sh'
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            local_script = root / 'integrations/kernelshark/package.sh'
            local_script.parent.mkdir(parents=True)
            shutil.copyfile(script, local_script)
            build = root / 'build/kernelshark'
            for name, content in (
                ('src/KsCmakeDef.hpp', '#define FG_KERNELSHARK_STATIC_TRACE 0\n'),
                ('bin/kernelshark', '#!/usr/bin/env bash\n'),
                ('lib/plugin-funcgraph.so', 'placeholder\n'),
            ):
                path = build / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content, encoding='ascii')
            (build / 'bin/kernelshark').chmod(0o755)
            output = root / 'dist'
            env = dict(os.environ)
            env.pop('FG_BUNDLE_DESKTOP_RUNTIME', None)
            result = subprocess.run(['bash', local_script, output], capture_output=True, text=True,
                                    env=env, timeout=5)
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn('requires statically linked trace libraries', result.stderr)
            self.assertIn('--build', result.stderr)
            self.assertFalse(output.exists())
