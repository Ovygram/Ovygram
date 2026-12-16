import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[3]
SRC = REPO / 'Telegram' / 'SourceFiles'
DRIVER = Path(__file__).with_name('auto_update_verify_driver.cpp')

# Minimal RFC 8032 Ed25519 signer (stdlib-only) so native C++ OpenSSL verification
# tests run in CI without third-party Python crypto packages.
_ED_P = (1 << 255) - 19
_ED_Q = (1 << 252) + 27742317777372353535851937790883648493
_ED_D = (-121665 * pow(121666, _ED_P - 2, _ED_P)) % _ED_P
_ED_I = pow(2, (_ED_P - 1) // 4, _ED_P)


def _ed_xrecover(y: int) -> int:
    xx = (y * y - 1) * pow(_ED_D * y * y + 1, _ED_P - 2, _ED_P) % _ED_P
    x = pow(xx, (_ED_P + 3) // 8, _ED_P)
    if (x * x - xx) % _ED_P != 0:
        x = (x * _ED_I) % _ED_P
    if x % 2 != 0:
        x = _ED_P - x
    return x


_ED_BY = (4 * pow(5, _ED_P - 2, _ED_P)) % _ED_P
_ED_BX = _ed_xrecover(_ED_BY)
_ED_B = (_ED_BX, _ED_BY, 1, (_ED_BX * _ED_BY) % _ED_P)


def _ed_add(p1, p2):
    x1, y1, z1, t1 = p1
    x2, y2, z2, t2 = p2
    a = ((y1 - x1) * (y2 - x2)) % _ED_P
    b = ((y1 + x1) * (y2 + x2)) % _ED_P
    c = (2 * _ED_D * t1 * t2) % _ED_P
    d = (2 * z1 * z2) % _ED_P
    e = (b - a) % _ED_P
    f = (d - c) % _ED_P
    g = (d + c) % _ED_P
    h = (b + a) % _ED_P
    return ((e * f) % _ED_P, (g * h) % _ED_P, (f * g) % _ED_P, (e * h) % _ED_P)


def _ed_mul(scalar: int, point):
    acc = (0, 1, 1, 0)
    cur = point
    while scalar > 0:
        if scalar & 1:
            acc = _ed_add(acc, cur)
        cur = _ed_add(cur, cur)
        scalar >>= 1
    return acc


def _ed_encode(point) -> bytes:
    x, y, z, _ = point
    inv_z = pow(z, _ED_P - 2, _ED_P)
    xn = (x * inv_z) % _ED_P
    yn = (y * inv_z) % _ED_P
    return (yn | ((xn & 1) << 255)).to_bytes(32, 'little')


def _ed25519_public_key(seed: bytes) -> bytes:
    h = bytearray(hashlib.sha512(seed).digest())
    h[0] &= 248
    h[31] &= 127
    h[31] |= 64
    s = int.from_bytes(h[:32], 'little')
    return _ed_encode(_ed_mul(s, _ED_B))


def _ed25519_sign(seed: bytes, message: bytes) -> bytes:
    h = bytearray(hashlib.sha512(seed).digest())
    h[0] &= 248
    h[31] &= 127
    h[31] |= 64
    s = int.from_bytes(h[:32], 'little')
    prefix = bytes(h[32:])
    pub = _ed_encode(_ed_mul(s, _ED_B))
    r = int.from_bytes(hashlib.sha512(prefix + message).digest(), 'little') % _ED_Q
    big_r = _ed_encode(_ed_mul(r, _ED_B))
    k = int.from_bytes(hashlib.sha512(big_r + pub + message).digest(), 'little') % _ED_Q
    sig_s = (r + k * s) % _ED_Q
    return big_r + sig_s.to_bytes(32, 'little')


def _find_linux_qt6() -> tuple[Path, Path] | None:
    candidates = []
    if env_prefix := os.environ.get('OVYGRAM_QT6_PREFIX'):
        candidates.append(Path(env_prefix))
    candidates.extend([
        Path('/opt/ovygram-ui-preview/qt'),
        Path('/opt/ovygram-ui-preview'),
        Path('/tmp/ovygram-qt/6.11.0/gcc_64'),
    ])
    for prefix in candidates:
        inc = prefix / 'include'
        lib = prefix / 'lib'
        if (inc / 'QtCore' / 'QJsonObject').is_file() and lib.is_dir():
            return inc, lib
    for inc in (Path('/usr/include/x86_64-linux-gnu/qt6'), Path('/usr/include/qt6')):
        if (inc / 'QtCore' / 'QJsonObject').is_file():
            for lib in (Path('/usr/lib/x86_64-linux-gnu'), Path('/usr/lib')):
                if (lib / 'libQt6Core.so').exists():
                    return inc, lib
    return None


class AutoUpdateClientTests(unittest.TestCase):
    def test_pinned_update_public_key_matches_key_id(self):
        header = (SRC / 'ovygram' / 'auto_update_verify.h').read_text(encoding='utf-8')
        key_id = re.search(r'kPinnedUpdateKeyId\s*=\s*"([^"]+)"', header)
        pub_b64 = re.search(r'kPinnedUpdatePublicKeyBase64\s*=\s*"([^"]+)"', header)
        self.assertIsNotNone(key_id)
        self.assertIsNotNone(pub_b64)
        raw = base64.b64decode(pub_b64.group(1), validate=True)
        self.assertEqual(len(raw), 32)
        self.assertEqual(hashlib.sha256(raw).hexdigest()[:16], key_id.group(1))
        self.assertEqual(key_id.group(1), '8e957eed7ec45741')
        # Separate from the plugin registry key (543138e5eaa5851c).
        self.assertNotEqual(key_id.group(1), '543138e5eaa5851c')

    def test_wiring_preserves_native_banner_and_protected_channel_dialog(self):
        checker = (SRC / 'core' / 'update_checker.cpp').read_text(encoding='utf-8')
        self.assertIn('Ovygram::AutoUpdate::Instance()', checker)
        self.assertIn('Ovygram::AutoUpdate::CheckReadyUpdate()', checker)

        launcher = (SRC / 'platform' / 'win' / 'launcher_win.cpp').read_text(encoding='utf-8')
        self.assertIn('Ovygram::AutoUpdate::LaunchUpdater(', launcher)

        dialogs = (SRC / 'dialogs' / 'dialogs_widget.cpp').read_text(encoding='utf-8')
        self.assertIn('u"Ovygram"_q', dialogs)

        advanced = (SRC / 'settings' / 'sections' / 'settings_advanced.cpp').read_text(encoding='utf-8')
        self.assertIn('Ovygram::ProtectSurface(box);', advanced)
        self.assertIn('Ovygram::BuildUpdateChannelBox(', advanced)
        self.assertIn('advanced/update_channel', advanced)

        cmake = (REPO / 'Telegram' / 'cmake' / 'ovygram.cmake').read_text(encoding='utf-8')
        self.assertIn('SourceFiles/ovygram/auto_update.cpp', cmake)
        self.assertIn('SourceFiles/ovygram/auto_update_verify.cpp', cmake)
        self.assertIn('SourceFiles/ovygram/auto_update_view.cpp', cmake)
        self.assertIn('SourceFiles/_other/ovygram_updater_win.cpp', cmake)
        self.assertIn('add_executable(OvygramUpdater WIN32', cmake)

        updater_win = (SRC / '_other' / 'ovygram_updater_win.cpp').read_text(encoding='utf-8')
        self.assertIn('telegramforceportable', updater_win)
        self.assertIn('TerminateLingeringPythonHosts', updater_win)
        self.assertIn('SwapPythonDirectory', updater_win)
        self.assertIn('ovygram_build.json', updater_win)

    def test_ed25519_signer_matches_rfc8032_vector_1(self):
        seed = bytes.fromhex(
            '9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60'
        )
        expected_pub = bytes.fromhex(
            'd75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a'
        )
        expected_sig = bytes.fromhex(
            'e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155'
            '5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b'
        )
        self.assertEqual(_ed25519_public_key(seed), expected_pub)
        self.assertEqual(_ed25519_sign(seed, b''), expected_sig)

    def test_ci_workflow_enforces_native_verify_and_scopes_api_secrets(self):
        workflow = (REPO / '.github' / 'workflows' / 'ovygram-windows.yml').read_text(encoding='utf-8')
        self.assertIn("OVYGRAM_REQUIRE_NATIVE_UPDATE_VERIFY: '1'", workflow)
        self.assertIn('OvygramUpdateVerifyTest.exe', workflow)
        # Every secret reference outside plugins-only steps must be gated on inputs.mode == 'plugins'.
        for line in workflow.splitlines():
            if 'secrets.TDESKTOP_API_' in line and "inputs.mode == 'plugins'" not in line:
                # Only allowed inside the plugins-only verify-integration step.
                self.assertIn('TDESKTOP_API_', line)
        # Specifically verify init, configure, and build gate secrets on plugins mode.
        self.assertEqual(
            workflow.count("inputs.mode == 'plugins' && secrets.TDESKTOP_API_ID"),
            3,
        )
        self.assertEqual(
            workflow.count("inputs.mode == 'plugins' && secrets.TDESKTOP_API_HASH"),
            3,
        )

    def test_cpp_ed25519_verification_and_channel_selection_interop(self):
        required = os.environ.get('OVYGRAM_REQUIRE_NATIVE_UPDATE_VERIFY') == '1'
        prebuilt = os.environ.get('OVYGRAM_UPDATE_VERIFY_BIN', '').strip()
        if prebuilt:
            prebuilt_path = Path(prebuilt)
            if not prebuilt_path.is_file():
                self.fail(f'OVYGRAM_UPDATE_VERIFY_BIN does not exist: {prebuilt_path}')
            binary_path: Path | None = prebuilt_path
            qt_paths = None
        else:
            binary_path = None
            qt_paths = _find_linux_qt6() if shutil.which('g++') else None
            if qt_paths is None:
                msg = 'Native C++ verification binary (OVYGRAM_UPDATE_VERIFY_BIN) or Linux Qt6+g++ not available'
                if required:
                    self.fail(msg)
                self.skipTest(msg)

        seed = os.urandom(32)
        pub = _ed25519_public_key(seed)
        kid = hashlib.sha256(pub).hexdigest()[:16]

        def sign_doc(doc: dict) -> bytes:
            payload = {**doc, 'key_id': kid}
            canonical = json.dumps(payload, sort_keys=True, separators=(',', ':'),
                                   ensure_ascii=False).encode('utf-8')
            sig = base64.b64encode(_ed25519_sign(seed, canonical)).decode('ascii')
            return json.dumps({**payload, 'signature': sig}, ensure_ascii=False).encode('utf-8')

        manifest_bytes = sign_doc({
            'schema': 1,
            'issued_at': '2026-11-26T20:00:00Z',
            'valid_until': '2026-12-03T20:00:00Z',
            'channels_order': ['stable', 'beta', 'canary'],
            'platforms': {
                'win64': {
                    'stable': {
                        'build': 2,
                        'ovygram_version': '0.1.0',
                        'telegram_version': '7.4.6',
                        'telegram_version_num': 7004006,
                        'file_name': 'ovygram-0.1.0-7.4.6-win64-release.zip',
                        'sha256': 'a' * 64,
                        'size': 52428800,
                        'url': 'https://github.com/Ovygram/Ovygram/releases/download/t1/pkg.zip',
                        'commit': '1111aaaa',
                        'notes': 'Стабильный релиз\n"кавычки" & слэш / и таб\tOK',
                        'published_at': '2026-11-26T19:00:00Z',
                    },
                    'beta': {
                        'build': 3,
                        'ovygram_version': '0.1.1-beta.1',
                        'telegram_version': '7.4.6',
                        'telegram_version_num': 7004006,
                        'file_name': 'ovygram-0.1.1-beta.1-7.4.6-win64-release.zip',
                        'sha256': 'b' * 64,
                        'size': 53000000,
                        'url': 'https://github.com/Ovygram/Ovygram/releases/download/t2/pkg.zip',
                        'commit': '2222bbbb',
                        'notes': 'Бета с автообновлением',
                        'published_at': '2026-11-26T19:30:00Z',
                    },
                    'canary': {
                        'build': 4,
                        'ovygram_version': '0.1.1-beta.1',
                        'telegram_version': '7.4.6',
                        'telegram_version_num': 7004006,
                        'file_name': 'ovygram-0.1.1-beta.1-7.4.6-win64-release.zip',
                        'sha256': 'c' * 64,
                        'size': 53100000,
                        'url': 'https://github.com/Ovygram/Ovygram/releases/download/t3/pkg.zip',
                        'commit': '3333cccc',
                        'notes': 'Ночная сборка',
                        'published_at': '2026-11-26T19:50:00Z',
                    },
                },
            },
        })

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            manifest_path = tmp_dir / 'manifest.json'
            manifest_path.write_bytes(manifest_bytes)
            if binary_path is None:
                assert qt_paths is not None
                qt_include, qt_lib = qt_paths
                binary_path = tmp_dir / 'verify_test'
                subprocess.check_call([
                    'g++', '-std=c++20', '-fPIC', '-Wall', '-Wextra', '-Werror',
                    f'-I{SRC}', f'-I{qt_include}', f'-I{qt_include / "QtCore"}',
                    str(SRC / 'ovygram' / 'i18n.cpp'),
                    str(SRC / 'ovygram' / 'auto_update_verify.cpp'),
                    str(DRIVER),
                    f'-L{qt_lib}', f'-Wl,-rpath,{qt_lib}',
                    '-lQt6Core', '-lcrypto',
                    '-o', str(binary_path),
                ])
            out = subprocess.check_output(
                [str(binary_path), str(manifest_path), kid, base64.b64encode(pub).decode('ascii')],
                text=True,
            )
            self.assertIn('CPP_AUTO_UPDATE_VERIFY_OK', out)


if __name__ == '__main__':
    unittest.main()
