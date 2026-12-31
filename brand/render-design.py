#!/usr/bin/env python3
"""把 brand/wanmusic-icon.svg 渲染成 make-icons.py 消费的设计源图。

产物(写入 resources/,随仓库提交):
- originicon-square.png  满幅 1024 正方形设计稿(无圆角、无透明区)——
  make-icons.py 所有平台图标(裁角、画布、ico、hicolor、关于页)的唯一设计源
- app/tray-glyph.png     黑色标志的 2048(2× 超采样)渲染反演 alpha
  (纯黑 + alpha,精确覆盖度、零阈值)——tray 子命令的剪影源

渲染依赖 macOS 的 qlmanage(SVG → PNG,WebKit 内核,渐变/贝塞尔保真);
改完 SVG 后运行本脚本,再执行 packaging/make-icons.py all 重出全套图标。
"""

import subprocess
import sys
import tempfile
from pathlib import Path

import PIL.Image as Image

BRAND = Path(__file__).resolve().parent
RESOURCES = BRAND.parent / "resources"

MARK = '''  <!-- 符头:正圆实心 -->
  <circle cx="426" cy="625" r="192" fill="{gold}"/>
  <!-- 符干:竖直,右缘 x=618 与圆右极点 (618,625) 相切;顶部伸入弯管消除接缝 -->
  <rect x="511" y="360" width="107" height="265" fill="{gold}"/>
  <!-- 弯管:同心圆弧 R162(外) = rf55(内) + 杆粗 107;顶杠右端半圆,右极点 x=790 -->
  <path d="M 511 369 A 162 162 0 0 1 673 207 L 736.5 207 A 53.5 53.5 0 0 1 736.5 314 L 673 314 A 55 55 0 0 0 618 369 Z" fill="{gold}"/>'''

DEFS = '''  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#1B232C"/>
      <stop offset="1" stop-color="#0F1419"/>
    </linearGradient>
    <radialGradient id="glow" cx="0.55" cy="0.42" r="0.55">
      <stop offset="0" stop-color="#E0B420" stop-opacity="0.28"/>
      <stop offset="1" stop-color="#E0B420" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="gold" gradientUnits="userSpaceOnUse" x1="512" y1="207" x2="512" y2="817">
      <stop offset="0" stop-color="#EDC23A"/>
      <stop offset="1" stop-color="#CC9A0C"/>
    </linearGradient>
  </defs>'''


def svg_tile(x):
    """瓷贴底与光晕。满幅光栅化时瓷贴为正方形:圆角形状交给 make-icons.py 的
    平台蒙版,保证 RGB 与 alpha 不脱节。"""
    return f'''  <rect x="{x}" y="{x}" width="{1024 - 2 * x}" height="{1024 - 2 * x}" fill="url(#bg)"/>
  <rect x="{x}" y="{x}" width="{1024 - 2 * x}" height="{1024 - 2 * x}" fill="url(#glow)"/>'''


svg_fullbleed = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024" width="1024" height="1024">
  <title>WanMusic app icon</title>
{DEFS}
{svg_tile(0)}
{MARK.format(gold='url(#gold)', bar='#F6F2EA')}
</svg>
'''

svg_silhouette = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024" width="1024" height="1024">
  <title>WanMusic tray glyph</title>
  <rect x="0" y="0" width="1024" height="1024" fill="#FFFFFF"/>
{MARK.format(gold='#000000', bar='#000000')}
</svg>
'''


def rasterize(svg_text: str, size: int = 1024) -> Image.Image:
    """SVG → RGBA 位图。qlmanage 会把透明区压白,故设计源一律以满幅正方形
    或白底黑场的形态渲染,不依赖透明度。"""
    with tempfile.TemporaryDirectory() as td:
        svg = Path(td) / "in.svg"
        svg.write_text(svg_text)
        subprocess.run(
            ["qlmanage", "-t", "-s", str(size), "-o", str(td), str(svg)],
            check=True, capture_output=True,
        )
        raw = Path(td) / "in.svg.png"
        im = Image.open(raw).convert("RGBA")
        if im.size != (size, size):
            im = im.resize((size, size), Image.LANCZOS)
        return im


def main() -> int:
    # 满幅方形设计稿(qlmanage 压平后本就是不透明的正方形,无角可恢复)
    square = rasterize(svg_fullbleed)
    square.save(RESOURCES / "originicon-square.png", optimize=True)

    # 托盘剪影:设计稿黑色标志以 2048(2× 超采样)渲染。qlmanage 压平为黑场白底,
    # 纯黑覆盖度满足 pixel = 255×(1−coverage),反演 alpha 即得矢量级边缘,
    # 不经任何阈值抠图
    lum = rasterize(svg_silhouette, size=2048).convert("L")
    alpha = lum.point(lambda v: 255 - v)
    glyph = Image.new("RGBA", lum.size, (0, 0, 0, 255))
    glyph.putalpha(alpha)
    glyph.crop(alpha.getbbox()).save(
        RESOURCES / "app" / "tray-glyph.png", optimize=True)

    # 自检:方图四角不透明且为深色瓷贴(设计稿无角)、剪影实心区为纯黑
    px = [square.getpixel(p)[:3] for p in [(3, 3), (1018, 3), (3, 1018), (1018, 1018)]]
    assert all(sum(p) < 200 for p in px), f"方图四角应为深色瓷贴: {px}"
    glyph_check = Image.open(RESOURCES / "app" / "tray-glyph.png").convert("RGBA")
    assert glyph_check.width > 800 and glyph_check.height > 700, f"剪影尺寸异常: {glyph_check.size}"
    gp = glyph_check.load()
    solid = [gp[x, y] for y in range(0, glyph_check.height, 8)
             for x in range(0, glyph_check.width, 8) if gp[x, y][3] > 200]
    assert solid and all(p[:3] == (0, 0, 0) for p in solid), "剪影实心区存在非黑色像素"
    print("设计源已生成:",
          (RESOURCES / "originicon-square.png").stat().st_size, "bytes /",
          (RESOURCES / "app" / "tray-glyph.png").stat().st_size, "bytes")
    print("下一步:python3 packaging/make-icons.py all && python3 packaging/make-icons.py check")
    return 0


if __name__ == "__main__":
    sys.exit(main())
