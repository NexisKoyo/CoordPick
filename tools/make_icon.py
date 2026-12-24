"""アプリのアイコン（app/CoordPick.ico）を描く。 python tools/make_icon.py <出力.ico> [<確認用.png>]

図柄: 座標の格子の上で、1点を照準で拾う。小さい寸法では格子を省き、照準と点だけにする。
"""
import sys
from PIL import Image, ImageDraw

S = 1024                      # 描くときの大きさ（縮めて滑らかにする）
TOP, BOTTOM = (24, 92, 140), (14, 52, 96)      # 地の色（上→下）
GRID = (255, 255, 255, 46)
WHITE = (255, 255, 255, 255)
POINT = (255, 152, 40, 255)   # 拾う点

def draw(simple):
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    grad = Image.new("RGBA", (S, S))
    gd = ImageDraw.Draw(grad)
    for y in range(S):
        t = y / (S - 1)
        gd.line([(0, y), (S, y)], fill=tuple(round(a + (b - a) * t) for a, b in zip(TOP, BOTTOM)) + (255,))
    mask = Image.new("L", (S, S), 0)
    m = 40
    ImageDraw.Draw(mask).rounded_rectangle([m, m, S - m, S - m], radius=200, fill=255)
    img.paste(grad, (0, 0), mask)
    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    cx, cy = 560, 470          # 拾う点。格子の交点に置く
    if not simple:
        step = 150
        for k in range(-4, 5):
            x = cx + k * step; y = cy + k * step
            if m + 60 < x < S - m - 60: d.line([(x, m + 30), (x, S - m - 30)], fill=GRID, width=10)
            if m + 60 < y < S - m - 60: d.line([(m + 30, y), (S - m - 30, y)], fill=GRID, width=10)
        # 座標軸（左下の原点から）
        ox, oy = cx - 2 * step, cy + 2 * step
        d.line([(ox, oy), (ox, m + 110)], fill=(255, 255, 255, 150), width=18)
        d.line([(ox, oy), (S - m - 110, oy)], fill=(255, 255, 255, 150), width=18)
    r = 250 if simple else 200
    w = 64 if simple else 44
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=WHITE, width=w)
    gap, ext = (110, 110) if simple else (90, 90)
    for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        d.line([(cx + dx * gap, cy + dy * gap), (cx + dx * (r + ext), cy + dy * (r + ext))], fill=WHITE, width=w)
    pr = 92 if simple else 70
    d.ellipse([cx - pr, cy - pr, cx + pr, cy + pr], fill=POINT)
    layer.putalpha(Image.composite(layer.getchannel("A"), Image.new("L", (S, S), 0), mask))
    return Image.alpha_composite(img, layer)

def main():
    sizes = [256, 128, 64, 48, 32, 24, 16]
    full, simple = draw(False), draw(True)
    frames = [(simple if n <= 32 else full).resize((n, n), Image.LANCZOS) for n in sizes]
    frames[0].save(sys.argv[1], format="ICO", append_images=frames[1:], sizes=[(n, n) for n in sizes])
    if len(sys.argv) > 2:
        sheet = Image.new("RGBA", (256 + 20 + 128 + 20 + 64 + 20 + 48 + 20 + 32 + 20 + 16 + 40, 296), (240, 240, 240, 255))
        x = 20
        for f in frames:
            if f.width == 24: continue
            sheet.paste(f, (x, 20), f); x += f.width + 20
        sheet.save(sys.argv[2])

if __name__ == "__main__":
    main()
