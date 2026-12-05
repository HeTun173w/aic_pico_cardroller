/*
 * Controller Config
 * WHowe <github.com/whowechina>
 */

#ifndef CONFIG_H
#define CONFIG_H

#include <stdint.h>
#include <stdbool.h>

#include <mode.h>

typedef struct __attribute__((packed)) {
    struct {
        uint8_t level_idle;
        uint8_t level_active;
        uint8_t rgb_en:1;
        uint8_t rgb_order:3;
        uint8_t rgb_reserved:4;
        bool led;
    } light;
    struct {
        bool virtual_aic;
        uint8_t mode;
    } reader;
    struct {
        uint8_t backlight;
        uint8_t orientation; // 0: auto, 1: up, 2: down
    } lcd;                   /* 已弃用: 本机没有屏幕, 保留字段是为了不改变配置在 flash 里的布局 */
    struct {
        uint8_t reserved[4];
    } tweak;
    uint8_t padding[3];
    struct {
        struct {
            uint8_t uidlen;
            uint8_t swipe : 1;
            uint8_t delay : 7;
            uint8_t uid[8];
            char pin[16];
        } entries[4];
        bool enabled;
        uint8_t reserved[3];
    } autopin;
    uint32_t reserved;
} aic_cfg_t;

typedef volatile struct {
    bool debug;
    reader_mode_t mode;
} aic_runtime_t;

extern aic_cfg_t *aic_cfg;
extern aic_runtime_t aic_runtime;

/* 保留字节的用途:
 *   tweak.reserved[0] = 灯效编号 (见 light.h 的 light_fx_t)
 *   tweak.reserved[1] = 灯效速度 / 4, 0 表示未设置(用默认 200%)
 *   tweak.reserved[2] = PN5180 SPI 时序 NSS 拉低等待 / 100us, 0 = 用默认 2000us
 *   tweak.reserved[3] = PN5180 SPI 时序 NSS 拉高等待 / 100us, 0 = 用默认 3000us
 */
#define AIC_CFG_LIGHT_FX (aic_cfg->tweak.reserved[0])
#define AIC_CFG_LIGHT_SPEED (aic_cfg->tweak.reserved[1])
#define AIC_CFG_NFC_SPI_LOW (aic_cfg->tweak.reserved[2])
#define AIC_CFG_NFC_SPI_HIGH (aic_cfg->tweak.reserved[3])

/* 结构体末尾的 32 位保留字段:
 *   bit 0..15  = "等卡响应超时"(毫秒), 0 = 用默认值
 *   bit 16     = 固定颜色模式 (忽略游戏/HID 下发的颜色)
 *   bit 17..19 = (未用)
 * 固定颜色本身存在 autopin.reserved[3] (3 字节 = RRGGBB)
 */
#define AIC_CFG_NFC_RX_TIMEOUT ((int)(aic_cfg->reserved & 0xffff))
#define AIC_CFG_NFC_RX_TIMEOUT_SET(v) \
    (aic_cfg->reserved = (aic_cfg->reserved & 0xffff0000u) | ((uint32_t)(v) & 0xffffu))

#define AIC_CFG_LIGHT_HOLD ((aic_cfg->reserved >> 16) & 1)
#define AIC_CFG_LIGHT_HOLD_SET(v) \
    (aic_cfg->reserved = (aic_cfg->reserved & ~(1u << 16)) | (((v) ? 1u : 0u) << 16))

#define AIC_CFG_LIGHT_HOLD_COLOR \
    (((uint32_t)aic_cfg->autopin.reserved[0] << 16) | \
     ((uint32_t)aic_cfg->autopin.reserved[1] << 8) | \
     ((uint32_t)aic_cfg->autopin.reserved[2]))
#define AIC_CFG_LIGHT_HOLD_COLOR_SET(c)                        \
    do {                                                       \
        uint32_t _c = (c);                                     \
        aic_cfg->autopin.reserved[0] = (_c >> 16) & 0xff;      \
        aic_cfg->autopin.reserved[1] = (_c >> 8) & 0xff;       \
        aic_cfg->autopin.reserved[2] = _c & 0xff;              \
    } while (0)

void config_init();
void config_changed(); // Notify the config has changed
void config_factory_reset(); // Reset the config to factory default

#endif
