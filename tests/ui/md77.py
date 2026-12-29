# SPDX-License-Identifier: Apache-2.0
"""Generate original single-frequency test tones and solid-color covers for local metadata."""
import json
import subprocess
import sys
from pathlib import Path

root = Path(sys.argv[1])
root.mkdir(parents=True, exist_ok=True)


def render(name, *args):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", *args, str(root / name)],
                   check=True)


for name, color in (("FrOnT.png", "blue"), ("无标签 - 白昼.png", "green")):
    render(name, "-f", "lavfi", "-i", f"color={color}:s=96x96", "-frames:v", "1")

tone = ("-f", "lavfi", "-i", "sine=frequency=415:sample_rate=44100:duration=6")
for ext in ("mp3", "flac", "m4a", "wav", "ogg"):
    art = ("-f", "lavfi", "-i", "color=red:s=96x96:d=0.04", "-map", "0:a", "-map", "1:v",
           "-c:v", "png", "-disposition:v", "attached_pic") if ext in ("mp3", "flac", "m4a") else ()
    render(f"样本 #{ext}.{ext}", *tone, *art, "-metadata", f"title=标记曲名 {ext}",
           "-metadata", "artist=合成甲", "-metadata", "album=标签专辑")
for name in ("短波 - 频率.aac", "无标签 - 白昼.wav", "02 - 实验.wav"):
    render(name, *tone)
(root / "样本 #flac.json").write_text(
    json.dumps({"title": "手工曲名", "artist": "手工歌手", "duration": 6}), encoding="utf-8")
(root / "样本 #wav.json").write_text(
    json.dumps({"cover": "无标签 - 白昼.png"}), encoding="utf-8")
