/*
 * RGB LED (WS2812) Strip control
 * WHowe <github.com/whowechina>
 */

#ifndef RGB_H
#define RGB_H

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>

#include "config.h"

typedef enum {
    GRB = 0,
    BRG = 1,
    RGB = 2,
    RBG = 3,
} rgb_order_t;

void light_init();
void light_update();
void light_set_rgb_order(rgb_order_t order);
const char *light_get_rgb_order_string(rgb_order_t order);

uint32_t rgb32_from_hsv(uint8_t h, uint8_t s, uint8_t v);

void light_fade(uint32_t color, uint32_t fading_ms);
void light_fade_n(int repeat, int count, ...);
void light_fade_s(const char *pattern);

/*
 * 外部控灯: 收到 HID 灯色指令后置位, 待机灯效就不再自动播放 —— 否则会和
 * 外部下发的颜色"抢着闪"。用户在命令行/网页上显式选灯效时清掉它。
 */
void light_external_set(bool on);
bool light_external_active(void);

/* 停止待机灯效, 把灯立刻交给外部 (color = 要马上显示的颜色, 0 = 灭) */
void light_fx_stop(uint32_t color);

/*
 * 固定颜色模式 ("light hold on"): 忽略游戏 / HID 工具下发的颜色, 灯一直显示
 * 一个固定颜色 (默认白)。用来压住"游戏自己在那闪读卡器灯"的情况。
 */
void light_hold_set(bool on);
bool light_hold_active(void);
void light_hold_color_set(uint32_t color);
uint32_t light_hold_color(void);

/*
 * 灯带灯效
 */
typedef enum {
    LIGHT_FX_RING = 0,     /* 单圈彩虹: 整条灯带一个完整色轮, 满饱和, 均匀亮度 (默认) */
    LIGHT_FX_AURORA,       /* 极光渐变: 青蓝 <-> 紫罗兰 双色流动 */
    LIGHT_FX_COMET,        /* 彗星: 亮头带尾巴绕圈追逐 */
    LIGHT_FX_SYNC,         /* 全灯同步: 28 颗同一个颜色, 整条一起走色轮 (原星点的位置) */
    LIGHT_FX_CYBER,        /* 霓虹对撞: 青 / 品红两段交替旋转 */
    LIGHT_FX_NUM,
} light_fx_t;

const char *light_fx_name(int fx_id);

/* 当前在用哪条渲染路径 (诊断用): "fade" = 外部下发颜色, "fx" = 待机灯效, "rainbow" = 原版 */
const char *light_mode_name(void);

/*
 * "light effect off": 完全不播待机灯效, 灯只显示游戏/工具下发的颜色。
 * 用这个就不用担心灯效和外部控灯抢了。
 */
#define LIGHT_FX_OFF 0xff

/* 灯效流动速度, 单位百分比 (100 = 基准速度), 存放在配置里, 掉电保持 */
#define LIGHT_FX_SPEED_MIN 25
#define LIGHT_FX_SPEED_MAX 1000
#define LIGHT_FX_SPEED_DEFAULT 200
int light_fx_speed(void);
void light_fx_speed_set(int percent);

/* speed: 百分比, 100 = 基准速度; level: 0..255; smooth_ms: 0 = 立即切换 */
void light_fx(int fx_id, int speed, uint8_t level, uint32_t smooth_ms);

#endif
