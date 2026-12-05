/*
 * Light (WS2812 + LED) control
 * WHowe <github.com/whowechina>
 *
 */

#include "light.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "hardware/pio.h"
#include "hardware/timer.h"
#include "hardware/pwm.h"
#include "hardware/dma.h"

#include "ws2812.pio.h"

#include "board_defs.h"

static rgb_order_t rgb_order = DEFAULT_RGB_ORDER;

static uint32_t rgb_buf[64];
static uint8_t led_gpio[] = LED_DEF;
#define RGB_NUM (sizeof(rgb_buf) / sizeof(rgb_buf[0]))
#define LED_NUM (sizeof(led_gpio))
static uint16_t led_buf[LED_NUM];
static int rgb_dma;
static dma_channel_config rgb_dma_cfg;

static inline uint32_t rgb32(uint32_t c1, uint32_t c2, uint32_t c3, bool gamma_fix)
{
    if (gamma_fix) {
        c1 = ((c1 + 1) * (c1 + 1) - 1) >> 8;
        c2 = ((c2 + 1) * (c2 + 1) - 1) >> 8;
        c3 = ((c3 + 1) * (c3 + 1) - 1) >> 8;
    }

    return (c1 << 16) | (c2 << 8) | (c3 << 0);
}

/* translate RGB to local RGB channel order */
static inline uint32_t rgb2local(uint32_t color, bool gamma_fix)
{
    uint8_t r = (color >> 16) & 0xff;
    uint8_t g = (color >> 8) & 0xff;
    uint8_t b = color & 0xff;

    switch (rgb_order) {
        case GRB:
            return rgb32(g, r, b, gamma_fix);
        case BRG:
            return rgb32(b, r, g, gamma_fix);
        case RGB:
            return rgb32(r, g, b, gamma_fix);
        case RBG:
            return rgb32(r, b, g, gamma_fix);
        default:
            return rgb32(g, r, b, gamma_fix);
    }
}

/*
 * 只做通道重排, 不做 gamma —— 灯效用这个。
 *
 * 灯效路径原来故意不重排 (为了跟原版彩虹一致), 结果**灯效和游戏下发的颜色
 * 用的不是同一套通道顺序**: 灯带是 GRB 时, 游戏的白偏暖色会显示成偏绿,
 * 而灯效却是对的 —— 看着就像"游戏给的颜色不对劲"。
 */
static inline uint32_t reorder_local(uint32_t color)
{
    return rgb2local(color, false);
}

uint32_t rgb32_from_hsv(uint8_t h, uint8_t s, uint8_t v)
{
    uint32_t region, remainder, p, q, t;

    if (s == 0) {
        return v << 16 | v << 8 | v;
    }

    region = h / 43;
    remainder = (h % 43) * 6;

    p = (v * (255 - s)) >> 8;
    q = (v * (255 - ((s * remainder) >> 8))) >> 8;
    t = (v * (255 - ((s * (255 - remainder)) >> 8))) >> 8;

    switch (region) {
        case 0:
            return v << 16 | t << 8 | p;
        case 1:
            return q << 16 | v << 8 | p;
        case 2:
            return p << 16 | v << 8 | t;
        case 3:
            return p << 16 | q << 8 | v;
        case 4:
            return t << 16 | p << 8 | v;
        default:
            return v << 16 | p << 8 | q;
    }
}

static inline uint32_t apply_level(uint32_t color, uint8_t level)
{
    unsigned c1 = (color >> 16) & 0xff;
    unsigned c2 = (color >> 8) & 0xff;
    unsigned c3 = color & 0xff;

    c1 = c1 * level / 255;
    c2 = c2 * level / 255;
    c3 = c3 * level / 255;

    return c1 << 16 | c2 << 8 | c3;
}

static inline uint16_t apply_gray_level(uint8_t gray, uint8_t level)
{
    return gray * level;
}

static inline uint8_t lerp8b(uint8_t a, uint8_t b, uint8_t t)
{
    return a + (b - a) * t / 255;
}

static uint32_t lerp(uint32_t a, uint32_t b, int pos, int range)
{
    uint8_t t = pos * 255 / range;
    uint32_t c1 = lerp8b((a >> 16) & 0xff, (b >> 16) & 0xff, t);
    uint32_t c2 = lerp8b((a >> 8) & 0xff, (b >> 8) & 0xff, t);
    uint32_t c3 = lerp8b(a & 0xff, b & 0xff, t);
    return c1 << 16 | c2 << 8 | c3;
}

static enum {
    MODE_FADE,
    MODE_FX,
} light_mode = MODE_FX;

/*
 * 外部控灯标志: 一旦收到过 HID 灯色指令 (spice2x / SpiceTools 之类), 就认为
 * "灯由外部软件管", 不再自动播放待机灯效。
 *
 * 原来判断"外部在控灯"只有一个 2 秒的窗口, 于是每 2 秒就会: 白灯 -> 待机灯效
 * -> 白灯 … 看着就是两边抢着闪。想强制看灯效用 "light effect <名字>"。
 */
static bool external_light;

void light_external_set(bool on)
{
    external_light = on;
}

bool light_external_active(void)
{
    return external_light;
}

/*
 * 固定颜色模式: 忽略游戏 / HID 工具下发的颜色, 灯一直显示 hold_color。
 * 用来压住"游戏自己在那闪读卡器灯"的情况。
 * 打开时立刻切到固定颜色 (= 进入 MODE_FADE), 待机灯效也就停了。
 */
static bool hold_on;
static uint32_t hold_color = 0xffffff;

void light_hold_set(bool on)
{
    hold_on = on;
    if (on) {
        light_fade(hold_color, 0);
    }
}

bool light_hold_active(void)
{
    return hold_on;
}

void light_hold_color_set(uint32_t color)
{
    hold_color = color & 0xffffff;
    if (hold_on) {
        light_fade(hold_color, 0);
    }
}

uint32_t light_hold_color(void)
{
    return hold_color;
}

static struct {
    int repeat;
    int step_num;
    int curr_step;
    uint32_t color;
    int elapsed;
    struct {
        uint32_t from;
        uint32_t to;
        int duration;
    } steps[32];
} fading;

void light_fade_n(int repeat, int count, ...)
{
    va_list args;
    va_start(args, count);

    for (int i = 0; i < count; i++) {
        fading.steps[i].from = i == 0 ? fading.color : fading.steps[i - 1].to;
        fading.steps[i].to = rgb2local(va_arg(args, uint32_t), true);
        fading.steps[i].duration = va_arg(args, int);
    }

    va_end(args);

    fading.repeat = repeat;
    fading.step_num = count;
    fading.curr_step = 0;
    fading.elapsed = 0;

    light_mode = MODE_FADE;
}

void light_fade(uint32_t color, uint32_t fading_ms)
{
    light_fade_n(1, 1, color, fading_ms);
}

static uint32_t htoi(const char *s)
{
    uint32_t result = 0;

    for (; *s != '\0'; s++) {
        char c = *s;
        result <<= 4;
        if ((c >= '0') && (c <= '9')) {
            result |= c - '0';
        } else if ((c >= 'A') && (c <= 'F')) {
            result |= c - 'A' + 10;
        } else if ((c >= 'a') && (c <= 'f')) {
            result |= c - 'a' + 10;
        } else {
            break;
        }
    }

    return result;
}

static int parse_integers(const char *str, int32_t *output)
{
    static char patt[256];
    strncpy(patt, str, sizeof(patt) - 1);
    patt[sizeof(patt) - 1] = '\0';

    int count = 0;
    for (char *token = strtok(patt, ", "); token; token = strtok(NULL, ", ")) {
        if (token[0] == '#') {
            output[count] = htoi(token + 1);
        } else {
            output[count] = atoi(token);
        }
        count++;
    }

    return count;
}

void light_fade_s(const char *pattern)
{
    static int32_t param[100];

    if (!pattern) {
        return;
    }

    int param_num = parse_integers(pattern, param);

    if ((param_num < 3) || (param_num % 2 != 1)) {
        return;
    }

    fading.repeat = param[0];
    fading.step_num = (param_num - 1) / 2;
    for (int i = 0; i < fading.step_num; i++) {
        fading.steps[i].from = i == 0 ? fading.color : fading.steps[i - 1].to;
        fading.steps[i].to = rgb2local(param[i * 2 + 1], true);
        fading.steps[i].duration = param[i * 2 + 2];
    }
    fading.curr_step = 0;
    fading.elapsed = 0;

    light_mode = MODE_FADE;
}

static void fade_control(uint32_t delta_ms)
{
    if (fading.repeat == 0) {
        return;
    }

    fading.elapsed += delta_ms;
    if (fading.elapsed > fading.steps[fading.curr_step].duration) {
        fading.elapsed = 0;
        fading.color = fading.steps[fading.curr_step].to;
        fading.curr_step++;
        if (fading.curr_step == fading.step_num) {
            fading.curr_step = 0;
            fading.steps[0].from = fading.color;
            if (fading.repeat > 0) {
                fading.repeat--;
            }
        }
        return;
    }

    uint32_t color = lerp(fading.steps[fading.curr_step].from,
                          fading.steps[fading.curr_step].to,
                          fading.elapsed,
                          fading.steps[fading.curr_step].duration);

    fading.color = color;
}

static void fade_render()
{
    uint32_t color = apply_level(fading.color, aic_cfg->light.level_active);

    if (aic_cfg->light.rgb_en) {
        for (int i = 0; i < RGB_NUM; i++) {
            rgb_buf[i] = color << 8;
        }
    } else {
        memset(rgb_buf, 0, sizeof(rgb_buf));
    }

    /*
     * 单色/白灯的亮度: 用真正的亮度公式算。
     *
     * 原版是 `(color >> 16) | (color >> 8) | color` —— 那是把 24 位颜色的三个
     * 字节错位或在一起, 得到的是垃圾值 (例如红色 0xFF0000 -> 0xFFFF00), 再传给
     * 只吃 uint8_t 的 apply_gray_level() 就被截断 (-> 0x00), 于是白灯要么全灭
     * 要么乱跳。这里改用 Rec.601 亮度。
     */
    uint8_t r = (fading.color >> 16) & 0xff;
    uint8_t g = (fading.color >> 8) & 0xff;
    uint8_t b = fading.color & 0xff;
    uint8_t luma = (uint8_t)(((unsigned)r * 77 + (unsigned)g * 151 + (unsigned)b * 28) >> 8);
    uint16_t gray = apply_gray_level(luma, aic_cfg->light.level_active);
    if (aic_cfg->light.led) {
        for (int i = 0; i < LED_NUM; i++) {
            led_buf[i] = gray;
        }
    } else {
        memset(led_buf, 0, sizeof(led_buf));
    }
}

static void fade_update(uint32_t delta_ms)
{
    if (light_mode != MODE_FADE) {
        fading.color = 0x000000;
        fading.repeat = 0;
        return;
    }

    fade_control(delta_ms);
    fade_render();
}

static int fast_sqrt(int x)
{
    int left = 0;
    int right = x;
    int result = 0;

    while (left <= right) {
        int mid = left + (right - left) / 2;
        int64_t sq = (int64_t)mid * mid;

        if (sq <= x) {
            result = mid;
            left = mid + 1;
        } else {
            right = mid - 1;
        }
    }

    return result;
}

/*
 * ============================ 灯效引擎 ============================
 * 所有效果都保证空间连续: 相邻灯珠色差只有几度, 颜色是过渡过去的。
 * (原版那条彩虹相邻灯珠色相差 52 度、28 颗灯排了 4 圈色轮, 颜色是跳的;
 *  那条效果和它的代码都已经删除。)
 */

#ifndef RGB_LED_NUM
#define RGB_LED_NUM 64
#endif

#define FX_LED_NUM RGB_LED_NUM

#if FX_LED_NUM > 64
#error "RGB_LED_NUM must not exceed the rgb_buf size (64)"
#endif

/* 64 点正弦表, 值域 -127..127, 省掉 M0+ 上没有的浮点运算 */
static const int8_t sin_tab[64] = {
       0,   12,   25,   37,   49,   60,   71,   81,
      90,   98,  106,  112,  117,  122,  125,  126,
     127,  126,  125,  122,  117,  112,  106,   98,
      90,   81,   71,   60,   49,   37,   25,   12,
       0,  -12,  -25,  -37,  -49,  -60,  -71,  -81,
     -90,  -98, -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106,  -98,
     -90,  -81,  -71,  -60,  -49,  -37,  -25,  -12,
};

static inline int isin(int idx)
{
    return sin_tab[idx & 63];
}

static inline int icos(int idx)
{
    return sin_tab[(idx + 16) & 63];
}

/* 平滑阶跃: x 在 lo..hi 之间时返回 0..255 的平滑过渡 */
static int sstep(int x, int lo, int hi)
{
    if (x <= lo) {
        return 0;
    }
    if (x >= hi) {
        return 255;
    }
    int t = (x - lo) * 255 / (hi - lo);
    return t * t * (765 - 2 * t) / 65025;
}

/* A. 极光渐变: 青蓝 <-> 紫罗兰 <-> 品红 三色平滑渐变, 亮度基本恒定 */
static void fx_aurora(uint32_t t, int level, uint32_t *px)
{
    const uint32_t period = 12000;
    const uint32_t sh_period = 6000;  /* 光泽波纹的周期 */
    uint32_t ph = (t % period) * 64 / period;
    uint32_t sh_ph = (t % sh_period) * 64 / sh_period;

    int h0 = 134 + isin(ph) * 24 / 127;              /* 主色调缓慢漂移 */
    uint32_t c0 = rgb32_from_hsv(h0 & 0xff, 225, 255);
    uint32_t c1 = rgb32_from_hsv((h0 + 62) & 0xff, 215, 255);
    uint32_t breath = 240 + isin(ph + 56) * 15 / 127; /* 只做 0.94..1.0 的轻微呼吸 */

    for (int i = 0; i < FX_LED_NUM; i++) {
        /* 沿灯带一个完整的余弦来回, 首尾自然衔接 */
        int ramp = (255 - icos(i * 64 / FX_LED_NUM)) / 2;
        uint32_t col = lerp(c0, c1, ramp, 255);
        int sh = 244 + isin((int)(i * 128 / FX_LED_NUM) - (int)sh_ph) * 11 / 127;

        px[i] = apply_level(col, level * breath / 255 * sh / 255);
    }
}

/* B. 单圈彩虹: 整条灯带刚好走完一个色轮, 满饱和度, 亮度均匀地旋转 */
static void fx_ring(uint32_t t, int level, uint32_t *px)
{
    const uint32_t period = 8000;
    uint32_t tt = t % period;
    uint32_t rot = (uint32_t)((uint64_t)tt * 256 / period);

    for (int i = 0; i < FX_LED_NUM; i++) {
        uint32_t hue = rot + (uint32_t)i * 256 / FX_LED_NUM;
        px[i] = apply_level(rgb32_from_hsv(hue & 0xff, 215, 255), level);
    }
}

/* C. 彗星: 青白色亮头 + 渐变为紫的尾巴, 绕圈追逐 */
static void fx_comet(uint32_t t, int level, uint32_t *px)
{
    const uint32_t period = 3600;
    const int span = FX_LED_NUM * 256;   /* 一整圈, 单位 1/256 颗灯 */
    const int tail = 9 * 256;            /* 尾巴长度 */
    uint32_t head = (uint32_t)((uint64_t)(t % period) * span / period);

    for (int i = 0; i < FX_LED_NUM; i++) {
        int d = (int)(head % span) - i * 256;
        if (d > span / 2) {
            d -= span;
        }
        if (d < -span / 2) {
            d += span;
        }
        if (d < 0) {
            d = -d;
        }
        if (d >= tail) {
            px[i] = 0;
            continue;
        }
        int q = (tail - d) * 255 / tail;       /* 尾部亮度 0..255 */
        int b = q * q / 255;
        int sat = 25 + 190 * d / tail;         /* 头部接近白色 */
        int hue = 132 + 50 * d / tail;         /* 尾部偏紫 */
        px[i] = apply_level(rgb32_from_hsv(hue & 0xff, sat, 255), level * b / 255);
    }
}

/* D. 全灯同步: 28 颗同一个颜色, 整条灯带一起在色轮上走 (亮度恒定, 只有色相在动) */
static void fx_sync(uint32_t t, int level, uint32_t *px)
{
    const uint32_t period = 8000;                  /* 8 秒走完一圈色轮 */
    uint32_t rot = (t % period) * 256 / period;
    uint32_t c = apply_level(rgb32_from_hsv(rot & 0xff, 215, 255), level);

    for (int i = 0; i < FX_LED_NUM; i++) {
        px[i] = c;
    }
}

/* E. 霓虹对撞: 青 / 品红两段软边交替旋转 */
static void fx_cyber(uint32_t t, int level, uint32_t *px)
{
    const uint32_t period = 10000;
    uint32_t tt = t % period;
    uint32_t spin = (uint32_t)((uint64_t)tt * 256 / period);
    uint32_t ph = tt * 64 / period;
    int breath = 235 + isin(3 * ph) * 20 / 127;
    uint32_t cc = rgb32_from_hsv(132, 215, 255);   /* 青 */
    uint32_t cm = rgb32_from_hsv(216, 200, 255);   /* 品红 */

    for (int i = 0; i < FX_LED_NUM; i++) {
        int p = (int)((uint32_t)i * 256 / FX_LED_NUM + spin) & 0xff;
        int a = sstep(p, 5, 31) * (255 - sstep(p, 122, 148)) / 255;
        int b = sstep(p, 133, 158) * (255 - sstep(p, 250, 255)) / 255;

        if (a + b < 5) {
            px[i] = 0;
            continue;
        }
        uint32_t col = lerp(cc, cm, a * 255 / (a + b), 255);
        px[i] = apply_level(col, level * breath / 255);
    }
}

static const struct {
    const char *name;
    void (*render)(uint32_t t, int level, uint32_t *px);
} fx_table[LIGHT_FX_NUM] = {
    { "ring",    fx_ring },
    { "aurora",  fx_aurora },
    { "comet",   fx_comet },
    { "sync",    fx_sync },
    { "cyber",   fx_cyber },
};

static struct {
    int id;
    struct {
        int current;
        int from;
        int to;
    } speed;
    struct {
        int current;
        int from;
        int to;
    } level;
    int smooth_ms;
    int elapsed;
    uint32_t time_ms;
} fx = { LIGHT_FX_RING, { 100, 100, 100 }, { 0, 0, 0 }, 0, 0, 0 };

const char *light_fx_name(int fx_id)
{
    if (fx_id == LIGHT_FX_OFF) {
        return "off";
    }
    if ((fx_id < 0) || (fx_id >= LIGHT_FX_NUM)) {
        return "unknown";
    }
    return fx_table[fx_id].name;
}

/* 当前渲染路径 (诊断用, display 会打印) */
const char *light_mode_name(void)
{
    switch (light_mode) {
        case MODE_FADE: return "fade";
        default: return "fx";
    }
}

/* 速度存在配置的保留字节里, 以 4% 为步长 (字节 0 表示未设置) */
int light_fx_speed(void)
{
    if (AIC_CFG_LIGHT_SPEED == 0) {
        return LIGHT_FX_SPEED_DEFAULT;
    }
    return AIC_CFG_LIGHT_SPEED * 4;
}

void light_fx_speed_set(int percent)
{
    if (percent < LIGHT_FX_SPEED_MIN) {
        percent = LIGHT_FX_SPEED_MIN;
    }
    if (percent > LIGHT_FX_SPEED_MAX) {
        percent = LIGHT_FX_SPEED_MAX;
    }
    AIC_CFG_LIGHT_SPEED = (uint8_t)(percent / 4);
}

void light_fx(int fx_id, int speed, uint8_t level, uint32_t smooth_ms)
{
    if (fx_id == LIGHT_FX_OFF) {
        /* 用户不要待机灯效: 正在跑就停掉, 之后灯只看外部下发的颜色 */
        light_fx_stop(0);
        return;
    }

    if ((fx_id < 0) || (fx_id >= LIGHT_FX_NUM)) {
        fx_id = LIGHT_FX_RING;
    }
    fx.id = fx_id;

    if (speed < 0) {
        speed = 0;
    }

    if (smooth_ms != 0) {
        fx.speed.from = fx.speed.current;
        fx.speed.to = speed;
        fx.level.from = fx.level.current;
        fx.level.to = level;
        fx.smooth_ms = smooth_ms;
        fx.elapsed = 0;
    } else {
        fx.speed.current = speed;
        fx.level.current = level;
        fx.smooth_ms = 0;
        fx.elapsed = 0;
    }

    light_mode = MODE_FX;
}

/*
 * 停止待机灯效, 并把灯立刻交给外部 (游戏/HID 工具)。
 * color 是要马上显示的颜色 —— 外部还没下发过颜色时传 0 (灭), 等它下发。
 */
void light_fx_stop(uint32_t color)
{
    if (light_mode == MODE_FX) {
        light_fade(color, 0);
    }
}

static void fx_control(uint32_t delta_ms)
{
    if ((fx.smooth_ms == 0) || (fx.elapsed == fx.smooth_ms)) {
        return;
    }

    fx.elapsed += delta_ms;
    if (fx.elapsed > fx.smooth_ms) {
        fx.elapsed = fx.smooth_ms;
    }

    int range = fx.speed.to - fx.speed.from;
    int progress = fast_sqrt(fx.elapsed * 10000 / fx.smooth_ms);
    fx.speed.current = fx.speed.from + range * progress / 100;

    range = fx.level.to - fx.level.from;
    progress = fx.elapsed * 100 / fx.smooth_ms;
    fx.level.current = fx.level.from + range * progress / 100;
}

static void fx_draw(int fx_id, uint32_t t, int level)
{
    static uint64_t last = 0;
    uint64_t now = time_us_64();
    if (now - last < 16000) { /* 不高于 60Hz */
        return;
    }
    last = now;

    uint32_t px[FX_LED_NUM];
    fx_table[fx_id].render(t, level, px);

    if (aic_cfg->light.rgb_en) {
        /*
         * 按配置的通道顺序发字节 —— 和 light_fade() (游戏下发的颜色) 走同一套。
         * 两条路径必须用同一个顺序, 否则灯效和游戏颜色会有一个是错位的。
         */
        for (int i = 0; i < FX_LED_NUM; i++) {
            rgb_buf[i] = reorder_local(px[i]) << 8;
        }
        for (int i = FX_LED_NUM; i < (int)RGB_NUM; i++) {
            rgb_buf[i] = 0;
        }
    } else {
        memset(rgb_buf, 0, sizeof(rgb_buf));
    }

    if (aic_cfg->light.led) {
        /*
         * 单色/白灯: **常亮**, 只跟着 idle/active 亮度走, 不跟着灯效变。
         *
         * 之前这里拿灯带颜色"取平均"当亮度 (而且用的是和 fade_render 一样的
         * 错位或运算, 数值本身就是垃圾), 结果白灯会随着灯效忽明忽暗、颜色也
         * 跟着跳 —— 看上去就是"白灯自己在闪, 还和灯带抢"。
         */
        uint16_t white = (uint16_t)((unsigned)level * 257);   /* 0..255 -> 0..65535 */
        for (int i = 0; i < (int)LED_NUM; i++) {
            led_buf[i] = white;
        }
    } else {
        memset(led_buf, 0, sizeof(led_buf));
    }
}

static void fx_update(uint32_t delta_ms)
{
    if (light_mode != MODE_FX) {
        fx.smooth_ms = 0;
        fx.speed.current = fx.speed.to;
        fx.level.current = fx.level.to;
        return;
    }

    fx_control(delta_ms);

    if (fx.speed.current > 0) {
        fx.time_ms += delta_ms * fx.speed.current / 100;
    }

    fx_draw(fx.id, fx.time_ms, fx.level.current);
}

static void drive_led()
{
    dma_channel_configure(rgb_dma, &rgb_dma_cfg,
                          &pio0_hw->txf[0],
                          rgb_buf,
                          RGB_NUM,
                          true);

    for (int i = 0; i < LED_NUM; i++) {
        pwm_set_gpio_level(led_gpio[i], led_buf[i]);
    }
}

void light_init()
{
    uint pio0_offset = pio_add_program(pio0, &ws2812_program);

    /*
     * WS2812 数据线用较大驱动能力, 边沿更干净, 长灯带(28 颗)更不容易出错。
     * (原版这里先设 2mA, 然后在下面的 LED 循环里误把 RGB_PIN 又设成 12mA ——
     *  实际生效的是 12mA, 但那是写错引脚的意外结果。现在写明确。)
     */
    gpio_set_drive_strength(RGB_PIN, GPIO_DRIVE_STRENGTH_12MA);
    ws2812_program_init(pio0, 0, pio0_offset, RGB_PIN, 800000, false);

    for (int i = 0; i < LED_NUM; i++) {
        gpio_init(led_gpio[i]);
        gpio_set_dir(led_gpio[i], GPIO_OUT);
        gpio_set_drive_strength(led_gpio[i], GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_function(led_gpio[i], GPIO_FUNC_PWM);

        int slice = pwm_gpio_to_slice_num(led_gpio[i]);

        pwm_config cfg = pwm_get_default_config();
        pwm_config_set_clkdiv(&cfg, 4.f);
        pwm_init(slice, &cfg, true);
    }

    rgb_dma = dma_claim_unused_channel(true);
    rgb_dma_cfg = dma_channel_get_default_config(rgb_dma);
    channel_config_set_transfer_data_size(&rgb_dma_cfg, DMA_SIZE_32);
    channel_config_set_read_increment(&rgb_dma_cfg, true);
    channel_config_set_dreq(&rgb_dma_cfg, DREQ_PIO0_TX0);

    /* 灯效选择存在配置的保留字节里, 越界时回落到默认效果 (0xff = 不要灯效) */
    if ((AIC_CFG_LIGHT_FX >= LIGHT_FX_NUM) && (AIC_CFG_LIGHT_FX != LIGHT_FX_OFF)) {
        AIC_CFG_LIGHT_FX = LIGHT_FX_RING;
    }
    if (AIC_CFG_LIGHT_SPEED > LIGHT_FX_SPEED_MAX / 4) {
        AIC_CFG_LIGHT_SPEED = 0;  /* 越界当作未设置 */
    }
    fx.id = AIC_CFG_LIGHT_FX;

}

void light_set_rgb_order(rgb_order_t order)
{
    rgb_order = order;
}

const char *light_get_rgb_order_string(rgb_order_t order)
{
    switch (order) {
        case GRB: return "GRB";
        case BRG: return "BRG";
        case RGB: return "RGB";
        case RBG: return "RBG";
        default: return "Unknown";
    }
}

void light_update()
{
    static uint64_t last_time = 0;
    uint64_t now = time_us_64();
    if (now - last_time < 4000) { // no faster than 250Hz
        return;
    }
    uint32_t delta_ms = (now - last_time) / 1000;
    last_time = now;

    fade_update(delta_ms);
    fx_update(delta_ms);

    drive_led();
}
