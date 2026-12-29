"""Cross-platform CI entry point. No publishing, repository writes or signing secrets."""
from argparse import ArgumentParser
from pathlib import Path
import os
import platform
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / 'build/ci'


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def check_windows_startup(binary, qt):
    from windows import installer_gate
    installer_gate.preflight_startup(qt)
    env = dict(os.environ, QT_QPA_PLATFORM_PLUGIN_PATH=str(qt / 'plugins/platforms'),
               QT_PLUGIN_PATH=str(qt / 'plugins'), QML_IMPORT_PATH=str(qt / 'qml'))
    subprocess.run([sys.executable, 'tests/lifecycle.py', binary], cwd=ROOT, env=env,
                   check=True, timeout=120)


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('--qt-root', type=Path, required=True)
    parser.add_argument('--package-format', choices=('native', 'appimage', 'tar'),
                        default=os.environ.get('WAN_PACKAGE_FORMAT', 'native'))
    parser.add_argument('--quick', action='store_true',
                        help='Check desktop startup and IPC without packaging (hosted CI only on Windows)')
    parser.add_argument('--components', action='store_true',
                        help='Also build and run API, lyrics extension and music source tests')
    options = parser.parse_args()
    run(sys.executable, 'packaging/windows/test_installer_gate.py')
    run(sys.executable, 'packaging/linux/test_deb_gate.py')
    qt_root = options.qt_root.resolve()
    configs = list((qt_root / os.environ.get('QT_VERSION', '6.12.1')).glob('*/lib/cmake/Qt6/Qt6Config.cmake'))
    if len(configs) != 1:
        raise RuntimeError(f'Expected one Qt kit, got {configs}')
    qt = configs[0].parents[3]
    prefix = [str(qt / 'bin')]
    flags = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', f'-DCMAKE_PREFIX_PATH={qt}']
    exe = '.exe' if os.name == 'nt' else ''
    if os.name == 'nt':
        compiler = qt_root / 'Tools/llvm-mingw-20260602-ucrt-x86_64/bin'
        if not all((compiler / exe_name).is_file() for exe_name in ('clang.exe','clang++.exe')):
            raise RuntimeError(f'Expected the Qt 6.12.1 LLVM-MinGW UCRT toolchain in {compiler}')
        prefix.insert(0, str(compiler))
        libs = Path(os.environ['WAN_WINDOWS_DEPS'])
        prefix.append(str(libs / 'bin'))
        flags += [f'-DCMAKE_C_COMPILER={compiler / "clang.exe"}',
                  f'-DCMAKE_CXX_COMPILER={compiler / "clang++.exe"}',
                  f'-DZLIB_ROOT={libs}', f'-DOPENSSL_ROOT_DIR={libs}',
                  f'-DLIB_EAY={libs}/lib/libcrypto.dll.a',
                  f'-DOPENSSL_CRYPTO_LIBRARY={libs}/lib/libcrypto.dll.a',
                  f'-DOPENSSL_INCLUDE_DIR={libs}/include']
    elif sys.platform == 'darwin':
        openssl = Path(os.environ['WAN_OPENSSL'])
        flags += [f'-DCMAKE_OSX_ARCHITECTURES={platform.machine()}',
                  '-DCMAKE_OSX_DEPLOYMENT_TARGET=14.4', '-DOPENSSL_USE_STATIC_LIBS=ON',
                  f'-DOPENSSL_ROOT_DIR={openssl}', f'-DOPENSSL_INCLUDE_DIR={openssl}/include',
                  f'-DOPENSSL_CRYPTO_LIBRARY={openssl}/lib/libcrypto.a']
    os.environ['PATH'] = os.pathsep.join(prefix + [os.environ['PATH']])
    os.environ['WANMUSIC_TEST_MODE'] = '1'

    def build(src, name, *extra):
        build_dir = WORK / name
        run('cmake', '-S', src, '-B', build_dir, *flags, *extra)
        run('cmake', '--build', build_dir)
        return build_dir

    host = build('plugin-host', 'host', '-DBUILD_TESTING=ON')
    if os.name == 'nt':
        # Deploy the host independently of the desktop build.
        run(qt / 'bin/windeployqt.exe', '--compiler-runtime', '--no-translations',
            '--no-opengl-sw', host / 'WanMusicPluginHost.exe')
    run('ctest', '--test-dir', host, '--output-on-failure', '--no-tests=error')
    if options.components:
        test_host = (host / ('WanMusicPluginHost' + exe)).as_posix()
        for group, src in [('api', 'api'), ('extensions', 'cpp/extensions'), ('sources', 'cpp/sources')]:
            extra = [f'-DWAN_SOURCES_TEST_HOST={test_host}'] if group == 'sources' else []
            directory = build(src, group, *extra)
            run('ctest', '--test-dir', directory, '--output-on-failure', '--no-tests=error')
    run(sys.executable, 'packaging/make-icons.py', 'check')
    desktop_flags = ['-DBUILD_TESTING=OFF', '-DWANMUSIC_FFMPEG_USE_QT=ON',
                     '-DWANMUSIC_ENABLE_LTO=OFF', '-DWANMUSIC_SLIM_RUNTIME=OFF']
    binary = 'bin/WanMusic.app/Contents/MacOS/WanMusic' if sys.platform == 'darwin' else 'bin/WanMusic' + exe
    if os.name != 'nt':
        checks = build('.', 'desktop-tests', *desktop_flags, '-DWANMUSIC_ENABLE_UI_TESTS=ON')
        run(sys.executable, 'tests/lifecycle.py', checks / binary, '--self-tests')
        if options.quick:
            return
    app = build('.', 'desktop', *desktop_flags, '-DWANMUSIC_ENABLE_UI_TESTS=OFF')
    if options.quick:
        check_windows_startup(app / binary, qt)
        return
    if os.name != 'nt':
        run(sys.executable, 'tests/lifecycle.py', app / binary)
    run(sys.executable, 'packaging/package.py', '--build', app, '--qt', qt,
        '--output', ROOT / 'build/dist', '--package-format', options.package_format)


if __name__ == '__main__':
    main()
