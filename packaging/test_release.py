"""Exercise release assembly with small stand-ins for all desktop packages."""
from hashlib import sha256
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from release import assemble, packages, validate


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.artifacts = Path(tmp.name, 'artifacts')
        self.output = Path(tmp.name, 'release')
        self.version = '1.2.3'
        self.files = packages(self.version)
        for artifact, name in self.files.items():
            directory = self.artifacts / artifact
            directory.mkdir(parents=True)
            data = artifact.encode()
            (directory / name).write_bytes(data)
            (directory / 'SHA256SUMS').write_bytes(f'{sha256(data).hexdigest()}  {name}\r\n'.encode())

    def test_release_contains_nine_distinct_packages_and_one_manifest(self):
        assemble(self.artifacts, self.output, self.version)
        self.assertEqual(len(set(self.files.values())), 9)
        self.assertEqual({p.name for p in self.output.iterdir()}, {*self.files.values(), 'SHA256SUMS'})
        checksums = (self.output / 'SHA256SUMS').read_text().splitlines()
        self.assertEqual(len(checksums), 9)
        for artifact, name in self.files.items():
            data = (self.output / name).read_bytes()
            self.assertEqual(data, artifact.encode())
            self.assertIn(f'{sha256(data).hexdigest()}  {name}', checksums)

    def assert_rejected(self):
        with self.assertRaises(ValueError):
            assemble(self.artifacts, self.output, self.version)
        self.assertFalse(self.output.exists())

    def test_missing_or_unexpected_artifact(self):
        directory = self.artifacts / 'WanMusic-Linux-X64'
        directory.rename(self.artifacts.parent / directory.name)
        self.assert_rejected()
        (self.artifacts.parent / directory.name).rename(directory)
        (self.artifacts / 'WanMusic-Extra').mkdir()
        self.assert_rejected()

    def test_architectures_cannot_be_swapped_even_with_valid_checksums(self):
        arm = self.artifacts / 'WanMusic-AppImage-ARM64'
        intel = self.artifacts / 'WanMusic-AppImage-X64'
        tmp = self.artifacts.parent / 'tmp'
        arm.rename(tmp)
        intel.rename(arm)
        tmp.rename(intel)
        self.assert_rejected()

    def test_corrupt_package(self):
        artifact = 'WanMusic-Arch-aarch64'
        (self.artifacts / artifact / self.files[artifact]).write_bytes(b'corrupt')
        self.assert_rejected()

    def test_extra_file(self):
        (self.artifacts / 'WanMusic-Tar-X64' / 'build.log').touch()
        self.assert_rejected()

    def test_symlink_in_place_of_package(self):
        artifact = 'WanMusic-macOS-X64'
        package = self.artifacts / artifact / self.files[artifact]
        original = package.rename(self.artifacts.parent / package.name)
        package.symlink_to(original)
        self.assert_rejected()

    def test_version_mismatch(self):
        validate('v1.2.3-rc.1', '', self.version)
        with self.assertRaises(ValueError):
            validate('v1.2.4', '', self.version)
        self.version = '1.2.4'
        self.assert_rejected()


if __name__ == '__main__':
    unittest.main()
