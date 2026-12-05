# -*- coding: utf-8 -*-
"""
重新生成网页预览的对拍基准 fx_reference.json。

基准值按 render_previews.py 里那一套 (也就是 light.c 的逐位移植) 算出来,
check_fx_math.js 会拿网页里的 JS 实现逐像素比对。

效果列表必须和固件 light_fx_t 一致: ring / aurora / comet / sync / cyber
(legacy 已从固件删除, 基准里也不再包含)
"""
import io
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import render_previews as R

# 与之前一致的时间采样点
TIMES = [0, 777, 1500, 3000, 4321, 6000, 8000, 9500, 12000, 17777]

EFFECTS = [
    ("ring", R.fx_ring),
    ("aurora", R.fx_aurora),
    ("comet", R.fx_comet),
    ("sync", R.fx_sync),
    ("cyber", R.fx_cyber),
]

# 用满亮度做对拍: 数值大, 取整/缩放上的差异更容易暴露出来
R.LEVEL = 255

ref = {"level": R.LEVEL}
for name, fn in EFFECTS:
    frames = {}
    for t in TIMES:
        frames[str(t)] = [list(px) for px in fn(t)]
    ref[name] = frames

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fx_reference.json")
with io.open(out, "w", encoding="utf-8") as f:
    json.dump(ref, f, separators=(",", ":"))

print("written", out)
print("effects:", ", ".join(n for n, _ in EFFECTS))
print("frames per effect:", len(TIMES), "| leds:", R.N, "| level:", R.LEVEL)
