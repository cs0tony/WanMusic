"""Check an Alpine arm64 preview in a disposable Linux session with system Qt."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

def verify(folder):
    checksums = set((folder / 'SHA256SUMS').read_text().splitlines())
    for path in folder.rglob('*'):
        if path.is_symlink():
            raise ValueError(f'Unexpected link: {path}')
        if path.is_file() and path != folder / 'SHA256SUMS':
            checksums.remove(f'{sha256(path.read_bytes()).hexdigest()}  {path.relative_to(folder)}')
    assert not checksums, checksums
    archive, = folder.glob('WanMusic-*-alpine-arm64.tar.gz')
    with tempfile.TemporaryDirectory(prefix='wan-linux-') as work:
        root = Path(work)
        with tarfile.open(archive) as app:
            for member in app:
                assert member.isfile() or member.isdir(), member.name
                assert Path(member.name).parts[0] == 'WanMusic' and '..' not in Path(member.name).parts
            app.extractall(root, filter='data')
        runtime = root / 'WanMusic'
        binary = runtime / 'bin/WanMusic'
        assert set(binary.parent.iterdir()) == {binary, binary.parent / 'WanMusicPluginHost'}
        assert not any(runtime.rglob('plugin.json')) and not any(runtime.rglob('sources.json'))
        for key in ('LD_LIBRARY_PATH', 'QT_PLUGIN_PATH', 'QML_IMPORT_PATH', 'QML2_IMPORT_PATH',
                    'QT_QPA_PLATFORM_PLUGIN_PATH'):
            os.environ.pop(key, None)
        subprocess.run([sys.executable, Path(__file__).with_name('lifecycle.py'), binary],
                       check=True, timeout=90)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    args = parser.parse_args()
    verify(args.folder.resolve())
