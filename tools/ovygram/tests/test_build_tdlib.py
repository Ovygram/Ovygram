"""Offline contract tests. Only the Windows Actions runner compiles or loads TDLib."""
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).parents[1]))
import build_tdlib


class TdlibTests(unittest.TestCase):
    def test_windows_job_stages_only_dll_and_notices(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            output = root / 'outputs'
            paths = [
                'ports/installed/x64-windows/tools/gperf/gperf.exe',
                'ports/installed/x64-windows-static/share/openssl/copyright',
                'ports/installed/x64-windows-static/share/zlib/copyright',
                'td/LICENSE_1_0.txt', 'td-build/tdjson.dll', 'td-build/tdjson.pdb',
            ]
            for name in paths:
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'fixture')
            with (patch.dict(os.environ, GITHUB_WORKSPACE=folder, GITHUB_OUTPUT=str(output)),
                  patch.object(build_tdlib.subprocess, 'run') as run,
                  patch.object(build_tdlib, 'check_library') as check):
                build_tdlib.main()
            check.assert_called_once_with(root / 'tdlib/tdjson.dll')
            self.assertTrue(all(call.kwargs['check'] for call in run.call_args_list))
            self.assertIn('-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded', run.call_args_list[-2].args[0])
            self.assertIn('-DVCPKG_TARGET_TRIPLET=x64-windows-static', run.call_args_list[-2].args[0])
            self.assertEqual({p.name for p in (root / 'tdlib').iterdir()}, {
                'tdjson.dll', 'TDLib-LICENSE.txt', 'openssl-LICENSE.txt', 'zlib-LICENSE.txt'})
            self.assertEqual(output.read_text().strip(), 'sha256=' + hashlib.sha256(b'fixture').hexdigest())

    def test_non_standalone_library_fails_before_loading(self):
        for name in (b'VCRUNTIME140_1.dll', b'libcrypto-3-x64.dll', b'ZLIB1.dll'):
            with (self.subTest(name=name),
                  patch.object(build_tdlib.subprocess, 'check_output', return_value=name),
                  patch.object(build_tdlib.ctypes, 'CDLL') as loader,
                  self.assertRaisesRegex(RuntimeError, 'Non-standalone')):
                build_tdlib.check_library('tdjson.dll')
            loader.assert_not_called()
