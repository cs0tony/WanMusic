"""Generate silent PCM and exercise playback, saved queues and WebDAV media over loopback."""
import http.server
import sqlite3
import subprocess
import tempfile
import threading
import sys
import wave
from pathlib import Path

from core_session import core

with tempfile.TemporaryDirectory() as root:
    wav = Path(root, 'silence.wav')
    with wave.open(str(wav),'wb') as w:
        w.setparams((1,2,44100,0,'NONE',''))
        w.writeframes(bytes(44100 * 2 * 15))
    wav.with_suffix('.lrc').write_text('[00:00.00]Local test\n[00:01.00]Line two')
    fetched = threading.Event()
    class WebDav(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != '/silence.wav': return self.send_error(404)
            data = wav.read_bytes()
            start = int(self.headers.get('Range','bytes=0-').split('=')[1].split('-')[0])
            self.send_response(206 if start else 200)
            self.send_header('Content-Type','audio/wav')
            self.send_header('Content-Length',str(len(data)-start))
            self.send_header('Accept-Ranges','bytes')
            if start: self.send_header('Content-Range',f'bytes {start}-{len(data)-1}/{len(data)}')
            self.end_headers()
            try: self.wfile.write(data[start:])
            except (BrokenPipeError, ConnectionResetError): return
            fetched.set()
    with http.server.ThreadingHTTPServer(('127.0.0.1',0),WebDav) as server:
        threading.Thread(target=server.serve_forever,daemon=True).start()
        with core(sys.argv[1],root) as session:
            session.call('playback.playItem',path=str(wav),name='local',source=-1)
            print('local',session.wait('audio.positionTick',lambda m:m['position']>5000))
            print("Playing RSS (KiB), CPU %", subprocess.check_output(["ps", "-o", "rss=,pcpu=", "-p", str(session.proc.pid)],text=True).strip())
            session.events.clear()
            session.call('playback.playItem',path=f'http://127.0.0.1:{server.server_port}/silence.wav',name='dav',source=0)
            assert fetched.wait(6)
            print('WebDAV',session.wait('audio.positionTick',lambda m:m['position']>1600))
            session.call('queue.savePlaylist',name='P2')
            print(session.wait('queue.playlistResult'))
            session.call('playback.saveQueue')
        server.shutdown()
    db = next(Path(root).rglob('player_data.db'))
    with sqlite3.connect(db) as con:
        assert con.execute('PRAGMA user_version').fetchone()==(1,)
        assert set(con.execute('select source from playlist_songs'))=={('local',),('webdav',)}
        for platform in ('one','two'):
            con.execute("insert into favorites(id,title,source,type) values('same','Demo',?,'song')",(platform,))
        assert con.execute('select count(*) from favorites').fetchone()==(2,)
    with core(sys.argv[1],root) as fresh:
        assert 'silence.wav' in str(fresh.events)
        print('PASS: independent media IDs, persisted queue and restart')
