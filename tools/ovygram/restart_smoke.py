"""Exercise the Windows updater in a temporary installation, without a Telegram profile."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import venv
import zipfile


PARENT = """\
import ctypes
from ctypes import wintypes
import sys

kernel = ctypes.WinDLL("kernel32", use_last_error=True)
kernel.GetCurrentProcess.argtypes = ()
kernel.GetCurrentProcess.restype = wintypes.HANDLE
kernel.GetProcessTimes.argtypes = (wintypes.HANDLE,) + (ctypes.POINTER(wintypes.FILETIME),) * 4
kernel.GetProcessTimes.restype = wintypes.BOOL
times = [wintypes.FILETIME() for _ in range(4)]
if not kernel.GetProcessTimes(kernel.GetCurrentProcess(), *map(ctypes.byref, times)):
    raise ctypes.WinError(ctypes.get_last_error())
created = times[0]
print((created.dwHighDateTime << 32) | created.dwLowDateTime, flush=True)
sys.stdin.read()
"""

CLIENT = """\
import json
import sys
with open("launches.jsonl", "a", encoding="utf-8") as log:
    print(json.dumps(sys.argv[1:]), file=log)
"""


def check_relaunch(helper, root, case):
    target = root / 'Scripts'
    log = target / 'launches.jsonl'
    log.unlink(missing_ok=True)
    marker = target / 'updated.txt'
    marker.unlink(missing_ok=True)
    package = root / 'ready.zip'
    options = ['--restart-only']
    if case != 'restart':
        with zipfile.ZipFile(package, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.writestr(marker.name, 'updated')
        digest = hashlib.sha256(package.read_bytes()).hexdigest()
        options = ['--package', package, '--sha256', digest if case == 'install' else '0' * 64]

    # The venv launcher stands in for the client and records its arguments.
    args = ['-workdir', str(root / 'тест профиля') + '\\', '-key', 'test']
    if case == 'restart':
        args.append('-tosettings')
    with subprocess.Popen([sys.executable, '-I', '-c', PARENT],
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as parent:
        created = parent.stdout.readline().strip()
        if not created.isdecimal():
            raise RuntimeError('Failed to identify test parent')
        process = subprocess.Popen([
            helper, *options, '--target', target, '--exe', 'python.exe',
            '--pid', str(parent.pid), '--created', created,
            '--relaunch-args', '-I', '-c', CLIENT, *args,
        ])
        try:
            try:
                process.wait(timeout=1)
            except subprocess.TimeoutExpired:
                pass
            if process.poll() is not None or log.exists() or marker.exists():
                raise RuntimeError(f'{case}: helper did not wait for the parent')
        finally:
            parent.communicate(timeout=10)
        result = process.wait(timeout=30)
    if result != (5 if case == 'bad-hash' else 0):
        raise RuntimeError(f'{case}: unexpected updater exit code {result}')
    launches = [json.loads(line) for line in log.read_text(encoding='utf-8').splitlines()]
    if launches != [[*args, '-noupdate']] or marker.exists() != (case == 'install'):
        raise RuntimeError(f'{case}: incorrect install or relaunch {launches!r}')
    print(f'{case}: restarted once with the original profile')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='Ovygram restart ') as directory:
        venv.EnvBuilder(with_pip=False).create(directory)
        for scenario in ('restart', 'install', 'bad-hash'):
            check_relaunch(Path(sys.argv[1]).resolve(strict=True), Path(directory), scenario)
