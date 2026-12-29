"""Check release inputs and assemble the three verified desktop packages."""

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


def assemble(artifacts, output, ver):
    packages = {
        'WanMusic-Linux-X64': f'wanmusic_{ver}_amd64.deb',
        'WanMusic-macOS-ARM64': f'WanMusic-{ver}-macos-arm64.dmg',
        'WanMusic-Windows-X64': f'WanMusic-{ver}-win64-setup.exe',
    }
    output.mkdir()
    checksums = []
    for artifact, name in packages.items():
        directory = artifacts / artifact
        package = directory / name
        sums = directory / 'SHA256SUMS'
        if (directory.is_symlink() or set(directory.iterdir()) != {package, sums}
                or any(p.is_symlink() or not p.is_file() or not p.stat().st_size for p in (package, sums))):
            raise ValueError(f'Expected only {name} and SHA256SUMS in {artifact}')
        with package.open('rb') as stream:
            digest = file_digest(stream, 'sha256').hexdigest()
        line = f'{digest}  {name}'
        if sums.read_text(encoding='utf-8').splitlines() != [line]:
            raise ValueError(f'Checksum mismatch for {name}')
        copyfile(package, output / name)
        checksums.append(line)
    (output / 'SHA256SUMS').write_text('\n'.join(checksums) + '\n', encoding='utf-8', newline='\n')


if __name__ == '__main__':
    parser = ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--check', action='store_true')
    mode.add_argument('--assemble', action='store_true')
    args = parser.parse_args()
    ver = version(ROOT)
    validate(os.environ['TAG'], os.environ.get('DOWNLOAD_PROXY', ''), ver)
    if args.assemble:
        assemble(Path('artifacts'), Path('release'), ver)
