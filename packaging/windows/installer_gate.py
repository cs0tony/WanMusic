"""Exercise a freshly built Inno package only on disposable Windows Actions runners."""
import csv
import ctypes
import hashlib
import os
from pathlib import Path
import re
import runpy
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
RECIPE = ROOT / 'packaging/windows/WanMusic.iss'
UNINSTALL = r'Software\Microsoft\Windows\CurrentVersion\Uninstall\{D8F6E518-0B23-4F1F-9177-4417EC56D06D}_is1'
IDENTITY = r'Software\Classes\AppUserModelId\WanMusicProject.WanMusic'
PROGRAMS = ('WanMusic.exe', 'WanMusicPluginHost.exe')
SILENT = ('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART')
PREVIOUS = '0.0.0'


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def require_runner(env, platform):
    expected = {
        'GITHUB_ACTIONS': 'true', 'GITHUB_SERVER_URL': 'https://github.com', 'GITHUB_JOB': 'build',
        'RUNNER_ENVIRONMENT': 'github-hosted', 'RUNNER_OS': 'Windows', 'RUNNER_ARCH': 'X64',
        'WANMUSIC_TEST_MODE': '1',
    }
    require(platform == 'win32' and all(env.get(k) == v for k, v in expected.items())
            and 'ACT' not in env and 'WINEPREFIX' not in env, 'Refusing a non-hosted Windows environment')
    run, attempt = env.get('GITHUB_RUN_ID', ''), env.get('GITHUB_RUN_ATTEMPT', '')
    require(run.isdecimal() and attempt.isdecimal()
            and env.get('WAN_INSTALLER_JOB') == f'github-hosted-{run}-{attempt}',
            'No matching installer verification job')


def ensure_local(path):
    require(path.is_absolute() and not path.drive.startswith('\\\\'), 'Expected a local absolute path')
    for part in (path, *path.parents):
        if os.path.lexists(part):
            flags = getattr(part.lstat(), 'st_file_attributes', 0)
            require(not part.is_symlink() and not flags & stat.FILE_ATTRIBUTE_REPARSE_POINT,
                    f'Refusing redirected path {part}')


def known_folder(number):
    # CSIDL_FLAG_DONT_VERIFY avoids creating missing shell directories.
    buf = ctypes.create_unicode_buffer(32768)
    status = ctypes.windll.shell32.SHGetFolderPathW(None, number | 0x4000, None, 0, buf)
    require(status == 0 and buf.value, f'Cannot resolve shell folder {number}')
    return Path(buf.value)


def registry(name, values=(), *, machine=False, view32=False):
    import winreg
    hive = winreg.HKEY_LOCAL_MACHINE if machine else winreg.HKEY_CURRENT_USER
    view = winreg.KEY_WOW64_32KEY if view32 else winreg.KEY_WOW64_64KEY
    try:
        key = winreg.OpenKey(hive, name, 0, winreg.KEY_READ | view)
    except FileNotFoundError:
        return None
    with key:
        return {v: winreg.QueryValueEx(key, v)[0] for v in values}


def require_clean(paths, lookup=registry, *, include_settings=True):
    for path in paths:
        ensure_local(path)
        require(not os.path.lexists(path), f'Existing installation, shortcut or profile at {path}')
    keys = [UNINSTALL, IDENTITY, r'Software\Microsoft\Windows\CurrentVersion\App Paths\WanMusic.exe']
    if include_settings:
        keys.append(r'Software\WanMusicProject\WanMusic')
    for name in keys:
        for machine in (False, True):
            for view32 in (False, True):
                require(lookup(name, machine=machine, view32=view32) is None,
                        f'Existing Windows registration for {name}')


def reject_other_installs():
    import winreg
    uninstall = UNINSTALL.rsplit('\\', 1)[0]
    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        for view in (winreg.KEY_WOW64_32KEY, winreg.KEY_WOW64_64KEY):
            try:
                parent = winreg.OpenKey(hive, uninstall, 0, winreg.KEY_READ | view)
            except FileNotFoundError:
                continue
            with parent:
                for index in range(winreg.QueryInfoKey(parent)[0]):
                    name = winreg.EnumKey(parent, index)
                    try:
                        with winreg.OpenKey(parent, name, 0, winreg.KEY_READ | view) as entry:
                            display = winreg.QueryValueEx(entry, 'DisplayName')[0]
                    except FileNotFoundError:
                        continue
                    require(not str(display).casefold().startswith('wanmusic'),
                            'Found another WanMusic installation')


def preflight():
    roaming, local = known_folder(26), known_folder(28)
    shortcuts = [known_folder(n) / 'WanMusic.lnk' for n in (2, 16)]
    paths = [*shortcuts, *(known_folder(n) / 'WanMusic.lnk' for n in (23, 25)),
             local / 'Programs/WanMusic']
    for name in ('ProgramFiles', 'ProgramFiles(x86)', 'ProgramData'):
        paths.append(Path(os.environ[name]) / 'WanMusic')
    for root in (roaming, local, local.parent / 'LocalLow'):
        paths.extend(root / name for name in ('WanMusicProject/WanMusic', 'WanMusic', 'WanMusic.ini'))
    require_clean(paths)
    reject_other_installs()
    tasklist = Path(os.environ['SystemRoot']) / 'System32/tasklist.exe'
    tasks = subprocess.check_output([tasklist, '/FO', 'CSV', '/NH'], text=True, errors='replace', timeout=15)
    busy = {row[0].lower() for row in csv.reader(tasks.splitlines()) if row}
    require(busy and not any(name.lower() in busy for name in PROGRAMS), 'Cannot confirm WanMusic is stopped')
    return shortcuts, roaming / 'WanMusicProject/WanMusic'


def installer(packages):
    matches = list(packages.glob('WanMusic-*-win64-setup.exe'))
    require(len(matches) == 1, 'Expected exactly one built installer')
    setup = matches[0]
    ensure_local(setup)
    version = re.fullmatch(r'WanMusic-(\d+\.\d+\.\d+)-win64-setup\.exe', setup.name)
    require(version and version[1] != PREVIOUS, 'Unexpected installer version')
    digest = hashlib.sha256()
    with setup.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    manifest = (packages / 'SHA256SUMS').read_text(encoding='utf-8').splitlines()
    require(f'{digest.hexdigest()}  {setup.name}' in manifest, 'Installer checksum mismatch')
    return setup, version[1]


def baseline(work):
    # No previous release exists. Compile the same recipe with a reduced v0 payload
    # and the current executables. Only the full upgraded instance will be started.
    payload = work / 'baseline'
    payload.mkdir()
    for name in PROGRAMS:
        shutil.copyfile(ROOT / 'build/ci/desktop/bin' / name, payload / name)
    compiler = shutil.which('ISCC') or Path(os.environ['ProgramFiles(x86)']) / 'Inno Setup 6/ISCC.exe'
    subprocess.run([compiler, f'/DBuildDir={payload}', f'/DMyAppVersion={PREVIOUS}', f'/O{work}', RECIPE],
                   cwd=work, check=True, timeout=120)
    return work / f'WanMusic-{PREVIOUS}-win64-setup.exe'


def check_registration(app, version, shortcuts, lookup=registry):
    ensure_local(app)
    uninstaller = app / 'unins000.exe'
    for path in [*(app / name for name in PROGRAMS), uninstaller, *shortcuts]:
        ensure_local(path)
        require(path.is_file(), f'Missing installed file {path.name}')
    require(list(app.glob('unins*.exe')) == [uninstaller], 'Duplicate uninstaller on upgrade')
    item = lookup(UNINSTALL, ['InstallLocation', 'DisplayVersion', 'UninstallString'])
    require(item and Path(item['InstallLocation']) == app and item['DisplayVersion'] == version,
            'Unexpected install location or version')
    require(item['UninstallString'].lower() in (str(uninstaller).lower(), f'"{uninstaller}"'.lower()),
            'Unexpected uninstaller location or arguments')
    model = lookup(IDENTITY, ['DisplayName', 'IconUri'])
    require(model and model['DisplayName'] == 'WanMusic' and Path(model['IconUri']) == app / PROGRAMS[0],
            'Unexpected shell registration')


def hosted_qt():
    require_runner(os.environ, sys.platform)
    require(not hasattr(ctypes.WinDLL('ntdll'), 'wine_get_version'), 'A native Windows runner is required')
    require(ROOT == Path(os.environ['GITHUB_WORKSPACE']).resolve(), 'Not in the current checkout')
    temp = Path(os.environ['RUNNER_TEMP'])
    ensure_local(temp)
    require(temp.is_dir() and temp.name.lower() == '_temp', 'Unexpected Actions temporary directory')
    drivers = list((temp / 'Qt' / os.environ['QT_VERSION']).glob('*/plugins/platforms/qoffscreen.dll'))
    require(len(drivers) == 1, 'Expected one offscreen Qt driver')
    return drivers[0].parents[2]


def preflight_startup(qt):
    # Windows shell registration uses the real user profile even with a temporary HOME.
    require(hosted_qt() == qt, 'Expected the Qt kit from this job')
    preflight()


def main():
    require(sys.argv[1:] == ['--verify-github-hosted'], 'This check is only for the installer CI step')
    qt = hosted_qt()
    setup, version = installer(ROOT / 'build/dist')
    shortcuts, data = preflight()
    work = Path(tempfile.mkdtemp(prefix='wan-installer-', dir=os.environ['RUNNER_TEMP']))
    app = work / 'Application'
    previous = baseline(work)
    # No recursive cleanup, no registry-derived commands. On failure the disposable
    # runner owns all remaining state. Never uninstall an ambiguous installation.
    for phase, exe, expected in [('install', previous, PREVIOUS), ('upgrade', setup, version),
                                 ('reinstall', setup, version)]:
        ensure_local(app)
        subprocess.run([exe, *SILENT, '/SP-', '/NOCLOSEAPPLICATIONS', '/NORESTARTAPPLICATIONS',
                        '/RESTARTEXITCODE=23', '/TASKS=desktopicon', f'/DIR={app}'],
                       cwd=work, check=True, timeout=150)
        check_registration(app, expected, shortcuts)
        if phase == 'install':
            data.mkdir(parents=True, exist_ok=False)
            marker = data / ('ci-' + uuid.uuid4().hex)
            token = os.urandom(32)
            marker.write_bytes(token)
        else:
            require(marker.read_bytes() == token, 'Upgrade removed user data')
            for name in ('Qt6Core.dll', 'platforms/qwindows.dll', 'sqldrivers/qsqlite.dll', 'qml/QtQuick/qmldir'):
                require((app / name).is_file(), f'Missing upgraded runtime {name}')
        print(f'PASS {phase} {expected}', flush=True)
    runpy.run_path(str(ROOT / 'packaging/package.py'))['smoke'](app, windows_qt=qt)
    check_registration(app, version, shortcuts)
    subprocess.run([app / 'unins000.exe', *SILENT], cwd=work, check=True, timeout=120)
    for _ in range(100):
        if not os.path.lexists(app):
            break
        time.sleep(.2)
    require_clean([app, *shortcuts], include_settings=False)
    reject_other_installs()
    require(marker.read_bytes() == token, 'Uninstall removed user data')
    marker.unlink()
    print('PASS installed runtime, uninstall cleanup and profile retention')


if __name__ == '__main__':
    main()
