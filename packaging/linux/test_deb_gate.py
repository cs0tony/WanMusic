"""Portable DEB guard checks using in-memory archives. Never execute dpkg."""
from io import BytesIO
from pathlib import Path
import os
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import deb_gate as gate


def archive(files):
    buffer = BytesIO()
    with tarfile.open(fileobj=buffer, mode='w') as tar:
        for name, value in files.items():
            item = tarfile.TarInfo(name)
            if isinstance(value, str):
                item.type = tarfile.SYMTYPE
                item.linkname = value
                tar.addfile(item)
            else:
                item.size = len(value)
                tar.addfile(item, BytesIO(value))
    buffer.seek(0)
    return tarfile.open(fileobj=buffer, mode='r|')


class DebGateTest(unittest.TestCase):
    def setUp(self):
        self.control = {'./control': b'Package: wanmusic\nVersion: 1.2.3\nArchitecture: amd64\n'}
        self.files = {name: b'fixture' for name in gate.SHARED.union(gate.PROGRAMS)}

    def test_only_script_free_control(self):
        with archive(self.control) as tar:
            gate.check_control(tar, '1.2.3', 'amd64')
        for extra in ['preinst', 'postinst', 'prerm', 'postrm', 'triggers', 'conffiles', '../control']:
            with self.subTest(extra=extra), archive({**self.control, extra: b''}) as tar:
                with self.assertRaises(RuntimeError):
                    gate.check_control(tar, '1.2.3', 'amd64')

    def test_wrong_identity(self):
        for key in [b'wanmusic', b'1.2.3', b'amd64']:
            with archive({'control': self.control['./control'].replace(key, b'other')}) as tar:
                with self.assertRaises(RuntimeError):
                    gate.check_control(tar, '1.2.3', 'amd64')

    def test_allow_local_library_links_only(self):
        link = 'opt/wanmusic/lib/libQt6Core.so.6'
        with archive({**self.files, link: 'libQt6Core.so.6.12.1'}) as tar:
            self.assertIn(link, gate.check_payload(tar))
        for name, target in [(link, '../lib'), (link, '/etc'), ('etc/config', b''),
                             ('opt/wanmusic/../other', b''), ('/opt/wanmusic/absolute', b''),
                             ('usr/share/applications/other.desktop', b'')]:
            with self.subTest(name=name), archive({**self.files, name: target}) as tar:
                with self.assertRaises(RuntimeError):
                    gate.check_payload(tar)

    def test_required_desktop_entry_and_executables(self):
        for missing in (gate.DESKTOP, *gate.PROGRAMS):
            with archive({k: v for k, v in self.files.items() if k != missing}) as tar:
                with self.assertRaises(RuntimeError):
                    gate.check_payload(tar)

    def test_paths_never_default_to_system(self):
        with tempfile.TemporaryDirectory(prefix='wan-deb-') as tmp:
            root = Path(tmp).resolve() / 'rootfs'
            package = root.parent / 'test.deb'
            for action in ['--install', '--remove']:
                command = gate.transaction(root, action, package)
                self.assertIn(f'--root={root}', command)
                self.assertIn(f'--admindir={root}/var/lib/dpkg', command)
                self.assertIn(f'--log={root}/dpkg.log', command)
                self.assertIn('--no-triggers', command)
                self.assertEqual(command[-1], package if action == '--install' else 'wanmusic')
                with self.assertRaises(RuntimeError):
                    gate.transaction(Path(root.anchor), action, package)

    def test_root_and_bad_digest_cannot_start_dpkg(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(gate.sys, 'platform', 'linux'), \
                patch.object(gate.subprocess, 'run') as run:
            directory = Path(tmp)
            (directory / 'wanmusic_1.2.3_amd64.deb').write_bytes(b'fixture')
            (directory / 'SHA256SUMS').write_text('bad')
            for uid in (0, 1001):
                with patch.object(os, 'geteuid', return_value=uid, create=True):
                    with self.assertRaises(RuntimeError):
                        gate.verify(directory, '1.2.3', 'amd64', directory)
            run.assert_not_called()


if __name__ == '__main__':
    unittest.main()
