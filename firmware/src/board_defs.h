/*
 * AIC Reader Board Definitions
 * WHowe <github.com/whowechina>
 */

#if defined BOARD_AIC_PICO

/* NFC 模块固定为 PN5180 (SPI); 原来的 PN532 (I2C) 路径已整条移除 */
#define SPI_PORT spi0
#define SPI_MISO 16
#define SPI_SCK 18
#define SPI_MOSI 19
#define SPI_RST 27
#define SPI_NSS 17
#define SPI_BUSY 26

#define RGB_PIN 12
#define DEFAULT_RGB_ORDER GRB
/*
 * 实际灯带: 绕读卡器一圈的长方形, 长边 9 颗 / 短边 5 颗, 2*(9+5) = 28 颗。
 * 这个数字决定灯效在灯带上的空间分布 (色相 pitch / 彗星绕圈一圈的长度)。
 * 驱动缓冲仍是 64 颗, 多余的补 0。
 */
#define RGB_LED_NUM 28
#define RGB_LED_COLS 9
#define RGB_LED_ROWS 5
#define LED_DEF { 25, 22, 13, 15 }

/*
 * 本机没有实体键盘, 也没有触摸屏, 所以 KEYPAD_DEF / AIC_TOUCH_EN 已移除。
 * AUTOPIN_KEY_CODES: autopin 自动输入 PIN 时用的 数字 -> HID Keycode 映射
 * (HID Keycode 表见 https://github.com/hathach/tinyusb/blob/master/src/class/hid/hid.h,
 *  这里是小键盘 1..9 0 - .)
 */
#define AUTOPIN_KEY_CODES "\x59\x5a\x5b\x5c\x5d\x5e\x5f\x60\x61\x62\x56\x63"

#else

#endif
