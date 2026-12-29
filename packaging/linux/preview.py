#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Assemble an Alpine arm64 offline preview from clean install prefixes."""
import argparse
from hashlib import sha256
from pathlib import Path
import platform
import shutil
import sys
import tarfile
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package


def build(prefix, output):
    if not Path('/etc/alpine-release').is_file() or platform.machine() not in ('aarch64', 'arm64'):
        raise RuntimeError('Run on Alpine Linux arm64')
    if output.exists():
        raise FileExistsError(f'Use a new destination: {output}')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        runtime = Path(work) / 'WanMusic'
        dist = Path(work) / 'preview'
        (runtime / 'bin').mkdir(parents=True)
        dist.mkdir()
        for exe in ('WanMusic', 'WanMusicPluginHost'):
            shutil.copy2(prefix / 'bin' / exe, runtime / 'bin')
        for name in ('applications', 'icons', 'metainfo'):
            shutil.copytree(prefix / 'share' / name, runtime / 'share' / name)
        package.licenses(runtime / 'licenses')
        package.audit(runtime)
        version = package.version(package.ROOT)
        with tarfile.open(dist / f'WanMusic-{version}-alpine-arm64.tar.gz', 'x:gz') as archive:
            archive.add(runtime, arcname='WanMusic')
        instructions = Path(__file__).with_name('PREVIEW.md').read_text(encoding='utf-8')
        (dist / 'README.md').write_text(instructions.replace('@VERSION@', version), encoding='utf-8')
        checksums = [f'{sha256(p.read_bytes()).hexdigest()}  {p.relative_to(dist)}'
                     for p in sorted(dist.rglob('*')) if p.is_file()]
        (dist / 'SHA256SUMS').write_text('\n'.join(checksums) + '\n', encoding='ascii')
        dist.rename(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('prefix', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    options = parser.parse_args()
    build(options.prefix, options.output)
