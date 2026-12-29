#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Stage a Windows x64 preview on a non-Windows build machine.

Never execute target programs here. Native installer validation is a separate
job. Resolve PE imports from the staged Windows Qt kit and compiler runtime.
"""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from package import audit, check_desktop, licenses, require, ROOT, version


def imports(reader, paths):
    lines = subprocess.check_output([reader, '--coff-imports', *paths], text=True)
    formats = re.findall(r'^Format: (.+)$', lines, re.M)
    if len(formats) != len(paths) or set(formats) != {'COFF-x86-64'}:
        raise ValueError(f'Expected {len(paths)} x64 PE files, got {formats}')
    return {s.casefold() for s in re.findall(r'^  Name: (.+\.dll)$', lines, re.I | re.M)}


def stage(destination, build, qt, llvm):
    check_desktop(require(build / 'bin/WanMusic.exe'))
    for exe in ('WanMusic.exe', 'WanMusicPluginHost.exe'):
        shutil.copy2(require(build / 'bin' / exe), destination)
    for category in ('imageformats', 'iconengines', 'networkinformation', 'styles', 'multimedia'):
        shutil.copytree(qt / 'plugins' / category, destination / category)
    for plugin in ('platforms/qwindows.dll', 'sqldrivers/qsqlite.dll', 'tls/qschannelbackend.dll',
                   'tls/qcertonlybackend.dll'):
        to = destination / plugin
        to.parent.mkdir(exist_ok=True)
        shutil.copy2(require(qt / 'plugins' / plugin), to)
    for name in ('QtCore', 'QtQml', 'QtQuick', 'QtNetwork', 'QtMultimedia', 'Qt/labs/folderlistmodel'):
        shutil.copytree(qt / 'qml' / name, destination / 'qml' / name,
                        ignore=shutil.ignore_patterns('designer', 'tooling', '*.qmltypes', '*.pdb'))
    (destination / 'qt.conf').write_text('[Paths]\nPrefix=.\nPlugins=.\nQmlImports=qml\n', encoding='utf-8')
    shutil.copy2(require(qt / 'bin/Qt6Concurrent.dll'), destination)
    available = {p.name.casefold(): p for p in (qt / 'bin').glob('*.dll')}
    reader = require(llvm / 'bin/llvm-readobj')
    needed = set()
    pending = [p for p in destination.rglob('*') if p.suffix in ('.dll','.exe')]
    while pending:
        needed |= imports(reader, pending)
        missing = (needed & available.keys()) - {p.name.casefold() for p in destination.glob('*.dll')}
        pending = []
        for name in sorted(missing):
            path = Path(shutil.copy2(available[name], destination))
            pending.append(path)
    system = sorted(name for name in needed - available.keys() if not name.startswith(('api-ms-', 'ext-ms-')))
    unknown = set(system) - WINDOWS_SYSTEM
    if unknown:
        raise RuntimeError(f'Unresolved PE dependencies: {sorted(unknown)}')
    licenses(destination / 'licenses')
    shutil.copy2(require(llvm / 'LICENSE.TXT'), destination / 'licenses/LLVM.txt')
    audit(destination)
    return system


WINDOWS_SYSTEM = set("""
advapi32.dll authz.dll avrt.dll d3d9.dll dxva2.dll evr.dll mscms.dll shcore.dll
bcrypt.dll cfgmgr32.dll comctl32.dll comdlg32.dll crypt32.dll d3d11.dll
d3d12.dll d3dcompiler_47.dll dbghelp.dll dcomp.dll dhcpcsvc.dll dnsapi.dll dwrite.dll
dwmapi.dll dxgi.dll gdi32.dll imm32.dll iphlpapi.dll kernel32.dll mf.dll mfplat.dll
mfreadwrite.dll mpr.dll msimg32.dll msvcrt.dll ncrypt.dll netapi32.dll normaliz.dll
ntdll.dll ole32.dll oleaut32.dll opengl32.dll powrprof.dll propsys.dll psapi.dll
rpcrt4.dll runtimeobject.dll secur32.dll setupapi.dll shell32.dll shlwapi.dll
user32.dll userenv.dll uxtheme.dll version.dll winhttp.dll winmm.dll winspool.drv
wlanapi.dll ws2_32.dll wtsapi32.dll
""".split())


def main():
    args = argparse.ArgumentParser(description=__doc__)
    for option in ('qt', 'llvm', 'build', 'output'):
        args.add_argument('--' + option, type=Path, required=True)
    opts = args.parse_args()
    opts.output.mkdir(exist_ok=True, parents=True)
    name = f'WanMusic-{version(ROOT)}-windows-x86_64-preview.zip'
    with tempfile.TemporaryDirectory(dir=opts.output) as work:
        base = Path(work) / 'WanMusic'
        base.mkdir()
        deps = stage(base, opts.build, opts.qt, opts.llvm)
        with zipfile.ZipFile(opts.output / name, 'x', zipfile.ZIP_DEFLATED) as archive:
            for path in sorted(base.rglob('*')):
                if path.is_file():
                    archive.write(path, path.relative_to(work))
        print('Windows imports:', ', '.join(deps))
    print(hashlib.sha256((opts.output / name).read_bytes()).hexdigest(), name)


if __name__ == '__main__':
    main()
