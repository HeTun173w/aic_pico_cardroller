# -*- coding: utf-8 -*-
"""
AIC Pico 灯效预览渲染器

这里是 firmware/src/light.c 的逐位等价 Python 实现: 同样用 64 点正弦表、
同样的整数截断语义, t 的单位是毫秒。Configurator/index.html 里的 JS 预览
是同一套算法的第三份实现 —— 三份可以用 check_fx_math.js 对拍验证。

输出: 圆环/直线布局的对比图 + 每个效果的循环动图.
"""
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

N = 28                      # 灯珠数量 (对应 board_defs.h 的 RGB_LED_NUM)
LED_COLS, LED_ROWS = 9, 5   # 灯带绕长方形一圈: 长边 9 颗 / 短边 5 颗  (2*(9+5)=28)
LEVEL = 128                 # 预览亮度 (固件 level_idle 默认 24, 可用 level 命令改)
BG = (13, 15, 20)
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "output")

# ---------------------------------------------------------------- 固件等价数学
SIN_TAB = [
    0, 12, 25, 37, 49, 60, 71, 81,
    90, 98, 106, 112, 117, 122, 125, 126,
    127, 126, 125, 122, 117, 112, 106, 98,
    90, 81, 71, 60, 49, 37, 25, 12,
    0, -12, -25, -37, -49, -60, -71, -81,
    -90, -98, -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106, -98,
    -90, -81, -71, -60, -49, -37, -25, -12,
]


def cdiv(a, b):
    """C 的整数除法: 向零截断 (Python 的 // 是向下取整, 负值时不同)"""
    q = abs(a) // abs(b)
    return q if (a < 0) == (b < 0) else -q


def isin(i):
    return SIN_TAB[i & 63]


def icos(i):
    return SIN_TAB[(i + 16) & 63]


def rgb32_from_hsv(h, s, v):
    """与固件 rgb32_from_hsv 一致, 返回 (r, g, b) 三元组"""
    h &= 0xff
    s &= 0xff
    v &= 0xff
    if s == 0:
        return (v, v, v)
    region = h // 43
    rem = (h % 43) * 6
    p = (v * (255 - s)) >> 8
    q = (v * (255 - ((s * rem) >> 8))) >> 8
    t = (v * (255 - ((s * (255 - rem)) >> 8))) >> 8
    return [(v, t, p), (q, v, p), (p, v, t), (p, q, v), (t, p, v), (v, p, q)][region]


def apply_level(color, level):
    """与固件 apply_level 一致 (三元组版本)"""
    if isinstance(color, int):
        c1, c2, c3 = (color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff
        return ((c1 * level // 255) << 16) | ((c2 * level // 255) << 8) | (c3 * level // 255)
    return tuple(c * level // 255 for c in color)


def lerp(a, b, pos, rng):
    """与固件 lerp(a, b, pos, range) 完全一致, 返回三元组"""
    t = cdiv(pos * 255, rng)

    def ch(x, y):
        return x + cdiv((y - x) * t, 255)

    if isinstance(a, int):
        return ((ch((a >> 16) & 0xff, (b >> 16) & 0xff) << 16) |
                (ch((a >> 8) & 0xff, (b >> 8) & 0xff) << 8) |
                ch(a & 0xff, b & 0xff))
    return (ch(a[0], b[0]), ch(a[1], b[1]), ch(a[2], b[2]))


def sstep(x, lo, hi):
    """与固件 sstep 一致"""
    if x <= lo:
        return 0
    if x >= hi:
        return 255
    t = cdiv((x - lo) * 255, hi - lo)
    return cdiv(t * t * (765 - 2 * t), 65025)


# ---------------------------------------------------------------- 效果 (t 单位: 毫秒)
def fx_ring(t, period=8000):
    """单圈彩虹: 满饱和 + 均匀亮度 (固件默认效果)"""
    tt = t % period
    rot = cdiv(tt * 256, period)
    return [apply_level(rgb32_from_hsv((rot + cdiv(i * 256, N)) & 0xff, 215, 255), LEVEL)
            for i in range(N)]


def fx_aurora(t, period=12000):
    """极光渐变: 三色平滑渐变, 亮度只做轻微呼吸"""
    sh_period = 6000
    ph = cdiv((t % period) * 64, period)
    sh_ph = cdiv((t % sh_period) * 64, sh_period)
    h0 = 134 + cdiv(isin(ph) * 24, 127)
    c0 = rgb32_from_hsv(h0 & 0xff, 225, 255)
    c1 = rgb32_from_hsv((h0 + 62) & 0xff, 215, 255)
    breath = 240 + cdiv(isin(ph + 56) * 15, 127)

    out = []
    for i in range(N):
        ramp = cdiv(255 - icos(cdiv(i * 64, N)), 2)
        col = lerp(c0, c1, ramp, 255)
        sh = 244 + cdiv(isin(cdiv(i * 128, N) - sh_ph) * 11, 127)
        out.append(apply_level(col, cdiv(cdiv(LEVEL * breath, 255) * sh, 255)))
    return out


def fx_comet(t, period=3600):
    """彗星: 亮头 + 二次曲线尾巴"""
    span = N * 256
    tail = 9 * 256
    head = cdiv((t % period) * span, period)
    out = []
    for i in range(N):
        d = (head % span) - i * 256
        if d > span // 2:
            d -= span
        if d < -span // 2:
            d += span
        if d < 0:
            d = -d
        if d >= tail:
            out.append((0, 0, 0))
            continue
        q = cdiv((tail - d) * 255, tail)
        b = cdiv(q * q, 255)
        sat = 25 + cdiv(190 * d, tail)
        hue = 132 + cdiv(50 * d, tail)
        out.append(apply_level(rgb32_from_hsv(hue & 0xff, sat, 255), cdiv(LEVEL * b, 255)))
    return out


def fx_sync(t, period=8000):
    """全灯同步: 28 颗同一个颜色, 整条一起在色轮上走 (亮度恒定)"""
    rot = cdiv((t % period) * 256, period)
    c = apply_level(rgb32_from_hsv(rot & 0xff, 215, 255), LEVEL)
    return [c for _ in range(N)]


def fx_cyber(t, period=10000):
    """霓虹对撞: 青 / 品红两段软边交替"""
    tt = t % period
    spin = cdiv(tt * 256, period)
    ph = cdiv(tt * 64, period)
    breath = 235 + cdiv(isin(3 * ph) * 20, 127)
    cc = rgb32_from_hsv(132, 215, 255)
    cm = rgb32_from_hsv(216, 200, 255)
    out = []
    for i in range(N):
        p = (cdiv(i * 256, N) + spin) & 0xff
        a = cdiv(sstep(p, 5, 31) * (255 - sstep(p, 122, 148)), 255)
        b = cdiv(sstep(p, 133, 158) * (255 - sstep(p, 250, 255)), 255)
        if a + b < 5:
            out.append((0, 0, 0))
            continue
        col = lerp(cc, cm, cdiv(a * 255, a + b), 255)
        out.append(apply_level(col, cdiv(LEVEL * breath, 255)))
    return out


def fx_legacy(t, period=8000):
    """原版彩虹: 相邻灯珠色相差 37"""
    rot = cdiv(t, 1000) * 30
    return [apply_level(rgb32_from_hsv((rot + 37 * i) & 0xff, 208, 255), LEVEL)
            for i in range(N)]


CANDIDATES = [
    ("A", "原版彩虹 (对照)",   fx_legacy,  8000),
    ("B", "单圈彩虹 (新默认)", fx_ring,    8000),
    ("C", "极光渐变",          fx_aurora, 12000),
    ("D", "彗星追逐",          fx_comet,   3600),
    ("E", "整体同步",          fx_sync,    8000),
    ("F", "霓虹对撞",          fx_cyber,  10000),
]

# ---------------------------------------------------------------- 绘制
def load_font(size):
    for p in ("C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/simhei.ttf",
              "C:/Windows/Fonts/arial.ttf"):
        if os.path.exists(p):
            try:
                return ImageFont.truetype(p, size)
            except Exception:
                pass
    return ImageFont.load_default()


def led_positions_frame(w, h, n=N):
    """28 颗灯按周长等分排在一个 w x h 的长方形边框上。
    索引 0 在左上角, 顺时针: 上边 -> 右边 -> 下边 -> 左边 (与实体灯带走线一致)。"""
    per = 2 * (w + h)
    xs, ys = [], []
    for i in range(n):
        s = i / n * per
        if s < w:
            x, y = s, 0.0
        elif s < w + h:
            x, y = w, s - w
        elif s < 2 * w + h:
            x, y = w - (s - w - h), h
        else:
            x, y = 0.0, h - (s - 2 * w - h)
        xs.append(x)
        ys.append(y)
    return xs, ys


def _blend(core, glow, size, glow_gain=0.62):
    """把泛光层和灯芯层叠加到暗背景上 (numpy, 无逐像素 python 循环)"""
    a_core = np.asarray(core, dtype=np.float32)
    a_glow = np.asarray(glow, dtype=np.float32)
    img = np.asarray(Image.new("RGB", size, BG), dtype=np.float32).copy()
    img += a_glow * glow_gain
    img += a_core
    np.clip(img, 0, 255, out=img)
    return Image.fromarray(img.astype(np.uint8))


def render_frame(colors, size=300, dot=None, label=None, font=None):
    """长方形读卡器外框 + 泛光 (9:5), 尽量贴近实机观感"""
    dot = dot if dot is not None else size * 0.050
    glow_r = dot * 1.9

    fw = size * 0.78                    # 外框宽
    fh = fw * LED_ROWS / LED_COLS       # 宽高比 9:5
    ox = (size - fw) / 2
    oy = (size - fh) / 2
    xs, ys = led_positions_frame(fw, fh)
    xs = [ox + x for x in xs]
    ys = [oy + y for y in ys]

    core = Image.new("RGB", (size, size), (0, 0, 0))
    cd = ImageDraw.Draw(core)
    glow = Image.new("RGB", (size, size), (0, 0, 0))
    gd = ImageDraw.Draw(glow)
    for (x, y), c in zip(zip(xs, ys), colors):
        c = tuple(int(v) for v in c)
        if sum(c) == 0:
            continue
        gd.ellipse([x - glow_r, y - glow_r, x + glow_r, y + glow_r], fill=c)
        cd.ellipse([x - dot, y - dot, x + dot, y + dot], fill=c)

    glow = glow.filter(ImageFilter.GaussianBlur(glow_r * 0.5))
    out = _blend(core, glow, (size, size))

    if label:
        ImageDraw.Draw(out).text((10, size - 24), label, font=font or load_font(12),
                                 fill=(150, 158, 172))
    return out


def render_strip(colors, cell_w=14, height=28):
    """直线灯带: 28 颗灯排成一条线, 用来看空间颜色是否连续"""
    W = N * cell_w
    core = Image.new("RGB", (W, height), (0, 0, 0))
    cd = ImageDraw.Draw(core)
    glow = Image.new("RGB", (W, height), (0, 0, 0))
    gd = ImageDraw.Draw(glow)
    r = cell_w * 0.42
    for i, c in enumerate(colors):
        c = tuple(int(v) for v in c)
        if sum(c) == 0:
            continue
        x = i * cell_w + cell_w / 2
        cd.rounded_rectangle([x - r, height / 2 - r, x + r, height / 2 + r],
                             radius=r * 0.5, fill=c)
        gr = cell_w * 0.95
        gd.ellipse([x - gr, height / 2 - gr, x + gr, height / 2 + gr], fill=c)
    glow = glow.filter(ImageFilter.GaussianBlur(cell_w * 0.55))
    return _blend(core, glow, (W, height), glow_gain=0.55)


def render_gif(tag, name, fx, period, fps=12, size=300):
    """一个完整循环的动图 (period 单位毫秒)"""
    frames_n = max(2, int(round(period / 1000.0 * fps)))
    frames = []
    for f in range(frames_n):
        t = int(f * period / frames_n)   # 固件里时间是整数毫秒
        img = render_frame(fx(t, period), size=size,
                           label=f"{tag}. {name}", font=load_font(13))
        frames.append(img.convert("P", palette=Image.ADAPTIVE, colors=64))
    path = f"{OUT}/fx_{tag}.gif"
    frames[0].save(path, save_all=True, append_images=frames[1:],
                   duration=int(1000 / fps), loop=0, optimize=True)
    return path, frames_n


def render_sheet(cols=6, cell=118, dot=5.0):
    """静态对比图: 6 个候选 x 6 个时间点 (长方形外框布局)"""
    pad_l, pad_t = 186, 66
    W = pad_l + cols * cell + 14
    H = pad_t + len(CANDIDATES) * cell + 26
    sheet = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(sheet)
    d.text((16, 16), f"AIC Pico 灯效候选对比   ({N} 颗 WS2812 绕 {LED_COLS}x{LED_ROWS} 长方形)",
           font=load_font(17), fill=(232, 236, 244))
    d.text((16, 42), "每行是一个候选, 每列是同一循环内不同时刻 (静态图看配色, 动图看流动感)",
           font=load_font(12), fill=(122, 130, 144))
    for c in range(cols):
        d.text((pad_l + c * cell + 8, pad_t - 22), f"t={c}s",
               font=load_font(12), fill=(120, 128, 142))

    for r, (tag, name, fx, period) in enumerate(CANDIDATES):
        y = pad_t + r * cell
        d.text((16, y + cell / 2 - 22), f"{tag}. {name}", font=load_font(15),
               fill=(214, 220, 230))
        d.text((16, y + cell / 2 + 1), f"循环 {period / 1000.0:.1f}s", font=load_font(12),
               fill=(110, 118, 132))
        for c in range(cols):
            frame = render_frame(fx(c * 1000, period), size=cell - 8, dot=dot)
            sheet.paste(frame, (pad_l + c * cell + 4, y + 4))
    return sheet


def render_strip_sheet(cols=6, cell_w=14, h=28, gap=5, title=None):
    """直线灯带对比图: 每行一个候选, 行内每小条是同一循环内的一个时刻"""
    pad_l, pad_t = 186, 88
    W = pad_l + N * cell_w + 16
    row_h = cols * (h + gap) + 16
    H = pad_t + len(CANDIDATES) * row_h + 10
    sheet = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(sheet)
    d.text((16, 16), title or f"直线灯带布局对比   ({N} 颗 WS2812, 预览亮度 {LEVEL}/255)",
           font=load_font(17), fill=(232, 236, 244))
    d.text((16, 42), "每行一个候选; 行内自上而下是 t=0..5s 的同一时刻序列",
           font=load_font(12), fill=(122, 130, 144))
    d.text((16, 62), "看相邻灯珠颜色是不是渐变过去, 还是直接跳色",
           font=load_font(12), fill=(122, 130, 144))

    for r, (tag, name, fx, period) in enumerate(CANDIDATES):
        y0 = pad_t + r * row_h
        d.text((16, y0 + row_h / 2 - 26), f"{tag}. {name}", font=load_font(15),
               fill=(214, 220, 230))
        d.text((16, y0 + row_h / 2 - 3), f"循环 {period / 1000.0:.1f}s", font=load_font(12),
               fill=(110, 118, 132))
        for c in range(cols):
            strip = render_strip(fx(c * 1000, period), cell_w=cell_w, height=h)
            sheet.paste(strip, (pad_l, y0 + c * (h + gap) + 4))
            d.text((pad_l + N * cell_w + 4, y0 + c * (h + gap) + 8), f"{c}s",
                   font=load_font(11), fill=(120, 128, 142))
    return sheet


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)

    print("rendering comparison sheet (ring layout) ...", flush=True)
    render_sheet().save(f"{OUT}/candidates_sheet.png")
    print("  -> candidates_sheet.png", flush=True)

    print("rendering strip sheet ...", flush=True)
    render_strip_sheet().save(f"{OUT}/candidates_strip_sheet.png")
    print("  -> candidates_strip_sheet.png", flush=True)

    print("rendering dim sheet at real idle level ...", flush=True)
    LEVEL = 24
    render_strip_sheet(title=f"实际 idle 亮度对比   ({N} 颗 WS2812, 亮度 {LEVEL}/255 = 固件默认)") \
        .save(f"{OUT}/dim_strip_sheet.png")
    print("  -> dim_strip_sheet.png", flush=True)

    LEVEL = 128
    for tag, name, fx, period in CANDIDATES:
        p, n = render_gif(tag, name, fx, period)
        print(f"  -> {p}  ({n} frames, {os.path.getsize(p)//1024} KB)", flush=True)
    print("done")
