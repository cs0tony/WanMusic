"""Run macOS bundle copies under a temporary HOME. Deny access to the original home and IP network."""
import os
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path

from core_session import Session


def check(upper,lower,qt):
    with tempfile.TemporaryDirectory(dir='/private/tmp',prefix='wan-coexist-') as t:
        home=Path(t)
        prefix = ['sandbox-exec','-D','ORIGINAL='+str(Path.home()),'-p',
                  '(version 1)(allow default)(deny file-read* file-write* (subpath (param "ORIGINAL")))'
                  '(deny network-outbound (remote ip "*:*"))']
        qpa=home/'plugins'
        qpa.mkdir()
        subprocess.run(['ditto',qt/'plugins/platforms/libqoffscreen.dylib',qpa/'libqoffscreen.dylib'],check=True)
        tag=uuid.uuid4().hex[:12]
        env=dict(HOME=t,CFFIXED_USER_HOME=t,TMPDIR=t,XDG_RUNTIME_DIR=t,XDG_CONFIG_HOME=t,
                 XDG_CACHE_HOME=t,XDG_DATA_HOME=t,QT_QUICK_BACKEND='software',
                 QT_QPA_PLATFORM='offscreen',QT_QPA_PLATFORM_PLUGIN_PATH=str(qpa),
                 WANMUSIC_IPC_NAME=tag,QUEMUSIC_IPC_NAME=tag,WANMUSIC_TEST_MODE='1',PATH='/usr/bin:/bin')
        procs=[]
        clients=[]
        paths=[]
        try:
            for src,name,stem in [(upper,'QueMusic','qm-'),(lower,'WanMusic','wan-')]:
                app=home/(name+'.app')
                subprocess.run(['ditto',src,app],check=True)
                exe=app/'Contents/MacOS'/name
                paths.append(exe)
                with open(home/(name+'.log'),'wb') as log:
                    procs.append(subprocess.Popen(prefix+[exe,'--daemon'],env=env,stdout=log,stderr=log))
                sock=socket.socket(socket.AF_UNIX)
                sock.settimeout(5)
                # A freshly copied app can spend several seconds in macOS
                # verification before main(). Keep a finite cold-start budget.
                started = time.monotonic()
                while time.monotonic() - started < 20:
                    code = procs[-1].poll()
                    if code is not None:
                        raise RuntimeError(f'{name} exited before IPC with status {code}')
                    matches = list(home.rglob(stem+tag+'.sock'))
                    if matches:
                        try:
                            sock.connect(str(matches[0]))
                        except (FileNotFoundError, ConnectionRefusedError):
                            pass  # Socket published just before listen().
                        else:
                            break
                    time.sleep(.1)
                else:
                    raise RuntimeError(name+' IPC timeout')
                print(name, 'IPC ready in', round(time.monotonic() - started, 2), 's')
                session=Session(sock)
                session.call('app.hello')
                session.call('config.set',key='downloadFolder',value=str(home / (name+'-test')))
                clients.append(session)
                assert procs[-1].poll() is None
            for i,exe in enumerate(paths):
                subprocess.run(prefix+[exe],env=env,capture_output=True,timeout=12,check=True)
                clients[i].wait('app.raise',timeout=5)
                other=clients[1-i]
                other.call('app.hello')
                assert not any(e.get('m')=='app.raise' for e in other.events)
                print('PASS: secondary launch forwarded only to',exe.name)
            for client,proc in zip(clients,procs):
                client.call('app.quitAll')
                assert proc.wait(timeout=10)==0
            ini = [p for p in home.rglob('*.ini') if p.is_file()]
            print('Settings', [str(p.relative_to(home)) for p in ini])
            for name in ('WanMusic','QueMusic'):
                selected = [f for f in ini if name+'-test' in f.read_text(errors='ignore')]
                assert len(selected)==1 and name.lower() in str(selected[0]).lower(), name
            print('PASS: two independent daemons and settings under the same temporary home')
        except Exception:
            for file in home.glob('*.log'):
                print([line for line in file.read_text(errors='replace').splitlines() if 'DaemonHost' in line][-4:])
            raise
        finally:
            for client in clients: client.client.close()
            for proc in procs:
                if proc.poll() is None:
                    proc.terminate()
                    try: proc.wait(timeout=5)
                    except subprocess.TimeoutExpired: proc.kill(); proc.wait()


if __name__=='__main__':
    check(*map(Path,sys.argv[1:4]))
