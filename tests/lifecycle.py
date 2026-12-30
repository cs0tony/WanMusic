"""Start a dedicated daemon and verify two Widgets sessions against that same daemon."""
import argparse
import mmap
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
import uuid

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('binary', type=Path)
parser.add_argument('settle_seconds', nargs='?', type=float, default=2)
parser.add_argument('--self-tests', action='store_true', help='Run the embedded checks in a test build')
options = parser.parse_args()
binary = str(options.binary.resolve())
settle_seconds = options.settle_seconds
if options.self_tests:
    # A production binary ignores unknown flags and would start a normal session.
    with open(binary, 'rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as image:
        if image.find(b'--ipc-self-test') < 0 or image.find(b'--self-check') < 0:
            parser.error('Use a WANMUSIC_ENABLE_UI_TESTS=ON build for --self-tests')
if settle_seconds < 0:
    raise ValueError('Startup observation time must be nonnegative')
with tempfile.TemporaryDirectory(prefix="wan-test-") as tmp:
    env = dict(os.environ, HOME=tmp, CFFIXED_USER_HOME=tmp, XDG_CONFIG_HOME=tmp,
               XDG_DATA_HOME=tmp, XDG_CACHE_HOME=tmp, QT_QPA_PLATFORM='offscreen',
               QT_QUICK_BACKEND='software', QT_FORCE_STDERR_LOGGING='1',
               WANMUSIC_TEST_HOME='1', WANMUSIC_DATA_DIR=str(Path(tmp, 'data')),
               WANMUSIC_TEST_MODE='1',
               WANMUSIC_IPC_NAME="test-"+uuid.uuid4().hex)
    logs = {}
    # The shell announces creation after constructing the actual Widgets window.
    created = re.compile(r'\[App\] [^\r\n]+ \d+ ms')
    qml_error = re.compile(r'ReferenceError|TypeError|Cannot assign|Binding loop|Unable to assign'
                           r'|is not a type|is not installed|qml:.*Error:')

    def output(process):
        return logs[process].read_text(encoding='utf-8', errors='replace')

    def hello_count(daemon):
        return output(daemon).count('completed AppHello')

    def wait_for(process, ready, description, timeout=15):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise RuntimeError(f'{description} exited with {process.returncode}')
            if ready(output(process)):
                return
            time.sleep(.1)
        raise TimeoutError(description)

    def start(name, *args):
        # Concurrent writers can split each other's readiness messages on Windows.
        path = Path(tmp, f'{name}.log')
        with path.open('xb') as log:
            child = subprocess.Popen([binary, *args], env=env, stdout=log, stderr=subprocess.STDOUT)
        logs[child] = path
        return child

    def stop(child):
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=4)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()

    try:
        if options.self_tests:
            for flag in ('--self-check', '--ipc-self-test'):
                if start(flag[2:], flag).wait(timeout=20) != 0:
                    raise RuntimeError(f'{flag} failed')
        daemon = start('daemon', '--daemon')
        wait_for(daemon, lambda log: '[DaemonHost] Started on' in log, 'daemon startup')
        for i in (1, 2):
            previous_hellos = hello_count(daemon)
            ui = start(f'ui-{i}', '--ui')
            wait_for(ui, lambda log: created.search(log) and hello_count(daemon) > previous_hellos,
                     f'Widgets window {i}')
            time.sleep(settle_seconds)
            if daemon.poll() is not None or ui.poll() is not None:
                raise RuntimeError('early exit')
            if start(f'forward-{i}').wait(timeout=10) != 0:
                raise RuntimeError('second instance failed to forward')
            if daemon.poll() is not None or ui.poll() is not None:
                raise RuntimeError('forwarding replaced active process')
            stop(ui)
        if any(qml_error.search(output(child)) for child in logs):
            raise RuntimeError('QML errors')
        prefix = 'self-check, IPC, ' if options.self_tests else ''
        print(f'PASS: {prefix}two Widgets sessions, single-instance forwarding')
    except Exception:
        for child, path in logs.items():
            print(f'--- {path.name} ---\n{output(child)[-6000:]}', file=sys.stderr)
        raise
    finally:
        for child in reversed(logs):
            stop(child)
