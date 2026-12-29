#!/usr/bin/env python3
"""fetch-lucide-font.py — 下载官方 lucide-static 字体并校验映射表。

  1. 从 npm registry 下载 lucide-static@<ver> tarball（内存解包，不落仓库）；
  2. fontTools 解析 font/lucide.ttf（numGlyphs/cmap/family 名）；
  3. 逐一校验 resources/icons/lucide-mapping.json 的 cp 都在官方字体 cmap
     内、且与官方 codepoints.json 一致；
  4. 校验通过后同步字体和同一版本的许可文本。

用法：python3 tools/fetch-lucide-font.py [version]（默认 1.96.0）
建议以 `python3 -I` 运行。依赖：fontTools（pip3 install fonttools）。
"""
import json
import pathlib
import sys
import tarfile
import urllib.request
from io import BytesIO

REPO = pathlib.Path(__file__).resolve().parent.parent
MAP = REPO / "resources" / "icons" / "lucide-mapping.json"
FONT_OUT = REPO / "resources" / "fonts" / "lucide.ttf"
REGISTRY = "https://registry.npmjs.org/lucide-static/-/lucide-static-{ver}.tgz"


def main() -> int:
    ver = sys.argv[1] if len(sys.argv) > 1 else "1.96.0"
    url = REGISTRY.format(ver=ver)
    blob = None
    for attempt in range(1, 4):
        try:
            print(f"downloading {url} (attempt {attempt})")
            with urllib.request.urlopen(url, timeout=120) as r:
                blob = r.read()
            break
        except OSError as e:
            if attempt == 3:
                print(f"下载失败：{e}")
                return 1
    print(f"tarball {len(blob)} bytes")

    with tarfile.open(fileobj=BytesIO(blob), mode="r:gz") as tf:
        ttf_blob = tf.extractfile("package/font/lucide.ttf").read()
        license_blob = tf.extractfile("package/LICENSE").read()
        cps_json = json.load(tf.extractfile("package/font/codepoints.json"))
    print(f"font {len(ttf_blob)} bytes, codepoints.json {len(cps_json)} names")

    try:
        import site
        if site.USER_SITE and site.USER_SITE not in sys.path:
            sys.path.append(site.USER_SITE)  # -I 运行时恢复用户 site（fontTools 所在）
        from fontTools.ttLib import TTFont
    except ImportError:
        print("fontTools 不可用，无法校验，中止（不落位）")
        return 1
    font = TTFont(BytesIO(ttf_blob))
    cmap = font.getBestCmap()
    rec = font["name"].getName(1, 3, 1) or font["name"].getName(1, 1, 0)
    family = rec.toUnicode() if rec else "?"
    print(f"fontTools: numGlyphs={font['maxp'].numGlyphs} cmap={len(cmap)} "
          f"upm={font['head'].unitsPerEm} family={family!r}")

    mapping = json.loads(MAP.read_text(encoding="utf-8"))
    glyphs = mapping["glyphs"]
    bad = []
    for name, entry in sorted(glyphs.items()):
        cp = int(entry["cp"], 16)
        official = cps_json.get(entry.get("lucide", name))
        if official != cp:
            bad.append(f"{name}: cp={entry['cp']} 与官方 codepoints.json "
                       f"({official and hex(official)}) 不一致")
        if cp not in cmap:
            bad.append(f"{name}: 码点 {entry['cp']} 不在官方字体 cmap 内")
    if bad:
        print("映射校验失败：")
        print("\n".join(bad))
        return 1
    print(f"映射校验通过：{len(glyphs)} 名全部在官方字体与官方码点表内")

    (REPO / "licenses/Lucide.txt").write_bytes(license_blob)
    FONT_OUT.write_bytes(ttf_blob)
    print(f"已落位 {FONT_OUT}（{FONT_OUT.stat().st_size} bytes）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
