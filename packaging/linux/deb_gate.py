"""Install only the current build's script-free WanMusic DEB into a private dpkg root."""
from email.parser import Parser
import hashlib
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]
APP_ID = 'io.github.WanMusicProject.WanMusic'
PROGRAMS = ('opt/wanmusic/bin/WanMusic', 'opt/wanmusic/bin/WanMusicPluginHost')
DESKTOP = f'usr/share/applications/{APP_ID}.desktop'
METAINFO = f'usr/share/metainfo/{APP_ID}.metainfo.xml'
SHARED = {DESKTOP, METAINFO} | {
    f'usr/share/icons/hicolor/{n}x{n}/apps/{APP_ID}.png' for n in (16, 24, 32, 48, 64, 128, 256, 512)
}
PARENTS = {str(p) for name in SHARED for p in PurePosixPath(name).parents} | {'opt', 'opt/wanmusic'}


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def digest(stream):
    h = hashlib.sha256()
    for chunk in iter(lambda: stream.read(1024 * 1024), b''):
        h.update(chunk)
    return h.hexdigest()


def check_control(archive, version, architecture):
    fields = None
    for item in archive:
        if item.name in ('.', './') and item.isdir():
            continue
        require(item.name in ('control', './control') and item.isfile() and item.size <= 16384
                and fields is None, 'Unexpected DEB control member or maintainer script')
        fields = Parser().parsestr(archive.extractfile(item).read().decode())
    require(fields and fields['Package'] == 'wanmusic' and fields['Architecture'] == architecture
            and fields['Version'] == version, 'Wrong package, architecture or version')
    allowed = {'Package', 'Version', 'Architecture', 'Description', 'Maintainer', 'Depends', 'Recommends'}
    require(set(fields.keys()) <= allowed and len(fields.keys()) == len(set(fields.keys()))
            and not fields.get_payload(), 'Unexpected control fields')


def check_payload(archive):
    files = {}
    for item in archive:
        path = PurePosixPath(item.name)
        name = str(path)
        require(not path.is_absolute() and '..' not in path.parts and not item.mode & 0o6000,
                'Unsafe DEB path or mode')
        private = name.startswith('opt/wanmusic/')
        if item.isdir():
            require(private or name in PARENTS, f'Unexpected directory {name}')
            continue
        require((private or name in SHARED) and name not in files, f'Unexpected file {name}')
        if item.issym():
            # Only permit same-directory aliases for bundled Qt/FFmpeg libraries.
            require(str(path.parent) == 'opt/wanmusic/lib' and item.linkname not in ('', '.', '..')
                    and '/' not in item.linkname, 'Unsafe DEB link')
            files[name] = None
        else:
            require(item.isfile(), f'Unexpected payload type at {name}')
            files[name] = digest(archive.extractfile(item)) if name in PROGRAMS else None
    require(SHARED.union(PROGRAMS) <= files.keys(), 'Incomplete desktop payload')
    return files


def inspect_package(package, version, architecture, home, env):
    # Read tar metadata before handing any archive to dpkg. Do not extract it here.
    def inspect(option, check):
        with tempfile.TemporaryFile(dir=home) as output:
            subprocess.run(['/usr/bin/dpkg-deb', option, package], check=True, env=env,
                           cwd=home, stdout=output, timeout=120)
            output.seek(0)
            with tarfile.open(fileobj=output, mode='r|') as tar:
                return check(tar)
    inspect('--ctrl-tarfile', lambda tar: check_control(tar, version, architecture))
    return inspect('--fsys-tarfile', check_payload)


def transaction(root, action, package):
    require(root.is_absolute() and root.name == 'rootfs' and root.parent.name.startswith('wan-deb-')
            and root.resolve() == root, 'Unsafe dpkg root')
    require(action in ('--install', '--remove'), 'Unsupported transaction')
    return ['/usr/bin/dpkg', f'--root={root}', f'--admindir={root}/var/lib/dpkg',
            f'--log={root}/dpkg.log', '--no-triggers', '--force-not-root', '--force-depends',
            action, package if action == '--install' else 'wanmusic']


def check_installed(root, files, version, architecture):
    status = (root / 'var/lib/dpkg/status').read_text()
    require('Package: wanmusic\n' in status and 'Status: install ok installed\n' in status
            and f'Version: {version}\n' in status and f'Architecture: {architecture}\n' in status,
            'Installation missing from private dpkg database')
    for name in PROGRAMS:
        target = root / name
        require(not target.is_symlink() and target.is_file() and os.access(target, os.X_OK),
                f'Expected executable {name}')
        with target.open('rb') as stream:
            header = stream.read(20)
            machine = {'amd64': 62, 'arm64': 183, 'musl-linux-arm64': 183}[architecture]
            require(header.startswith(b'\x7fELF\x02\x01') and int.from_bytes(header[18:20], 'little') == machine,
                    f'Wrong installed executable architecture for {name}')
            stream.seek(0)
            require(digest(stream) == files[name], f'Installed bytes differ for {name}')
    desktop = (root / DESKTOP).read_text().splitlines()
    require([s for s in desktop if s.startswith('Exec=')] == ['Exec=/opt/wanmusic/bin/WanMusic %U']
            and f'Icon={APP_ID}' in desktop and 'Type=Application' in desktop,
            'Desktop entry does not point to the installed app')
    require(all((root / name).is_file() for name in SHARED), 'Missing desktop registration files')


def verify(output, version, architecture, scratch):
    require(sys.platform == 'linux' and os.geteuid() != 0, 'Run as an unprivileged Linux user')
    name = f'wanmusic_{version}_{architecture}.deb'
    require(re.fullmatch(r'wanmusic_\d+\.\d+\.\d+_[a-z0-9-]+\.deb', name)
            and list(output.glob('*.deb')) == [output / name] and not (output / name).is_symlink(),
            'Expected only the newly built DEB')
    with tempfile.TemporaryDirectory(prefix='wan-deb-', dir=scratch) as tmp:
        work = Path(tmp).resolve()
        package = work / name
        shutil.copyfile(output / name, package)
        with package.open('rb') as stream:
            expected = f'{digest(stream)}  {name}'
        require(expected in (output / 'SHA256SUMS').read_text().splitlines(), 'DEB checksum mismatch')
        root = work / 'rootfs'
        db = root / 'var/lib/dpkg'
        for folder in ('info', 'updates', 'triggers', 'parts'):
            (db / folder).mkdir(parents=True)
        (db / 'status').touch()
        env = dict(PATH='/usr/bin:/bin:/usr/sbin:/sbin', LANG='C', HOME=str(work), TMPDIR=str(work),
                   DPKG_ROOT=str(root), DPKG_ADMINDIR=str(db))
        files = inspect_package(package, version, architecture, work, env)
        markers = [root / 'home/test/.local/share/WanMusicProject/WanMusic/keep',
                   root / 'opt/another-app/keep', root / 'usr/share/applications/other.desktop']
        token = os.urandom(32)
        for marker in markers:
            marker.parent.mkdir(parents=True, exist_ok=True)
            marker.write_bytes(token)
        for stage in ('install', 'repair', 'remove'):
            if stage == 'repair':
                (root / PROGRAMS[1]).unlink()
            action = '--remove' if stage == 'remove' else '--install'
            subprocess.run(transaction(root, action, package), cwd=work, env=env, check=True, timeout=150)
            if stage == 'remove':
                require(not any(os.path.lexists(root / item) for item in files), 'Package files survived removal')
                require('Status: install ok installed' not in (db / 'status').read_text(),
                        'Private database still lists the application as installed')
            else:
                check_installed(root, files, version, architecture)
            require(all(marker.read_bytes() == token for marker in markers), 'Unrelated data changed')
            print(f'PASS isolated DEB {stage}', flush=True)


if __name__ == '__main__':
    require(len(sys.argv) == 1 and sys.platform == 'linux' and os.environ.get('GITHUB_ACTIONS') == 'true'
            and os.environ.get('RUNNER_ENVIRONMENT') == 'github-hosted'
            and os.environ.get('RUNNER_ARCH') == 'X64'
            and Path(os.environ['GITHUB_WORKSPACE']).resolve() == ROOT, 'Expected Linux Actions checkout')
    project = (ROOT / 'CMakeLists.txt').read_text()
    version = re.search(r'project\(WanMusic VERSION (\d+\.\d+\.\d+)', project)[1]
    verify(ROOT / 'build/dist', version, 'amd64', Path(os.environ['RUNNER_TEMP']))
