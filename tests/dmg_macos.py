"""Mount a local build read-only and verify a copy using the Widgets and daemon lifecycle checks."""
import argparse
import hashlib
import os
import sys
from pathlib import Path
import subprocess
import tempfile

from coexist_macos import check


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dmg', type=Path)
    parser.add_argument('--qt', type=Path, required=True, help='Qt kit for the offscreen test driver')
    parser.add_argument('--compare', type=Path, help='Optional installed application bundle to copy for coexistence')
    args = parser.parse_args()
    assert args.dmg.is_file() and args.dmg.suffix == '.dmg'
    checksums = (args.dmg.parent / 'SHA256SUMS').read_text().splitlines()
    assert f'{hashlib.sha256(args.dmg.read_bytes()).hexdigest()}  {args.dmg.name}' in checksums
    with tempfile.TemporaryDirectory(dir='/private/tmp', prefix='wan-dmg-') as work:
        root = Path(work)
        volume = root / 'volume'
        volume.mkdir()
        app = root / 'WanMusic.app'
        subprocess.run(['hdiutil', 'attach', '-nobrowse', '-readonly', '-mountpoint', volume, args.dmg],
                       check=True)
        try:
            subprocess.run(['ditto', volume / 'WanMusic.app', app], check=True)
        finally:
            subprocess.run(['hdiutil', 'detach', volume], check=True)
        subprocess.run(['codesign', '--verify', '--deep', '--strict', app], check=True)
        assert not any(app.rglob('plugin.json')) and not any(app.rglob('sources.json'))
        # Cocoa is deployed, the offscreen driver is solely for this test.
        platforms = root / 'platforms'
        platforms.mkdir()
        driver = 'libqoffscreen.dylib'
        subprocess.run(['ditto', args.qt / 'plugins/platforms' / driver, platforms / driver], check=True)
        for key in ('QT_PLUGIN_PATH','DYLD_LIBRARY_PATH','DYLD_FRAMEWORK_PATH','QML_IMPORT_PATH'):
            os.environ.pop(key, None)
        os.environ['QT_QPA_PLATFORM_PLUGIN_PATH'] = str(platforms)
        subprocess.run([sys.executable, Path(__file__).with_name('lifecycle.py'),
                        app / 'Contents/MacOS/WanMusic'], check=True, timeout=120)
        if args.compare:
            check(args.compare, app, args.qt)


if __name__ == '__main__':
    main()
