// 对拍: 网页预览的 JS 灯效算法 vs 固件算法 (由 Python 侧按 light.c 导出)
// 用法: node check_fx_math.js
const fs = require('fs');
const path = require('path');

const HTML = path.resolve(__dirname, '../../Configurator/index.html');
const REF = path.join(__dirname, 'fx_reference.json');

// ---- 1. 抽出网页里第二个 <script> (灯效预览那段) ----
const html = fs.readFileSync(HTML, 'utf8');
const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m => m[1]);
if (scripts.length < 2) throw new Error('找不到预览脚本');
const code = scripts[scripts.length - 1];

// ---- 2. 语法检查 ----
new Function(code);
console.log('语法检查: OK');

// ---- 3. 造一个最小 DOM 让脚本能跑起来 ----
const noopCtx = new Proxy({}, {
    get: (t, k) => {
        if (k === 'createRadialGradient') return () => ({ addColorStop() {} });
        if (k === 'canvas') return { width: 360, height: 360 };
        return () => {};
    },
    set: () => true,
});
const canvas = { width: 360, height: 360, getContext: () => noopCtx };
global.document = { getElementById: (id) => (id === 'fxPreview' ? canvas : null) };
global.window = {};
let rafCount = 0;                          // 让动画回调真的跑几帧, 顺便验证绘制路径
let drawError = null;
global.requestAnimationFrame = (cb) => {
    if (rafCount++ < 6) {
        try { cb(rafCount * 16); } catch (e) { drawError = e; }
    }
    return 0;
};

eval(code);
if (drawError) {
    console.log('绘制路径报错:', drawError.message);
    process.exit(1);
}
console.log(`绘制路径: OK (试跑了 ${rafCount} 帧)`);
const FX = global.window.aicFxMath;
if (!FX) throw new Error('脚本没有导出 aicFxMath');
console.log('已加载的效果:', Object.keys(FX).join(', '));

// ---- 4. 与 Python 按固件导出的参考值逐像素对拍 ----
const ref = JSON.parse(fs.readFileSync(REF, 'utf8'));
const LEVEL = ref.level;
let worst = 0, worstAt = '', checks = 0;
const failures = [];

for (const [jsName, frames] of Object.entries(ref)) {
    if (jsName === 'level') continue;
    const fn = FX[jsName];
    if (!fn) { failures.push(`网页缺少效果 ${jsName}`); continue; }
    for (const [tStr, expected] of Object.entries(frames)) {
        const t = parseInt(tStr, 10);
        const got = fn(t, LEVEL);
        for (let i = 0; i < expected.length; i++) {
            for (let ch = 0; ch < 3; ch++) {
                const d = Math.abs(got[i][ch] - expected[i][ch]);
                checks++;
                if (d > worst) { worst = d; worstAt = `${jsName} t=${t} led=${i} ch=${ch}`; }
                if (d > 1) {
                    failures.push(`${jsName} t=${t} led=${i}: 网页 ${JSON.stringify(got[i])} vs 固件 ${JSON.stringify(expected[i])}`);
                }
            }
        }
    }
}

console.log(`\n对拍通道数: ${checks}`);
console.log(`最大偏差: ${worst}  (${worstAt})`);
if (failures.length) {
    console.log(`\n不一致 ${failures.length} 处 (只显示前 8 条):`);
    failures.slice(0, 8).forEach(f => console.log('  ' + f));
    process.exit(1);
} else {
    console.log('结论: 网页预览与固件算法完全一致 (偏差 <= 1/255)');
}
