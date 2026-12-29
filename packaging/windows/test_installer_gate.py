"""Portable checks. All installer, shell, registry and application calls are simulated."""
from contextlib import ExitStack
from hashlib import sha256
from pathlib import Path
import os
import runpy
import tempfile
import unittest
from unittest.mock import patch

import installer_gate as gate


JOB = dict(GITHUB_ACTIONS='true', GITHUB_SERVER_URL='https://github.com', GITHUB_JOB='build',
           GITHUB_RUN_ID='43', GITHUB_RUN_ATTEMPT='2', RUNNER_ENVIRONMENT='github-hosted',
           RUNNER_OS='Windows', RUNNER_ARCH='X64', WANMUSIC_TEST_MODE='1',
           WAN_INSTALLER_JOB='github-hosted-43-2')


class InstallerGateTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name).resolve()

    def test_runner_contract(self):
        gate.require_runner(JOB, 'win32')
        for missing in JOB:
            with self.subTest(missing=missing), self.assertRaises(RuntimeError):
                gate.require_runner({k: v for k, v in JOB.items() if k != missing}, 'win32')
        for bad in [dict(RUNNER_ENVIRONMENT='self-hosted'), dict(WINEPREFIX='temp'),
                    dict(ACT='true'), dict(GITHUB_RUN_ATTEMPT='3')]:
            with self.assertRaises(RuntimeError):
                gate.require_runner({**JOB, **bad}, 'win32')
        with self.assertRaises(RuntimeError):
            gate.require_runner(JOB, 'darwin')

    def test_local_invocation_fails_before_side_effects(self):
        with patch.dict(os.environ, {}, clear=True), patch.object(gate.subprocess, 'run') as run, \
                patch.object(gate, 'preflight') as preflight, \
                patch.object(gate.sys, 'argv', ['gate', '--verify-github-hosted']):
            with self.assertRaises(RuntimeError):
                gate.main()
            run.assert_not_called()
            preflight.assert_not_called()

    def test_startup_requires_matching_hosted_kit_and_clean_profile(self):
        qt = self.root / 'Qt'
        with patch.object(gate, 'hosted_qt', return_value=qt), patch.object(gate, 'preflight') as profile:
            with self.assertRaises(RuntimeError):
                gate.preflight_startup(self.root / 'other')
            profile.assert_not_called()
            gate.preflight_startup(qt)
            profile.assert_called_once_with()

    def test_reject_existing_profile_or_registration(self):
        clean = lambda *a, **kw: None
        gate.require_clean([self.root / 'absent'], clean)
        with self.assertRaises(RuntimeError):
            gate.require_clean([self.root], clean)
        for name in (gate.UNINSTALL, gate.IDENTITY):
            for system in (True, False):
                for x86 in (True, False):
                    def lookup(k, machine, view32):
                        if (k, machine, view32) == (name, system, x86):
                            return {}
                    with self.assertRaises(RuntimeError):
                        gate.require_clean([], lookup)

    def test_checksum_and_unique_package(self):
        setup = self.root / 'WanMusic-1.0.0-win64-setup.exe'
        setup.write_bytes(b'fixture')
        (self.root / 'SHA256SUMS').write_text(f'{sha256(b"fixture").hexdigest()}  {setup.name}\n')
        self.assertEqual(gate.installer(self.root), (setup, '1.0.0'))
        setup.write_bytes(b'changed')
        with self.assertRaises(RuntimeError):
            gate.installer(self.root)
        (self.root / 'WanMusic-2.0.0-win64-setup.exe').touch()
        with self.assertRaises(RuntimeError):
            gate.installer(self.root)

    def test_deploy_imported_zlib_and_transitive_dlls(self):
        deploy = runpy.run_path(str(gate.ROOT / 'packaging/package.py'))['deploy_windows_dlls']
        runtime, deps = self.root / 'runtime', self.root / 'deps'
        runtime.mkdir()
        deps.mkdir()
        for name in ('libz-1.dll', 'zlib1.dll', 'other.dll'):
            (deps / name).touch()
        imports = {
            'WanMusic.exe': ['LIBZ-1.dll', 'Qt6Core.dll', 'api-ms-win-crt-stdio-l1-1-0.dll'],
            'Qt6Core.dll': ['other.dll'],
            'libz-1.dll': ['KERNEL32.dll'],
            'other.dll': ['Qt6Core.dll', 'missing.dll'],
        }
        (runtime / 'Qt6Core.dll').touch()

        def readobj(args, **kwargs):
            return ''.join('Format: COFF-x86-64\n' + ''.join(f'  Name: {dll}\n' for dll in imports[path.name])
                           for path in args[2:])

        with patch('subprocess.check_output', side_effect=readobj), patch('builtins.print'):
            external = deploy(runtime, 'llvm-readobj', [runtime / 'WanMusic.exe'], [deps])
        self.assertEqual(external, ['kernel32.dll', 'missing.dll'])
        self.assertEqual({p.name for p in runtime.iterdir()}, {'libz-1.dll', 'Qt6Core.dll', 'other.dll'})

    def test_reject_foreign_uninstall_command(self):
        for name in (*gate.PROGRAMS, 'unins000.exe'):
            (self.root / name).touch()
        info = dict(InstallLocation=str(self.root), DisplayVersion='1.0.0',
                    UninstallString=str(self.root / 'unins000.exe'))
        shell = dict(DisplayName='WanMusic', IconUri=str(self.root / 'WanMusic.exe'))

        def lookup(key, fields):
            return info if key == gate.UNINSTALL else shell

        gate.check_registration(self.root, '1.0.0', [], lookup)
        info['UninstallString'] += ' /unknown'
        with self.assertRaises(RuntimeError):
            gate.check_registration(self.root, '1.0.0', [], lookup)

    def test_mock_install_upgrade_reinstall_uninstall(self):
        temp = self.root / '_temp'
        driver = temp / 'Qt/test/kit/plugins/platforms/qoffscreen.dll'
        driver.parent.mkdir(parents=True)
        driver.touch()
        data = self.root / 'profile'
        setup, old = self.root / 'current.exe', self.root / 'baseline.exe'
        calls = []

        def simulate(args, **options):
            self.assertTrue(options['check'])
            self.assertIn('/NORESTART', args)
            self.assertIn('/VERYSILENT', args)
            calls.append(args[0].name)
            if args[0] == setup:
                app = options['cwd'] / 'Application'
                for name in ('Qt6Core.dll', 'platforms/qwindows.dll', 'sqldrivers/qsqlite.dll', 'qml/QtQuick/qmldir'):
                    path = app / name
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.touch()
            elif args[0] != old:
                self.assertEqual(args[0], options['cwd'] / 'Application/unins000.exe')

        env = dict(JOB, GITHUB_WORKSPACE=str(self.root), RUNNER_TEMP=str(temp), QT_VERSION='test')
        with ExitStack() as stack:
            mock = stack.enter_context
            mock(patch.dict(os.environ, env, clear=True))
            mock(patch.object(gate, 'ROOT', self.root))
            mock(patch.object(gate.sys, 'platform', 'win32'))
            mock(patch.object(gate.sys, 'argv', ['gate', '--verify-github-hosted']))
            mock(patch.object(gate.ctypes, 'WinDLL', create=True, return_value=object()))
            mock(patch.object(gate, 'preflight', return_value=([], data)))
            mock(patch.object(gate, 'baseline', return_value=old))
            mock(patch.object(gate, 'installer', return_value=(setup, '1.0.0')))
            mock(patch.object(gate, 'check_registration'))
            mock(patch.object(gate, 'reject_other_installs'))
            mock(patch.object(gate, 'require_clean'))
            mock(patch.object(gate, 'time'))
            mock(patch('builtins.print'))
            mock(patch.object(gate.runpy, 'run_path', return_value={'smoke': lambda *a, **kw: calls.append('smoke')}))
            mock(patch.object(gate.subprocess, 'run', side_effect=simulate))
            gate.main()
        self.assertEqual(calls, ['baseline.exe', 'current.exe', 'current.exe', 'smoke', 'unins000.exe'])


if __name__ == '__main__':
    unittest.main()
