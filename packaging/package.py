"""Verify a staged WanMusic Widgets build and create a desktop package."""
from argparse import ArgumentParser
from functools import partial
from hashlib import sha256
from pathlib import Path
import os
import platform
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import uuid

ROOT = Path(__file__).resolve().parents[1]
APP_ID = 'io.github.WanMusicProject.WanMusic'


def run(*args, **kw):
    subprocess.run(args, check=True, **kw)


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def require(path):
    if not path.is_file():
        raise RuntimeError(f'Missing file: {path}')
    return path


def version(project):
    source = (project / 'CMakeLists.txt').read_text(encoding='utf8')
    return re.search(r'project\(\w+\s+VERSION\s+([0-9.]+)', source).group(1)


def check_desktop(binary):
    run('cmake', f'-DWANMUSIC_BINARY={binary}', '-P', ROOT / 'cmake/CheckDesktopBinary.cmake')


def licenses(directory):
    run('cmake', f'-DWANMUSIC_LICENSE_DIR={directory}', '-P', ROOT / 'cmake/InstallLicenses.cmake')


def audit(directory):
    for path in directory.rglob('*'):
        name = path.name.lower()
        if name.endswith(('.pem', '.key', '.p12', '.pfx', '.db', '.log')) or name in (
            'plugin.json', 'sources.json', 'account.ini', 'wanmusic.ini', 'store.bin'
        ) or name.startswith('wan_test_'):
            raise RuntimeError(f'Unexpected test, plugin or private file in runtime: {path}')


def smoke(directory, windows_qt=None, *, qt=None):
    suffix = '.exe' if os.name == 'nt' else ''
    binary = require(directory / ('WanMusic' + suffix))
    host = require(directory / ('WanMusicPluginHost' + suffix))
    check_desktop(binary)
    with tempfile.TemporaryDirectory() as isolated:
        env = dict(os.environ, HOME=isolated, WANMUSIC_TEST_HOME='1', WANMUSIC_DATA_DIR=isolated,
                   XDG_CACHE_HOME=isolated, CFFIXED_USER_HOME=isolated,
                   XDG_DATA_HOME=isolated, XDG_CONFIG_HOME=isolated, WANMUSIC_TEST_MODE='1',
                   WANMUSIC_IPC_NAME='wan-staging-' + uuid.uuid4().hex,
                   QT_QPA_PLATFORM='offscreen', QT_QUICK_BACKEND='software')
        for key in ('LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH', 'QT_PLUGIN_PATH', 'QML_IMPORT_PATH',
                    'QML2_IMPORT_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH'):
            env.pop(key, None)
        if os.name == 'nt':
            env['PATH'] = os.environ['SystemRoot'] + r'\System32'
        run(host, '--help', env=env, timeout=15, stdout=subprocess.DEVNULL)
        if os.name == 'nt' and windows_qt is None:
            # Windows desktop startup requires a hosted runner and a clean profile.
            return
        if windows_qt is not None and (
                env.get('GITHUB_ACTIONS') != 'true' or env.get('RUNNER_ENVIRONMENT') != 'github-hosted'):
            raise RuntimeError('Windows startup checks require a disposable GitHub-hosted runner')
        if windows_qt is not None:
            platforms = Path(isolated, 'test-platforms')
            platforms.mkdir()
            shutil.copy2(require(windows_qt / 'plugins/platforms/qoffscreen.dll'), platforms)
            env.update(QT_QPA_PLATFORM_PLUGIN_PATH=str(platforms), QT_FORCE_STDERR_LOGGING='1',
                       TEMP=isolated, TMP=isolated)
        elif sys.platform == 'darwin':
            # Use the development kit's offscreen driver only for this test.
            driver = Path(isolated, 'test-platforms')
            driver.mkdir()
            shutil.copy2(require(qt / 'plugins/platforms/libqoffscreen.dylib'), driver)
            env['QT_QPA_PLATFORM_PLUGIN_PATH'] = str(driver)
        run(sys.executable, ROOT / 'tests/lifecycle.py', binary, env=env, cwd=isolated, timeout=120)


def qml_sources(stage):
    scan = stage / 'qmlscan'
    for folder in ('components', 'layout', 'lyricsui', 'widgets/shell'):
        for source in (ROOT / folder).rglob('*.qml'):
            target = scan / source.relative_to(ROOT)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, target)
    require(scan / 'widgets/shell/LyricShellPage.qml')
    require(scan / 'layout/MainLyric.qml')
    return scan


def thin_macos_binaries(contents, arch):
    """Keep only the target architecture in the staged app, before signing."""
    for binary in contents.rglob('*'):
        if binary.is_symlink() or not binary.is_file():
            continue
        # Framework binaries have no extension. Identify universal and thin Mach-O files by magic.
        with binary.open('rb') as source:
            magic = source.read(4)
        if magic in (b'\xca\xfe\xba\xbe', b'\xca\xfe\xba\xbf'):
            run('lipo', binary, '-thin', arch, '-output', binary)
        elif magic not in (b'\xcf\xfa\xed\xfe', b'\xce\xfa\xed\xfe'):
            continue
        actual = output('lipo', binary, '-archs')
        if actual != arch:
            raise RuntimeError(f'Expected only {arch} in {binary}, got {actual}')


def macos(build, qt, stage, dest, ver):
    image_root = stage / 'image'
    app = image_root / 'WanMusic.app'
    shutil.copytree(build / 'bin/WanMusic.app', app, symlinks=True)
    contents = app / 'Contents'
    info = plistlib.loads(require(contents / 'Info.plist').read_bytes())
    if (info.get('CFBundleIdentifier') != 'com.wanmusicproject.wanmusic'
            or info.get('CFBundleShortVersionString') != ver):
        raise RuntimeError('Unexpected macOS identity/version')
    binaries = contents / 'MacOS'
    host = require(binaries / 'WanMusicPluginHost')
    licenses(contents / 'Resources/licenses')
    deploy = next(p for p in (qt / 'bin/macdeployqt', qt / 'libexec/macdeployqt') if p.exists())
    # Qt's prebuilt Mimer driver links an optional external SDK. Keep the installed
    # Qt tree untouched and deploy only the SQLite driver used by WanMusic.
    deploy_log = subprocess.run([deploy, app, '-no-codesign', '-always-overwrite', '-appstore-compliant',
                                 f'-executable={host}', f'-qmldir={qml_sources(stage)}'],
                                check=True, capture_output=True, text=True)
    for line in (deploy_log.stdout + deploy_log.stderr).splitlines():
        if 'ERROR:' in line and 'libmimerapi' not in line:
            raise RuntimeError(line)
    # Never ship the build machine's absolute QML import path.
    (contents / 'Resources/qt.conf').write_text(
        '[Paths]\nPlugins = PlugIns\nQmlImports = Resources/qml\nLibraries = Frameworks\n', encoding='utf-8')
    sql = contents / 'PlugIns/sqldrivers'
    require(sql / 'libqsqlite.dylib')
    for driver in sql.glob('*.dylib'):
        if driver.name != 'libqsqlite.dylib':
            driver.unlink()
    for framework in ('QtCore', 'QtNetwork', 'QtGui', 'QtConcurrent', 'QtWidgets', 'QtQuickWidgets'):
        require(contents / 'Frameworks' / (framework + '.framework') / framework)
    if not (contents / 'Resources/qml/QtQuick').is_dir():
        raise RuntimeError('Qt Quick modules missing')
    arch = platform.machine()
    thin_macos_binaries(contents, arch)
    for exe in (host, binaries / 'WanMusic'):
        linked = output('otool', '-L', exe).splitlines()[1:]
        for dependency in linked:
            path = dependency.strip().split(' (')[0]
            if not path.startswith(('@', '/usr/lib/', '/System/')):
                raise RuntimeError(f'Non-relocatable dependency: {path}')
    audit(app)
    # Ad-hoc signature for the disposable test bundle. No identity or keychain import.
    run('codesign', '--force', '--deep', '--sign', '-', app)
    run('codesign', '--verify', '--deep', '--strict', app)
    smoke(binaries, qt=qt)
    (image_root / 'Applications').symlink_to('/Applications', target_is_directory=True)
    dmg = dest / f'WanMusic-{ver}-macos-{arch}.dmg'
    run('hdiutil', 'create', '-format', 'UDZO', '-volname', 'WanMusic', '-srcfolder', image_root, dmg)
    run('hdiutil', 'verify', dmg)
    return dmg


def deploy_windows_dlls(runtime, reader, binaries, sources):
    """Follow x64 PE imports using only the staged files and the selected build kits."""
    available = {dll.name.casefold(): dll for folder in reversed([runtime, *sources])
                 for dll in folder.glob('*.dll')}
    pending = list(binaries)
    needed = set()
    while pending:
        lines = output(reader, '--coff-imports', *pending)
        formats = re.findall(r'^Format: (.+)$', lines, re.M)
        if len(formats) != len(pending) or set(formats) != {'COFF-x86-64'}:
            raise ValueError(f'Expected {len(pending)} x64 PE files, got {formats}')
        imports = {s.casefold() for s in re.findall(r'^  Name: (.+\.dll)$', lines, re.I | re.M)}
        pending = []
        for name in sorted(imports - needed):
            dll = available.get(name)
            if dll is None:
                continue
            if dll.parent != runtime:
                print(f'Deploying dependency: {dll.name}')
                dll = Path(shutil.copy2(dll, runtime))
            pending.append(dll)
        needed.update(imports)
    return sorted(name for name in needed - available.keys() if not name.startswith(('api-ms-', 'ext-ms-')))


def windows(build, qt, stage, dest, ver):
    runtime = stage / 'runtime'
    runtime.mkdir()
    binaries = [runtime / 'WanMusic.exe', runtime / 'WanMusicPluginHost.exe']
    for binary in binaries:
        shutil.copy2(require(build / 'bin' / binary.name), binary)
    for pattern in ('av*.dll', 'sw*.dll', 'QWK*.dll'):
        for dll in (build / 'bin').glob(pattern):
            shutil.copy2(dll, runtime)
    # With LLVM-MinGW, --release can filter out qwindows.dll and other plugins with debug info.
    run(qt / 'bin/windeployqt.exe', '--compiler-runtime', '--no-translations', '--no-opengl-sw',
        '--qmldir', qml_sources(stage), *binaries)
    dependency_dir = Path(os.environ['WAN_WINDOWS_DEPS']) / 'bin'
    for pattern in ('libcrypto-*-x64.dll', 'libssl-*-x64.dll'):
        matches = list(dependency_dir.glob(pattern))
        if len(matches) != 1:
            raise RuntimeError(f'Expected one {pattern} in {dependency_dir}')
        shutil.copy2(matches[0], runtime)
    for library in ('Qt6Concurrent.dll', 'Qt6Gui.dll', 'Qt6Network.dll', 'Qt6Widgets.dll', 'Qt6QuickWidgets.dll'):
        if not (runtime / library).exists():
            shutil.copy2(require(qt / 'bin' / library), runtime)
    llvm = qt.parents[1] / 'Tools/llvm-mingw-20260602-ucrt-x86_64'
    # MSYS2 ships both libz-1.dll and zlib1.dll. Follow the actual import name.
    reader = require(llvm / 'bin/llvm-readobj.exe') if llvm.is_dir() else 'llvm-readobj'
    external = deploy_windows_dlls(runtime, reader, binaries, [qt / 'bin', llvm / 'bin', dependency_dir])
    system = Path(os.environ['SystemRoot']) / 'System32'
    missing = [name for name in external if not (system / name).is_file()]
    if missing:
        raise RuntimeError(f'Unresolved Windows DLLs: {missing}')
    licenses(runtime / 'licenses')
    if llvm.is_dir():
        shutil.copy2(require(llvm / 'LICENSE.TXT'), runtime / 'licenses/LLVM.txt')
    for name in ('platforms/qwindows.dll', 'sqldrivers/qsqlite.dll', 'qml/QtQuick/qmldir'):
        require(runtime / name)
    audit(runtime)
    if os.environ.get('WAN_INSTALLER_JOB'):
        from windows import installer_gate
        installer_gate.preflight_startup(qt)
        smoke(runtime, windows_qt=qt)
        # Reject any logs or user data written alongside the executable during startup.
        audit(runtime)
    else:
        smoke(runtime)
    compiler = shutil.which('ISCC') or Path(os.environ['ProgramFiles(x86)']) / 'Inno Setup 6/ISCC.exe'
    run(compiler, f'/DBuildDir={runtime}', f'/DMyAppVersion={ver}', f'/O{dest}',
        ROOT / 'packaging/windows/WanMusic.iss')
    return require(dest / f'WanMusic-{ver}-win64-setup.exe')


def linux(build, qt, stage, dest, ver, *, package_format):
    package = stage / 'root'
    base = package / 'opt/wanmusic'
    installed = stage / 'installed'
    run('cmake', '--install', build, '--prefix', installed)
    shutil.copytree(installed / 'bin', base / 'bin')
    for folder in ('icons', 'applications', 'metainfo'):
        shutil.copytree(installed / 'share' / folder, package / 'usr/share' / folder)
    licenses(base / 'licenses')
    libs = base / 'lib'
    libs.mkdir()
    for pattern in ('libQt6*.so.*', 'libicu*.so.*', 'libav*.so.*', 'libsw*.so.*'):
        for library in (qt / 'lib').glob(pattern):
            shutil.copy2(library, libs, follow_symlinks=False)
    for folder in ('platforms', 'imageformats', 'tls', 'multimedia', 'xcbglintegrations',
                   'platforminputcontexts', 'iconengines', 'egldeviceintegrations',
                   'wayland-decoration-client', 'wayland-graphics-integration-client',
                   'wayland-shell-integration'):
        source = qt / 'plugins' / folder
        if source.exists():
            shutil.copytree(source, base / 'plugins' / folder)
    (base / 'plugins/sqldrivers').mkdir(parents=True)
    shutil.copy2(require(qt / 'plugins/sqldrivers/libqsqlite.so'), base / 'plugins/sqldrivers')
    for module in ('Qt', 'QtCore', 'QtQml', 'QtQuick', 'QtMultimedia', 'Qt5Compat', 'QtNetwork'):
        source = qt / 'qml' / module
        if source.exists():
            shutil.copytree(source, base / 'qml' / module, ignore=shutil.ignore_patterns('designer', '*.debug'))
    (base / 'bin/qt.conf').write_text('[Paths]\nPrefix=..\nPlugins=plugins\nQmlImports=qml\n')
    for exe in ('WanMusic', 'WanMusicPluginHost'):
        run('patchelf', '--set-rpath', '$ORIGIN/../lib', require(base / 'bin' / exe))
    audit(package)
    for lib in ('libQt6Core.so.6', 'libQt6Network.so.6', 'libQt6Gui.so.6', 'libQt6Concurrent.so.6',
                'libQt6Widgets.so.6', 'libQt6QuickWidgets.so.6'):
        require(libs / lib)
    smoke(base / 'bin')
    if package_format == 'native':
        return build_deb(package, dest, ver)
    arch = platform.machine()
    if arch != 'x86_64' and not (arch == 'aarch64' and package_format == 'appimage'):
        raise ValueError(f'Unsupported {package_format} architecture: {arch}')
    extension = {'appimage': 'AppImage', 'tar': 'tar.xz'}[package_format]
    archive = dest / f'WanMusic-{ver}-linux-{arch}.{extension}'
    run('bash', ROOT / f'packaging/linux/{package_format}.sh', package, archive)
    return require(archive)


def build_deb(package, dest, ver):
    desktop = require(package / f'usr/share/applications/{APP_ID}.desktop')
    desktop.write_text(desktop.read_text().replace('Exec=WanMusic ', 'Exec=/opt/wanmusic/bin/WanMusic '))
    architecture = output('dpkg', '--print-architecture')
    control = package / 'DEBIAN/control'
    control.parent.mkdir()
    control.write_text(f"""Package: wanmusic
Version: {ver}
Architecture: {architecture}
Maintainer: WanMusic Contributors
Description: WanMusic desktop music player with optional music sources and lyrics interfaces
Depends: libssl3t64, libstdc++6, libc6, zlib1g, libgl1, libegl1, libdrm2, libfontconfig1, libdbus-1-3, libpulse0, libx11-6, libxrandr2, libxext6, libxkbcommon-x11-0, libxcb-cursor0, libxcb-icccm4, libxcb-keysyms1, libxcb-randr0, libxcb-shape0, libxcb-xkb1, libwayland-client0
""")
    destfile = dest / f'wanmusic_{ver}_{architecture}.deb'
    run('dpkg-deb', '--build', '--root-owner-group', package, destfile)
    run('dpkg-deb', '--info', destfile)
    return destfile


def main():
    parser = ArgumentParser(description=__doc__)
    for flag in ('build', 'qt', 'output'):
        parser.add_argument('--' + flag, required=True, type=Path)
    parser.add_argument('--package-format', choices=('native', 'appimage', 'tar'), default='native')
    options = parser.parse_args()
    if sys.platform != 'linux' and options.package_format != 'native':
        parser.error('AppImage and tar.xz require Linux')
    dest = options.output.resolve()
    dest.mkdir(parents=True, exist_ok=True)
    if any(dest.iterdir()):
        parser.error('Use an empty output directory')
    target = {'darwin': macos, 'win32': windows,
              'linux': partial(linux, package_format=options.package_format)}[sys.platform]
    with tempfile.TemporaryDirectory(dir=dest) as stage:
        installer = target(options.build.resolve(), options.qt.resolve(), Path(stage), dest, version(ROOT))
    with (dest / 'SHA256SUMS').open('x', encoding='utf-8') as checksums:
        digest = sha256()
        with installer.open('rb') as source:
            for chunk in iter(lambda: source.read(1024 * 1024), b''):
                digest.update(chunk)
        print(digest.hexdigest(), installer.name, sep="  ", file=checksums)
        print(installer)


if __name__ == '__main__':
    main()
