"""Check monotonic playback and sample RSS and CPU using only a local silent WAV."""
import subprocess
import sys
import time
import tempfile
import wave
from pathlib import Path
from core_session import core


def run(binary,root):
    wav = Path(root,'one-minute.wav')
    with wave.open(str(wav),'wb') as w:
        w.setparams((1,2,44100,0,'NONE',''))
        w.writeframes(bytes(44100 * 2 * 110))
    with core(binary,root) as s:
        s.call('playback.playItem',source=-1,path=str(wav),name='soak')
        s.wait('audio.positionTick',lambda p:p['position']>=5000)
        print('Local playback at 5s, RSS KiB and CPU %',
              subprocess.check_output(['ps','-o','rss=,pcpu=','-p',str(s.proc.pid)],text=True).strip(),flush=True)
        epoch = time.monotonic()
        last = 0
        reported = False
        while time.monotonic()-epoch < 102:
            tick = s.wait('audio.positionTick',lambda m:m['playing'])
            assert tick['position']>=last
            last=tick['position']
            if last>=60000 and not reported:
                reported=True
                print('Local playback at 60s, RSS KiB and CPU %',
                      subprocess.check_output(['ps','-o','rss=,pcpu=','-p',str(s.proc.pid)],text=True).strip(),flush=True)
            if last >= 85000:
                break
        assert last >= 85000
        print(f'PASS: local position {last} ms')


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as root:
        run(sys.argv[1],root)
