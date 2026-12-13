import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import uuid
import zipfile


def read_version_constant(name, repo_root=None):
    root = Path(repo_root) if repo_root else Path(__file__).resolve().parents[2]
    header = root / 'Telegram/SourceFiles/core/version.h'
    content = header.read_text(encoding='utf-8')
    match = re.search(rf'\b{re.escape(name)}\s*=\s*"([^"]+)"', content)
    if not match:
        raise RuntimeError(f'{name} was not found in {header}.')
    return match.group(1)


UPSTREAM = '2ace1e894515be4cf8c9e9c69347346404effe42'
CLIENT_VERSION = '7.5.3'
OVYGRAM_VERSION = read_version_constant('OvygramVersionStr')
GIB = 1024 ** 3
# The engines set update=none for their JavaScript conformance suites.
OPTIONAL_SUBMODULES = {
    'Telegram/ThirdParty/nova-safe/tests/test262',
    'Telegram/ThirdParty/widget-sandbox/packages/ios/Sources/CQuickJS/quickjs/test262',
}


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value, indent=2), encoding='utf-8')
    temporary.replace(path)


def git(source, *arguments):
    return subprocess.check_output(
        ['git', '-C', str(source), *arguments], text=True).rstrip('\r\n')


def verify_source(source, expected=UPSTREAM):
    if git(source, 'rev-parse', 'HEAD') != expected:
        raise RuntimeError('Source does not match the expected commit.')
    modules = git(source, 'submodule', 'status', '--recursive').splitlines()
    invalid = [line for line in modules if line and line[0] in '-+U'
               and not (line[0] == '-' and line[42:] in OPTIONAL_SUBMODULES)]
    if invalid:
        raise RuntimeError('Submodule missing or not at its pinned revision:\n'
                           + '\n'.join(invalid))
    if git(source, 'status', '--porcelain', '--untracked-files=no'):
        raise RuntimeError('Baseline source has tracked modifications.')
    return modules


def stop_process(process):
    if process.poll() is not None:
        return
    if os.name == 'nt':
        subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       check=False)
    else:
        process.kill()
    process.wait(timeout=20)


def release_api_credentials():
    api_id = os.environ.get('TDESKTOP_API_ID', '').strip()
    api_hash = os.environ.get('TDESKTOP_API_HASH', '').strip()
    if not re.fullmatch(r'[1-9][0-9]*', api_id) or not re.fullmatch(r'[0-9a-fA-F]{32}', api_hash):
        raise RuntimeError('Release builds require valid TDESKTOP_API_ID and TDESKTOP_API_HASH secrets.')
    return api_id, api_hash


def redact_bytes(value, sensitive):
    for secret in sensitive:
        value = value.replace(secret.encode(), b'<redacted>')
    return value


def run_monitored(command, cwd, log, deadline, minimum_free=2 * GIB,
                  poll_seconds=2, sensitive=()):
    started = time.time()
    report_command = [redact_bytes(arg.encode(), sensitive).decode() for arg in command]
    result = {'command': report_command, 'started': started, 'status': 'running'}
    free = shutil.disk_usage(cwd).free
    result['minimum_free_bytes'] = free
    if free < minimum_free:
        raise RuntimeError(f'Insufficient disk: {free / GIB:.2f} GiB free.')
    if time.time() >= deadline:
        raise RuntimeError('Build time allowance exhausted before starting.')
    process = None
    log.parent.mkdir(parents=True, exist_ok=True)
    # Raw compiler output may contain CMake definitions. Keep it outside
    # the upload directory even if the process is interrupted.
    with (tempfile.TemporaryFile() if sensitive else log.open('w+b')) as stream:
        try:
            process = subprocess.Popen(command, cwd=cwd, stdout=stream,
                                       stderr=subprocess.STDOUT)
            heartbeat = 0
            while process.poll() is None:
                free = shutil.disk_usage(cwd).free
                result['minimum_free_bytes'] = min(
                    free, result['minimum_free_bytes'])
                if free < minimum_free:
                    raise RuntimeError(f'Disk reserve reached: {free / GIB:.2f} GiB.')
                if time.time() >= deadline:
                    raise RuntimeError('Build time allowance exhausted.')
                if time.monotonic() >= heartbeat:
                    print(f'Running {command[0]}; free {free / GIB:.2f} GiB', flush=True)
                    heartbeat = time.monotonic() + 45
                time.sleep(poll_seconds)
            result['returncode'] = process.returncode
            if process.returncode:
                raise RuntimeError(f'Command failed with code {process.returncode}; see {log.name}.')
            result['status'] = 'success'
        except BaseException as error:
            result['status'] = 'failed'
            result['error'] = redact_bytes(str(error).encode(), sensitive).decode()
            raise
        finally:
            if process is not None:
                stop_process(process)
            if sensitive:
                stream.seek(0)
                with log.open('wb') as clean:
                    for line in stream:
                        clean.write(redact_bytes(line, sensitive))
            if result['status'] == 'failed' and log.exists():
                with log.open('rb') as clean:
                    clean.seek(max(0, log.stat().st_size - 8000))
                    print(clean.read().decode('utf-8', errors='replace'), flush=True)
            result['seconds'] = round(time.time() - started, 2)
            write_json(log.with_suffix('.json'), result)
    return result


def write_sha256(path):
    with path.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    path.with_suffix(path.suffix + '.sha256').write_text(
        f'{digest}  {path.name}\n', encoding='utf-8')


TDLIB_LICENSES = ('TDLib-LICENSE.txt', 'openssl-LICENSE.txt', 'zlib-LICENSE.txt')


def verify_tdlib(directory, expected):
    library = directory / 'tdjson.dll'
    if not library.is_file() or not library.stat().st_size:
        raise RuntimeError('Missing TDLib library: tdjson.dll')
    with library.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != expected:
            raise RuntimeError('TDLib SHA-256 mismatch')
    for name in TDLIB_LICENSES:
        if not (directory / name).is_file() or not (directory / name).stat().st_size:
            raise RuntimeError(f'Missing TDLib notice: {name}')
    return library


def tdlib_options(root, expected):
    library = verify_tdlib(root / 'tdlib', expected)
    # CMake copies the runtime directory and then the pinned DLL.
    for name in TDLIB_LICENSES:
        shutil.copyfile(library.parent / name, root / 'plugin-python/python' / name)
    return ['-D', f'OVYGRAM_TDJSON_LIBRARY:FILEPATH={library.as_posix()}']


def package(source, target, plugins=False, configuration='Debug', *, tdlib_sha256=None):
    binary_name = 'Ovygram.exe' if plugins else 'Telegram.exe'
    binary_dir = source / 'out' / configuration
    executable = binary_dir / binary_name
    if not executable.is_file():
        raise RuntimeError('No compiled client executable; refusing to package.')
    helper = binary_dir / 'modules/x64/TelegramWidgetHelper.exe'
    if not helper.is_file():
        raise RuntimeError('TelegramWidgetHelper.exe is missing from the package directory.')
    updater = binary_dir / 'OvygramUpdater.exe'
    if plugins and not updater.is_file():
        raise RuntimeError('OvygramUpdater.exe is missing from the package directory.')
    runtime = binary_dir / 'python'
    if plugins and not (runtime / 'ovygram_host.dll').is_file():
        raise RuntimeError('Python host DLL is missing from the package directory.')
    if plugins:
        verify_tdlib(runtime, tdlib_sha256)
    target.mkdir(parents=True, exist_ok=True)
    name = 'ovygram' if plugins else 'upstream-baseline'
    if plugins:
        ovygram_version = (
            read_version_constant('OvygramVersionStr', source)
            if (source / 'Telegram/SourceFiles/core/version.h').is_file()
            else OVYGRAM_VERSION
        )
        version = f'{ovygram_version}-{CLIENT_VERSION}'
    else:
        version = CLIENT_VERSION
    archive = target / f'{name}-{version}-win64-{configuration.lower()}.zip'
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as output:
        output.write(executable, binary_name)
        if plugins:
            output.write(updater, 'OvygramUpdater.exe')
        output.write(helper, helper.relative_to(binary_dir).as_posix())
        output.writestr('TelegramForcePortable', '')
        if plugins:
            for path in sorted(runtime.rglob('*')):
                if path.is_file():
                    output.write(path, path.relative_to(binary_dir).as_posix())
            if (binary_dir / 'd3dcompiler_47.dll').is_file():
                output.write(binary_dir / 'd3dcompiler_47.dll', 'd3dcompiler_47.dll')
            output.writestr('README.txt',
                            f'Ovygram {configuration} build.\n')
        else:
            output.writestr('BASELINE.txt',
                            'Unmodified upstream source. Test API credentials. '
                            'No Python plugins yet. Not a production release.\n')
    write_sha256(archive)
    return archive


def package_installer(source, archive, iscc):
    installer = archive.with_name(archive.stem.removesuffix('-release') + '-setup.exe')
    app_guid = str(uuid.UUID(read_version_constant('AppId', source))).upper()
    version = archive.stem.removeprefix('ovygram-').removesuffix('-win64-release')
    with tempfile.TemporaryDirectory(prefix='ovygram-setup-') as staging:
        with zipfile.ZipFile(archive) as package:
            files = [name for name in package.namelist() if name != 'TelegramForcePortable']
            package.extractall(staging, files)
        subprocess.run([
            str(iscc), '/Qp', f'/DAppGuid={app_guid}', f'/DAppVersion={version}',
            f'/DPayloadDir={staging}', f'/O{installer.parent}', f'/F{installer.stem}',
            str(source / 'Telegram/build/ovygram_setup.iss'),
        ], check=True)
    if not installer.is_file() or not installer.stat().st_size:
        raise RuntimeError('Inno Setup did not write the Windows installer.')
    write_sha256(installer)
    return installer


def cache_identity(source, toolchain):
    inputs = {key: toolchain[key] for key in (
        'image_version', 'msvc', 'sdk', 'python_version')}
    inputs['source'] = UPSTREAM
    inputs['recipe'] = hashlib.sha256(
        (source / 'Telegram/build/prepare/prepare.py').read_bytes()).hexdigest()
    inputs['build_root'] = str(source.parent.resolve()).lower()
    inputs['cache_implementation'] = hashlib.sha256(
        Path(__file__).with_name('dependency_cache.py').read_bytes()
        + Path(__file__).with_name('prepare_group.py').read_bytes()).hexdigest()
    digest = hashlib.sha256(json.dumps(inputs, sort_keys=True).encode()).hexdigest()
    return f'pd-win64-qt6-debug-v2-{digest}'


def release_cache_identity(debug_identity):
    release_script = Path(__file__).with_name('prepare_release_group.py')
    digest = hashlib.sha256(debug_identity.encode() + release_script.read_bytes()).hexdigest()
    return f'pd-win64-qt6-release-v1-{digest}'


def release_seed_identity(build_root, toolchain):
    # The v7.4.6 snapshots store absolute paths. On the same toolchain and
    # workspace, prepare.py rebuilds the stages whose recipe or inputs changed.
    if (CLIENT_VERSION == '7.5.3'
            and str(build_root).lower() == r'd:\a\ovygram\ovygram\tbuild'
            and toolchain['image'] == 'win25-vs2026'
            and toolchain['msvc'] == '14.44.35207'
            and toolchain['sdk'].rstrip('\\') == '10.0.26100.0'
            and toolchain.get('cmake_version') == 'cmake version 4.5.0'
            and toolchain['python_version'] == 'Python 3.12.10'):
        return 'pd-win64-qt6-release-v1-05e53c075bd633159dccba1dbca63d0aaf61e2eecc6bec2f9fa059a637aa20ae'
    return ''


def cache_size(paths):
    total = 0
    for path in paths:
        if not path.exists():
            continue
        for directory, _, files in os.walk(path, followlinks=False):
            for name in files:
                file = Path(directory) / name
                if file.is_symlink():
                    continue
                total += file.stat().st_size
    return total


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=[
        'init', 'verify', 'cache-key', 'cache-pack', 'cache-restore',
        'prepare-foundation', 'prepare-qt', 'prepare-extras',
        'configure', 'verify-integration', 'build', 'package', 'report'])
    parser.add_argument('--root', required=True, type=Path)
    parser.add_argument('--mode', choices=['inspect', 'build', 'plugin-smoke', 'plugins'], default='inspect')
    parser.add_argument('--group', choices=['foundation', 'qt', 'extras'])
    parser.add_argument('--require-cache', action='store_true')
    args = parser.parse_args()
    root = args.root.resolve()
    source = root / 'TBuild/tdesktop'
    reports = root / 'reports'
    state_path = reports / 'baseline.json'
    if args.action == 'init':
        write_json(state_path, {
            'upstream': UPSTREAM, 'mode': args.mode, 'started': time.time(),
            'deadline': time.time() + 345 * 60,
            'initial_free_bytes': shutil.disk_usage(root).free,
            'status': 'initialized', 'stage': 'preflight',
            'configuration': 'Release' if args.mode == 'plugins' else 'Debug',
            'plugins_implemented': args.mode == 'plugins',
        })
        if args.mode == 'plugins':
            release_api_credentials()
        return
    state = json.loads(state_path.read_text(encoding='utf-8'))
    if args.action in ('cache-key', 'cache-pack', 'cache-restore'):
        import dependency_cache
        toolchain = json.loads((reports / 'toolchain.json').read_text(encoding='utf-8-sig'))
        debug_identity = cache_identity(source, toolchain)
        identity = debug_identity
        release_fallback = ''
        release_seed = ''
        if state['configuration'] == 'Release':
            identity = release_cache_identity(debug_identity)
            release_seed = release_seed_identity(source.parent.resolve(), toolchain)
            # These images use the same pinned MSVC and SDK. The November 16
            # image uses a newer CMake to consume the prebuilt libraries.
            compatible_images = {
                ('20261030.294.1', 'cmake version 4.4.5'): '20261103.298.1',
                ('20261103.298.1', 'cmake version 4.4.5'): '20261030.294.1',
                ('20261116.315.1', 'cmake version 4.5.0'): '20261103.298.1',
                ('20261129.326.1', 'cmake version 4.5.0'): '20261123.321.1',
            }
            fallback_image = compatible_images.get(
                (toolchain['image_version'], toolchain.get('cmake_version')))
            if (toolchain['image'] == 'win25-vs2026'
                    and fallback_image
                    and toolchain['msvc'] == '14.44.35207'
                    and toolchain['sdk'].rstrip('\\') == '10.0.26100.0'
                    and toolchain['python_version'] == 'Python 3.12.10'):
                release_fallback = release_cache_identity(
                    cache_identity(source, {**toolchain, 'image_version': fallback_image}))
        if args.action == 'cache-restore':
            if not args.group:
                parser.error('--group required')
            restored_key = os.getenv('RESTORED_CACHE_KEY', '')
            seeded = bool(release_seed and restored_key == f'{release_seed}-{args.group}')
            if restored_key == f'{debug_identity}-{args.group}':
                if args.require_cache and state['configuration'] == 'Release':
                    raise RuntimeError(
                        f'A Release dependency cache is required for {args.group}; '
                        'the restored Debug snapshot would require rebuilding. '
                        'Prepare Release dependencies separately, then retry on the same branch.')
                identity = debug_identity
            elif release_fallback and restored_key == f'{release_fallback}-{args.group}':
                identity = release_fallback
            elif seeded:
                identity = release_seed
            elif restored_key and restored_key != f'{identity}-{args.group}':
                raise RuntimeError('Unexpected dependency cache key.')
            restored = dependency_cache.restore(root, args.group, identity,
                                                preserve_local=seeded and args.group == 'extras')
            if args.require_cache and not restored:
                raise RuntimeError(
                    f'No compatible dependency cache for {args.group}. '
                    'Stopping before dependency preparation to preserve the build time allowance. '
                    'Prepare dependencies separately, then retry on the same branch.')
            print('Snapshot restored:', restored, '(v7.4.6 seed)' if seeded else '')
            return
        elif args.action == 'cache-key':
            value = (f'key={identity}\ndebug-key={debug_identity}\n'
                     f'release-fallback-key={release_fallback}\nrelease-seed-key={release_seed}')
        else:
            if not args.group:
                parser.error('--group required')
            result = dependency_cache.pack(root, args.group, identity)
            write_json(reports / f'cache-{args.group}.json', result)
            value = f"save={str(result['save']).lower()}"
        print(value)
        if os.environ.get('GITHUB_OUTPUT'):
            with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as stream:
                stream.write(value + '\n')
        return
    if args.action == 'report':
        state['job_result'] = os.environ.get('JOB_RESULT', 'unknown')
        state['elapsed_seconds'] = round(time.time() - state['started'], 2)
        state['final_free_bytes'] = shutil.disk_usage(root).free
        toolchain_path = reports / 'toolchain.json'
        if toolchain_path.exists():
            state['toolchain'] = json.loads(toolchain_path.read_text(encoding='utf-8-sig'))
        if state['mode'] == 'inspect':
            state['status'] = ('inspected' if state['toolchain']['status'] == 'ready'
                               else 'blocked') if 'toolchain' in state else 'blocked'
        write_json(state_path, state)
        summary = ('# Upstream baseline\n\n'
                   f"Mode: {state['mode']}\n\n"
                   f"Configuration: {state['configuration']}\n\n"
                   f"Status: {state['status']}\n\n"
                   f"Last stage: {state['stage']}\n\n"
                   f"Elapsed: {state['elapsed_seconds']} seconds\n\n"
                   f"Free disk: {state['final_free_bytes'] / GIB:.2f} GiB\n\n"
                   'A successful inspect run is not a compiled client.\n')
        if 'tdlib_bytes' in state:
            summary += (f"\nTDLib: {state['tdlib_bytes'] / 2**20:.2f} MiB on disk, "
                        f"{state['tdlib_zip_bytes'] / 2**20:.2f} MiB in the ZIP.\n")
        reports.joinpath('SUMMARY.md').write_text(summary, encoding='utf-8')
        if os.environ.get('GITHUB_STEP_SUMMARY'):
            with open(os.environ['GITHUB_STEP_SUMMARY'], 'a', encoding='utf-8') as stream:
                stream.write(summary)
        print(summary)
        return
    plugin_mode = state['mode'] in ('plugin-smoke', 'plugins')
    configuration = state['configuration']
    state['stage'] = args.action
    write_json(state_path, state)
    sensitive = ()
    try:
        if state['mode'] == 'plugins' and args.action in ('configure', 'verify-integration', 'build'):
            sensitive = release_api_credentials()
        if args.action == 'verify':
            expected = os.environ['GITHUB_SHA'] if plugin_mode else UPSTREAM
            state['source_commit'] = expected
            state['submodules'] = verify_source(source, expected)
            free = shutil.disk_usage(root).free
            if free < 20 * GIB:
                raise RuntimeError(f'Need 20 GiB initial reserve; available {free / GIB:.2f} GiB.')
        elif args.action == 'package':
            archive = package(source, root / 'artifacts', plugin_mode, configuration,
                              tdlib_sha256=state.get('tdlib_sha256'))
            state['archive'] = str(archive)
            if state['mode'] == 'plugins':
                with zipfile.ZipFile(archive) as bundle:
                    entry = bundle.getinfo('python/tdjson.dll')
                    with bundle.open(entry) as stream:
                        if hashlib.file_digest(stream, 'sha256').hexdigest() != state['tdlib_sha256']:
                            raise RuntimeError('TDLib changed during packaging')
                    state['tdlib_bytes'] = entry.file_size
                    state['tdlib_zip_bytes'] = entry.compress_size
                iscc = os.environ.get('OVYGRAM_ISCC')
                if not iscc:
                    raise RuntimeError('OVYGRAM_ISCC must point to the Inno Setup compiler.')
                state['installer'] = str(package_installer(source, archive, iscc))
            state['status'] = 'compiled'
        else:
            commands = {
                'configure': [sys.executable, str(source / 'Telegram/configure.py'),
                              '-G', 'Ninja Multi-Config',
                              '-D', f'CMAKE_CONFIGURATION_TYPES={configuration}',
                              '-D', 'CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=',
                              '-D', 'DESKTOP_APP_DISABLE_AUTOUPDATE=ON',
                              '-D', 'DESKTOP_APP_DISABLE_CRASH_REPORTS=ON'],
                'build': ['cmake', '--build', str(source / 'out'),
                          '--config', configuration, '--target', 'Telegram', '--parallel', '2'],
                'verify-integration': [
                    'cmake', '--build', str(source / 'out'), '--config', configuration,
                    '--parallel', '2', '--target', *(
                        f'Telegram/CMakeFiles/Telegram.dir/{configuration}/SourceFiles/' + unit + '.cpp.obj'
                        for unit in (
                            'core/plugin_runtime_bridge', 'core/application', 'core/launcher',
                            'core/click_handler_types', 'core/file_utilities', 'core/update_checker',
                            'passport/passport_panel_edit_scans',
                            'platform/win/launcher_win',
                            'ovygram/auto_update', 'ovygram/auto_update_verify', 'ovygram/auto_update_view',
                            'ovygram/chat_decorations', 'ovygram/chat_list_filter', 'ovygram/i18n',
                            'ovygram/keywords',
                            'ovygram/message_decorations', 'ovygram/plugin_elements',
                            'ovygram/plugin_paint', 'ovygram/plugin_ui', 'ovygram/plugin_ui_tree',
                            'ovygram/plugin_widgets', 'ovygram/plugin_actions',
                            'ovygram/plugin_main_menu', 'ovygram/plugin_menus', 'ovygram/plugin_popup_menu',
                            'ovygram/plugin_install', 'ovygram/plugin_install_view',
                            'ovygram/plugin_management_view', 'ovygram/plugin_proxy_view',
                            'ovygram/plugin_list_visibility', 'ovygram/plugin_media',
                            'ovygram/plugin_panel_buttons', 'ovygram/plugin_search',
                            'settings/sections/settings_advanced', 'settings/sections/settings_extra_features',
                            'settings/sections/settings_main', 'settings/sections/settings_plugins',
                            'api/api_plugins', 'api/api_updates', 'mtproto/mtp_instance',
                            'mtproto/session', 'dialogs/dialogs_widget', 'dialogs/dialogs_inner_widget',
                            'boxes/peer_list_box', 'boxes/send_files_box',
                            'history/history_widget', 'history/history_inner_widget',
                            'history/view/controls/history_view_compose_controls',
                            'history/view/history_view_chat_section', 'history/view/history_view_message',
                            'history/view/history_view_context_menu', 'history/view/history_view_top_bar_widget',
                            'history/view/media/history_view_poll',
                            'info/info_layer_widget', 'info/info_wrap_widget', 'info/media/info_media_provider',
                            'media/view/media_view_overlay_protection', 'media/view/media_view_overlay_widget',
                            'info/profile/info_profile_inner_widget', 'info/profile/info_profile_members',
                            'info/profile/info_profile_top_bar', 'menu/menu_send', 'window/window_peer_menu',
                            'window/notifications_manager', 'window/notifications_manager_default',
                            'window/window_session_controller',
                        )
                    ), *(
                        f'Telegram/CMakeFiles/{target}.dir/{configuration}/SourceFiles/{unit}.cpp.obj'
                        for target, unit in (
                            ('td_ui', 'dialogs/ui/chat_search_in'),
                            ('td_ui', 'ui/chat/attach/attach_bot_webview'),
                            ('td_iv', 'iv/iv_controller'),
                        )
                    ), 'OvygramUpdater', '--', '-k', '0',
                ],
            }
            if args.action.startswith('prepare-'):
                script = ('prepare_release_group.py' if configuration == 'Release'
                          else 'prepare_group.py')
                commands[args.action] = [sys.executable,
                    str(Path(__file__).with_name(script)),
                    args.action.removeprefix('prepare-'),
                    str(source / 'Telegram/build/prepare/prepare.py')]
            if args.action == 'build' and plugin_mode:
                commands['build'].extend(['--', '-k', '0'])
            if args.action == 'configure':
                if sensitive:
                    api_id, api_hash = sensitive
                    commands['configure'].extend([
                        '-D', 'TDESKTOP_API_TEST=OFF',
                        '-D', f'TDESKTOP_API_ID={api_id}',
                        '-D', f'TDESKTOP_API_HASH={api_hash}',
                    ])
                else:
                    commands['configure'].extend(['-D', 'TDESKTOP_API_TEST=ON'])
            if args.action == 'configure' and plugin_mode:
                commands['configure'].extend(['-D', f'OVYGRAM_PYTHON_ROOT={root / "plugin-python"}'])
                if state['mode'] == 'plugins':
                    state['tdlib_sha256'] = os.environ['OVYGRAM_TDJSON_SHA256']
                    commands['configure'].extend(tdlib_options(root, state['tdlib_sha256']))
                commit = state.get('source_commit') or os.environ.get('GITHUB_SHA', '')
                if commit:
                    commands['configure'].extend(['-D', f'OVYGRAM_BUILD_COMMIT={commit}'])
                # Limit optimizer work in the C++ client on the two-core
                # runner. Prepared Qt and media libraries keep their flags.
                commands['configure'].extend([
                    '-D', 'CMAKE_CXX_FLAGS_RELEASE:STRING=/O1 /Ob1 /DNDEBUG',
                ])
            run_monitored(commands[args.action], source / 'Telegram',
                          reports / f'{args.action}.log', state['deadline'], sensitive=sensitive)
    except Exception as error:
        state['status'] = 'blocked'
        state['error'] = redact_bytes(str(error).encode(), sensitive).decode()
        if args.action == 'prepare-foundation':
            config_log = source.parent / 'Libraries/win64/ffmpeg/ffbuild/config.log'
            if config_log.is_file():
                shutil.copyfile(config_log, reports / 'ffmpeg-config.log')
                with config_log.open('rb') as stream:
                    stream.seek(max(0, config_log.stat().st_size - 6000))
                    print(stream.read().decode('utf-8', errors='replace'), flush=True)
        raise
    finally:
        write_json(state_path, state)


if __name__ == '__main__':
    main()
