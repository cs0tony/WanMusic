"""Check release inputs, verify individual builds and assemble release assets."""

from argparse import ArgumentParser
from hashlib import file_digest
import os
from pathlib import Path
import re
from shutil import copyfile

from package import ROOT, version


def validate(tag, proxy, ver):
    if not re.fullmatch(rf'v{re.escape(ver)}(?:-[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*)?', tag):
        raise ValueError(f'Expected v{ver} with an optional prerelease suffix, e.g. v{ver}-rc.1')
    if proxy and not re.fullmatch(r'https://[A-Za-z0-9.-]+(?::[0-9]+)?(?:/[A-Za-z0-9._~/-]*)?', proxy):
        raise ValueError('Use an HTTPS download proxy prefix without credentials or query parameters')


def packages(ver):
    return {
        'WanMusic-Linux-X64': f'wanmusic_{ver}_amd64.deb',
        'WanMusic-macOS-ARM64': f'WanMusic-{ver}-macos-arm64.dmg',
        'WanMusic-macOS-X64': f'WanMusic-{ver}-macos-x86_64.dmg',
        'WanMusic-Windows-X64': f'WanMusic-{ver}-win64-setup.exe',
        'WanMusic-AppImage-X64': f'WanMusic-{ver}-linux-x86_64.AppImage',
        'WanMusic-AppImage-ARM64': f'WanMusic-{ver}-linux-aarch64.AppImage',
        'WanMusic-Tar-X64': f'WanMusic-{ver}-linux-x86_64.tar.xz',
        'WanMusic-Arch-x86_64': f'wanmusic-{ver}-1-x86_64.pkg.tar.zst',
        'WanMusic-Arch-aarch64': f'wanmusic-{ver}-1-aarch64.pkg.tar.zst',
    }


def verify(directory, name):
    package = directory / name
    sums = directory / 'SHA256SUMS'
    if (directory.is_symlink() or not directory.is_dir() or set(directory.iterdir()) != {package, sums}
            or any(p.is_symlink() or not p.is_file() or not p.stat().st_size for p in (package, sums))):
        raise ValueError(f'Expected only {name} and SHA256SUMS in {directory}')
    with package.open('rb') as stream:
        digest = file_digest(stream, 'sha256').hexdigest()
    line = f'{digest}  {name}'
    if sums.read_text(encoding='utf-8').splitlines() != [line]:
        raise ValueError(f'Checksum mismatch for {name}')
    return line


def assemble(artifacts, output, ver):
    expected = packages(ver)
    found = {entry.name for entry in artifacts.iterdir()}
    if found != expected.keys():
        raise ValueError(f'Missing artifacts: {sorted(expected.keys() - found)}, '
                         f'unexpected artifacts: {sorted(found - expected.keys())}')
    checksums = [verify(artifacts / artifact, name) for artifact, name in expected.items()]
    output.mkdir()
    for artifact, name in expected.items():
        copyfile(artifacts / artifact / name, output / name)
    (output / 'SHA256SUMS').write_text('\n'.join(checksums) + '\n', encoding='utf-8', newline='\n')


if __name__ == '__main__':
    ver = version(ROOT)
    parser = ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--check', action='store_true')
    mode.add_argument('--verify', choices=packages(ver), metavar='ARTIFACT')
    mode.add_argument('--assemble', action='store_true')
    args = parser.parse_args()
    if args.verify:
        print(verify(Path('build/dist'), packages(ver)[args.verify]))
    else:
        validate(os.environ['TAG'], os.environ.get('DOWNLOAD_PROXY', ''), ver)
        if args.assemble:
            assemble(Path('artifacts'), Path('release'), ver)
