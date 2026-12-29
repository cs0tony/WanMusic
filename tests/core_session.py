"""POSIX local IPC harness. Tests use a private data directory, socket, and process."""
import os
import socket
import struct
import subprocess
import time
import tempfile
import uuid
from contextlib import contextmanager
from pathlib import Path


class Session:
    def __init__(self, client):
        import cbor2
        self.codec = cbor2
        self.client = client
        self.events = []
        self.counter = 0

    def read(self):
        def exact(count):
            data = bytearray()
            while len(data) < count:
                block = self.client.recv(count - len(data))
                if not block:
                    raise EOFError("daemon disconnected")
                data.extend(block)
            return bytes(data)
        size, = struct.unpack(">I", exact(4))
        assert 0 < size <= 32 * 1024 * 1024
        return self.codec.loads(exact(size))

    def call(self, method, **args):
        self.counter += 1
        data = self.codec.dumps(dict(t="req", id=self.counter, m=method, p=args))
        self.client.sendall(struct.pack(">I",len(data)) + data)
        while True:
            msg = self.read()
            if msg.get('t') == 'res' and msg.get('id') == self.counter:
                assert msg['ok'], msg
                return msg['p']
            self.events.append(msg)

    def wait(self, name, check=lambda data: True, timeout=12):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            for i, msg in enumerate(self.events):
                if msg.get('m') == name and check(msg['p']):
                    return self.events.pop(i)['p']
            self.events.append(self.read())
        raise TimeoutError((name, [m.get("m") for m in self.events[-10:]]))

@contextmanager
def core(binary, root, **options):
    address = '/tmp/wan-test-' + uuid.uuid4().hex
    env = dict(os.environ, HOME=root, CFFIXED_USER_HOME=root, XDG_CONFIG_HOME=root,
               XDG_DATA_HOME=root, XDG_CACHE_HOME=root, QT_QPA_PLATFORM='offscreen',
               QT_QUICK_BACKEND='software', WANMUSIC_TEST_MODE='1',
               WANMUSIC_TEST_HOME='1', WANMUSIC_DATA_DIR=str(Path(root, 'data')),
               WANMUSIC_IPC_NAME=address)
    env.update(options)
    with open(Path(root, "session.log"), "wb") as log, socket.socket(socket.AF_UNIX) as sock:
        started = time.monotonic()
        p = subprocess.Popen([binary, '--daemon'],env=env,stdout=log,stderr=log)
        try:
            sock.settimeout(10)
            for _ in range(500):
                if p.poll() is not None: raise RuntimeError(p.returncode)
                try: sock.connect(address)
                except (FileNotFoundError, ConnectionRefusedError): time.sleep(.02)
                else: break
            session = Session(sock)
            session.proc = p
            session.env = env
            session.call("app.hello")
            ms = int(1000 * (time.monotonic()-started))
            rss = subprocess.check_output(['ps','-o','rss=','-p',str(p.pid)],text=True)
            print(f"Daemon handshake {ms} ms, RSS {int(rss)} KiB")
            yield session
            session.call('app.quitAll')
            assert p.wait(timeout=10)==0
        except Exception:
            print(Path(root,'session.log').read_text(errors='replace')[-3200:])
            raise
        finally:
            if p.poll() is None:
                p.terminate()
                try: p.wait(timeout=3)
                except subprocess.TimeoutExpired: p.kill(); p.wait()
            Path(address).unlink(missing_ok=True)
