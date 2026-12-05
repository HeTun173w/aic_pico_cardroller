/*
 * Controller Main
 * WHowe <github.com/whowechina>
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>

#include "pico/stdio.h"
#include "pico/stdlib.h"
#include "bsp/board.h"
#include "pico/multicore.h"
#include "pico/bootrom.h"

#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/clocks.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"

#include "board_defs.h"

#include "tusb.h"
#include "usb_descriptors.h"

#include <nfc.h>
#include <mode.h>
#include <aime.h>
#include <bana.h>

#include "save.h"
#include "config.h"
#include "cli.h"
#include "commands.h"
#include "cardio.h"
#include "light.h"
#include "cli_hid.h"
#include "aime_hid.h"

#define DEBUG(...) if (aic_runtime.debug) printf(__VA_ARGS__)

struct __attribute__((packed)) {
    uint8_t modifier;
    uint8_t keymap[15];
} hid_nkro;

static inline void set_nkro_bit(uint8_t code)
{
    int byte = code / 8;
    if (byte < sizeof(hid_nkro.keymap)) {
        int bit = code % 8;
        hid_nkro.keymap[byte] |= (1 << (bit));
    }
}

/*
 * 键盘 HID 只用于 autopin: 认到预设的卡之后自动"敲"一串数字键。
 * 机器上没有实体键盘, 所以不再上报任何物理按键。
 */
void report_hid_key()
{
    if (!tud_hid_ready()) {
        return;
    }

    memset(&hid_nkro, 0, sizeof(hid_nkro));

    if (cardio_autopin_rolling()) {
        int auto_pin_key = cardio_get_pin_key();
        if (auto_pin_key > 0) {
            set_nkro_bit(auto_pin_key);
        }
    }

    tud_hid_n_report(1, 0, &hid_nkro, sizeof(hid_nkro));
}

void report_usb_hid()
{
    cardio_report_cardio();
    report_hid_key();
}

static uint64_t last_hid_time = 0;

static bool hid_light_is_active()
{
    if (last_hid_time == 0) {
        return false;
    }
    return (time_us_64() - last_hid_time) < 2000000;
}

static bool reader_is_active()
{
    return aime_is_active() || bana_is_active();
}

static void light_mode_update()
{
    static bool was_cardio = true;
    static uint8_t last_level;
    static uint64_t reader_last_seen;

    if (reader_is_active()) {
        reader_last_seen = time_us_64();
    }

    /*
     * 播放待机灯效的条件: 读卡器协议已经安静一段时间, 且没有外部软件在控灯。
     *
     * 这里用 10 秒的宽限而不是"一过期就播": AIME 的快速过期只有 3 秒
     * (aime_dtr_off() -> AIME_FAST_EXPIRE_US), 游戏拔一下 DTR 或者短暂没发帧就会
     * 触发。原来一过期就插播灯效, 表现就是"连上游戏约 3 秒后灯光变暗、变花、来回跳"。
     *
     * 亮度统一用 level_active —— 原来待机用 level_idle (默认 24) 所以一待机就"变暗",
     * 现在没有这个区分了 (level 命令会把两个字段设成同一个值, 兼容老配置)。
     */
    bool reader_recent = (time_us_64() - reader_last_seen) < 10000000ULL;
    bool cardio = !reader_recent && !hid_light_is_active() &&
                  !light_external_active() && !light_hold_active();
    bool level_changed = (last_level != aic_cfg->light.level_active);

    if (cardio && (!was_cardio || level_changed)) {
        light_fx(AIC_CFG_LIGHT_FX, light_fx_speed(), aic_cfg->light.level_active, 1000);
        last_level = aic_cfg->light.level_active;
    }

    was_cardio = cardio;
}

static void core1_init()
{
    flash_safe_execute_core_init();
}

/* core1 只负责灯: 刷新 WS2812 / 单色 LED, 以及待机灯效 */
static void core1_loop()
{
    uint64_t next_frame = 0;

    core1_init();

    while (1) {
        light_update();
        light_mode_update();

        cli_fps_count(1);
        sleep_until(next_frame);
        next_frame = time_us_64() + 999; // no faster than 1000Hz
    }
}

/* 串口只剩一个了 (aimeport = 给游戏的 AIME 口), 也就是 CDC 实例 0。
 * CLI 改走 HID, 不再占用串口。 */
const int reader_intf = 0;
static struct {
    uint8_t buf[64];
    int pos;
} reader;

static void cdc_reader_putc(uint8_t byte)
{
    tud_cdc_n_write(reader_intf, &byte, 1);
    tud_cdc_n_write_flush(reader_intf);
    /* AimeIO 也可以走 HID: 响应同时推给那条接口 */
    aime_hid_write(&byte, 1);
}

static void reader_poll_data()
{
    if (tud_cdc_n_available(reader_intf)) {
        int count = tud_cdc_n_read(reader_intf, reader.buf + reader.pos,
                                   sizeof(reader.buf) - reader.pos);
        if (count > 0) {
            uint32_t now = time_us_32();
            DEBUG("\n\033[32m%6ld>>", now / 1000);
            for (int i = 0; i < count; i++) {
                DEBUG(" %02X", reader.buf[reader.pos + i]);
            }
            DEBUG("\033[0m");
            reader.pos += count;
        }
    }

    /* 同一个输入缓冲也接 HID 那条路 (AimeIO over HID) */
    if (reader.pos < (int)sizeof(reader.buf)) {
        int count = aime_hid_read(reader.buf + reader.pos,
                                  sizeof(reader.buf) - reader.pos);
        if (count > 0) {
            DEBUG("\n\033[36m%6ld>>", (uint32_t)(time_us_32() / 1000));
            for (int i = 0; i < count; i++) {
                DEBUG(" %02X", reader.buf[reader.pos + i]);
            }
            DEBUG("\033[0m");
            reader.pos += count;
        }
    }
}

static void reader_detect_mode()
{
    if (aic_cfg->reader.mode == MODE_AUTO) {
        static bool was_active = true; // so first time mode will be cleared
        bool is_active = aime_is_active() || bana_is_active();
        if (was_active && !is_active) {
            aic_runtime.mode = MODE_NONE;
        }
        was_active = is_active;
    } else {
        aic_runtime.mode = aic_cfg->reader.mode;
    }

    if (aic_runtime.mode == MODE_NONE) {
        /*
         * mode_detect() 靠波特率区分 AIME0(115200) / AIME1。
         * HID 这条路上没有波特率可读 (CDC 没连时读出来是 0), 会被误判成 AIME1,
         * 游戏就认不出读卡器了 —— 所以 CDC 没连 / 波特率为 0 时按 AIME0 处理。
         */
        cdc_line_coding_t coding;
        tud_cdc_n_get_line_coding(reader_intf, &coding);
        uint32_t baud = coding.bit_rate;
        if (!tud_cdc_n_connected(reader_intf) || (baud == 0)) {
            baud = 115200;
        }

        aic_runtime.mode = mode_detect(reader.buf, reader.pos, baud);
        if ((reader.pos > 10) && (aic_runtime.mode == MODE_NONE)) {
            reader.pos = 0; // drop the buffer
        }
    }

}

static void reader_light()
{
    static uint32_t old_color = 0;
    static bool was_active = false;

    bool active = aime_is_active() || bana_is_active();

    if (!active) {
        was_active = false;
        return;
    }

    /* 游戏在控灯: 待机灯效让位, 否则会跟游戏下发的颜色抢 */
    light_external_set(true);

    /* 固定颜色模式: 完全不理游戏下发的颜色 (压住游戏自己的闪烁) */
    if (light_hold_active()) {
        return;
    }

    if (aime_is_active()) {
        uint32_t color = aime_led_color();

        /*
         * 只有游戏**真的下发过**灯色时才把灯交给它。
         *
         * 这里原来是无条件 light_fx_stop(aime_led_color()): 刚连上游戏时
         * led_color 还是 0, 等于把灯带刷成全黑 —— 表现就是
         * "进游戏读卡器黑了, 刷卡之后才亮"。
         */
        if (aime_led_color_set() &&
            ((old_color != color) || !was_active)) {
            light_fade(color, was_active ? 100 : 0);
            old_color = color;
        }
    } else {
        light_fade_s(bana_get_led_pattern());
    }

    was_active = true;
}

static void reader_run()
{
    reader_poll_data();
    reader_detect_mode();

    /*
     * AimeIO 走 HID 时没有 DTR 可以等 —— 用"主机 15 秒没发东西"来当"游戏走了",
     * 好让读卡器模式能退回 CardIO (否则要等 AIME 的 20 分钟常规过期)。
     */
    static bool hid_aime_was_connected;
    bool hid_aime_connected = aime_hid_connected();
    if (hid_aime_was_connected && !hid_aime_connected && aime_is_active()) {
        aime_dtr_off();
    }
    hid_aime_was_connected = hid_aime_connected;

    if (reader.pos > 0) {
        uint8_t buf[64];
        memcpy(buf, reader.buf, reader.pos);
        int count = reader.pos;
        switch (aic_runtime.mode) {
            case MODE_AIME0:
            case MODE_AIME1:
                reader.pos = 0;
                aime_sub_mode(aic_runtime.mode == MODE_AIME0 ? 0 : 1);
                for (int i = 0; i < count; i++) {
                    aime_feed(buf[i]);
                }
                break;
            case MODE_BANA:
                reader.pos = 0;
                for (int i = 0; i < count; i++) {
                    bana_feed(buf[i]);
                }
                break;
            default:
                break;
        }
    }

    reader_light();
}

void wait_loop()
{
    report_hid_key();

    tud_task();
    cli_run();
    reader_poll_data();

    cli_fps_count(0);
}

static void core0_loop()
{
    while(1) {
        tud_task();

        cli_run();
        reader_run();

        if (reader_is_active()) {
            cardio_clear();
        }
        else {
            /* 外部在控灯时, 刷卡事件也不要覆盖它下发的颜色 */
            cardio_run(hid_light_is_active() || light_external_active());
        }

        report_usb_hid();

        cli_hid_task();     /* CLI 的输出推到 HID IN 报告 */
        aime_hid_task();    /* AIME 的响应推到 HID IN 报告 */

        save_loop();
        cli_fps_count(0);
        sleep_ms(1);
    }
}

static void spi_overclock()
{
    uint32_t freq = clock_get_hz(clk_sys);
    clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, freq, freq);
}

static void find_nfc_module()
{
    /* 只有 PN5180 (SPI) 一种模块, 直接初始化即可 */
    nfc_init_spi(SPI_PORT, SPI_MISO, SPI_SCK, SPI_MOSI,
                 SPI_RST, SPI_NSS, SPI_BUSY);
}

/* PN5180 的 SPI 时序: 配置里存的是 100us 单位, 0 或越界值都用默认 */
static void apply_nfc_timing()
{
    uint32_t low = AIC_CFG_NFC_SPI_LOW * 100;
    uint32_t high = AIC_CFG_NFC_SPI_HIGH * 100;

    if (low > NFC_SPI_WAIT_US_MAX) {
        low = 0;
    }
    if (high > NFC_SPI_WAIT_US_MAX) {
        high = 0;
    }

    nfc_set_spi_timing(low ? low : NFC_SPI_LOW_WAIT_US_DEFAULT,
                       high ? high : NFC_SPI_HIGH_WAIT_US_DEFAULT);

    /* 等卡响应的超时: 手机这类慢卡靠它, 0 或越界就用默认 */
    int rx = AIC_CFG_NFC_RX_TIMEOUT;
    if ((rx < NFC_RX_TIMEOUT_MS_MIN) || (rx > NFC_RX_TIMEOUT_MS_MAX)) {
        rx = NFC_RX_TIMEOUT_MS_DEFAULT;
    }
    nfc_set_rx_timeout(rx);
}

static void pico_led_off()
{
    gpio_init(25);
    gpio_set_dir(25, GPIO_IN);
}

void init()
{
    tusb_init();
    stdio_init_all();
    cli_hid_init();         /* CLI 也可以走 HID (网页用 WebHID) */
    aime_hid_init();        /* AimeIO 也可以走 HID (DLL 不用 COM 口) */

    config_init();
    save_init(0xca340a1c);

    light_init();
    light_set_rgb_order(aic_cfg->light.rgb_order);

    /* 固定颜色模式 (light hold): 开机直接显示那个固定颜色, 不播灯效 */
    light_hold_color_set(AIC_CFG_LIGHT_HOLD_COLOR ? AIC_CFG_LIGHT_HOLD_COLOR
                                                   : 0xffffff);
    light_hold_set(AIC_CFG_LIGHT_HOLD);
    if (!light_hold_active()) {
        /* 开机就播配置里的灯效 (默认单圈彩虹) */
        light_fx(AIC_CFG_LIGHT_FX, light_fx_speed(), aic_cfg->light.level_active, 0);
    }

    pico_led_off();

    spi_overclock();

    find_nfc_module();
    apply_nfc_timing();

    nfc_set_wait_loop(wait_loop);

    aime_init(cdc_reader_putc);
    aime_virtual_aic(aic_cfg->reader.virtual_aic);
    bana_init(cdc_reader_putc);

    cli_init("aic_pico>", "\n     << AIC Pico >>\n"
                            " https://github.com/whowechina\n\n");

    commands_init();
}

/* if certain key pressed when booting, enter update mode */
/*
 * 原来这里靠键盘的 "00" + "·" 两个键接地进入刷机模式。机器上没有键盘,
 * 所以去掉了 —— 进刷机模式用 BOOTSEL 按键, 或者命令行里的 "update"。
 */
static void sys_init()
{
    sleep_ms(30);
    set_sys_clock_khz(160000, true);
    board_init();
}

int main(void)
{
    sys_init();
    init();
    multicore_launch_core1(core1_loop);
    core0_loop();
    return 0;
}

// Invoked when received GET_REPORT control request
// Application must fill buffer report's content and return its length.
// Return zero will cause the stack to STALL request
uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t report_id,
                               hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen)
{
    printf("Get from USB %d-%d\n", report_id, report_type);
    return 0;
}

// Invoked when received SET_REPORT control request or
// received data on OUT endpoint ( Report ID = 0, Type = 0 )
void tud_hid_set_report_cb(uint8_t itf, uint8_t report_id,
                           hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize)
{
    /* CLI over HID: 主机发来的命令行文本 */
    if (itf == ITF_HID_CLI) {
        if ((report_type == HID_REPORT_TYPE_OUTPUT) && (bufsize > 0)) {
            cli_hid_feed(buffer, bufsize, report_id);
        }
        return;
    }

    /* AimeIO over HID: 主机发来的 AIME 请求字节 */
    if (itf == ITF_HID_AIME) {
        if ((report_type == HID_REPORT_TYPE_OUTPUT) && (bufsize > 0)) {
            aime_hid_feed(buffer, bufsize, report_id);
        }
        return;
    }

    if ((report_id == REPORT_ID_LIGHTS) &&
        (report_type == HID_REPORT_TYPE_OUTPUT)) {
        if (bufsize >= 3) {
            last_hid_time = time_us_64();
            /* 有外部软件在控灯: 之后不再自动播放待机灯效, 免得抢着闪 */
            light_external_set(true);
            if (!light_hold_active()) {
                light_fade(buffer[0] << 16 | buffer[1] << 8 | buffer[2], 0);
            }
        }
    }
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    if (itf != reader_intf) {
        return;
    }

    DEBUG("\nReader Line State: %d %d", dtr, rts);

    if (!dtr) {
        aime_dtr_off();
        bana_dtr_off();
    }
}
