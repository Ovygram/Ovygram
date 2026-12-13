"""Build the pinned TDLib checkout in the dedicated Windows Actions job."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


def check_library(dll):
    # A developer image has redistributables that a clean Windows install may lack.
    imports = subprocess.check_output(['dumpbin', '/nologo', '/dependents', dll])
    if re.search(rb'(?i)\b(vcruntime|msvcp|libcrypto|libssl|zlib)[\w.-]*\.dll', imports):
        raise RuntimeError(f'Non-standalone TDLib dependencies: {imports!r}')
    # Limit dependency resolution to the DLL directory and System32.
    lib = ctypes.CDLL(str(dll), winmode=0x100 | 0x800)
    for method in ('create', 'send', 'receive', 'destroy'):
        getattr(lib, 'td_json_client_' + method)
    execute = lib.td_json_client_execute
    execute.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    execute.restype = ctypes.c_char_p
    version = json.loads(execute(None, b'{"@type":"getOption","name":"version"}'))
    if version.get('value') != '1.8.72':
        raise RuntimeError(f'Unexpected TDLib version: {version}')


def main():
    root = Path(os.environ['GITHUB_WORKSPACE'])
    ports = root / 'ports'
    td = root / 'td'
    build = root / 'td-build'
    output = root / 'tdlib'
    triplet = 'x64-windows-static'
    installed = ports / 'installed' / triplet
    os.environ['VCPKG_ROOT'] = str(ports)
    subprocess.run([ports / 'bootstrap-vcpkg.bat', '-disableMetrics'], cwd=ports, check=True)
    subprocess.run([ports / 'vcpkg.exe', 'install', 'gperf:x64-windows',
                    f'openssl:{triplet}', f'zlib:{triplet}'], cwd=ports, check=True)
    gperf = ports / 'installed/x64-windows/tools/gperf/gperf.exe'
    if not gperf.is_file():
        raise RuntimeError(f'Missing generator: {gperf}')
    subprocess.run([
        'cmake', '-S', td, '-B', build, '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF',
        '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
        f'-DCMAKE_TOOLCHAIN_FILE={ports.as_posix()}/scripts/buildsystems/vcpkg.cmake',
        f'-DVCPKG_TARGET_TRIPLET={triplet}', f'-DGPERF_EXECUTABLE={gperf.as_posix()}',
        '-DOPENSSL_USE_STATIC_LIBS=TRUE', '-DOPENSSL_MSVC_STATIC_RT=TRUE',
        '-DTD_ENABLE_PCH=ON', '-DTD_INSTALL_STATIC_LIBRARIES=OFF',
    ], check=True)
    subprocess.run(['cmake', '--build', build, '--target', 'tdjson', '--parallel', '2'], check=True)
    output.mkdir(exist_ok=True)
    dll = output / 'tdjson.dll'
    shutil.copyfile(build / dll.name, dll)
    check_library(dll)
    shutil.copyfile(td / 'LICENSE_1_0.txt', output / 'TDLib-LICENSE.txt')
    for name in ('openssl', 'zlib'):
        shutil.copyfile(installed / 'share' / name / 'copyright', output / f'{name}-LICENSE.txt')
    digest = hashlib.sha256(dll.read_bytes()).hexdigest()
    print(f'TDLib x64: {dll.stat().st_size} bytes, SHA-256 {digest}')
    with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as stream:
        stream.write(f'sha256={digest}\n')


if __name__ == '__main__':
    main()
