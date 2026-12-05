#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <ctype.h>

#include "pico/stdio.h"
#include "pico/stdlib.h"

#include "hardware/clocks.h"

#include "config.h"
#include "board_defs.h"
#include "save.h"
#include "cli.h"

#include "light.h"

#include "aime.h"
#include "aime_hid.h"
#include "bana.h"
#include "nfc.h"

#include "cardio.h"

/* 把宏的数值变成字符串, 用在提示文本里 */
#define STR_(x) #x
#define STR(x) STR_(x)

static int fps[2];
void fps_count(int core)
{
    static uint32_t last[2] = {0};
    static int counter[2] = {0};

    counter[core]++;

    uint32_t now = time_us_32();
    if (now - last[core] < 1000000) {
        return;
    }
    last[core] = now;
    fps[core] = counter[core];
    counter[core] = 0;
}

static void display_sys()
{
    int mhz = clock_get_hz(clk_sys) / 1000000;
    printf("[System]\n");

    const char *cpu = "RP2040";
    printf("  Processor: %s\n", cpu);
    printf("  Clock: %d MHz\n", mhz);
}

static void display_nfc()
{
    printf("[NFC Module]\n");
    printf("    %s (%s)\n", nfc_module_name(), nfc_module_version());

    uint32_t low, high;
    nfc_get_spi_timing(&low, &high);
    printf("    SPI timing: NSS-low %luus, NSS-high %luus\n",
           (unsigned long)low, (unsigned long)high);
    printf("    Card response timeout: %dms\n", nfc_get_rx_timeout());
}

static void display_light()
{
    printf("[Light]\n");
    printf("    RGB-%s (%s), LED-%s\n",
            aic_cfg->light.rgb_en ? "ON" : "OFF",
            light_get_rgb_order_string(aic_cfg->light.rgb_order),
            aic_cfg->light.led ? "ON" : "OFF");
    printf("    Level: %d (0..255)\n", aic_cfg->light.level_active);
    printf("    Effect: %s (%d), Speed: %d%%\n", light_fx_name(AIC_CFG_LIGHT_FX),
           AIC_CFG_LIGHT_FX, light_fx_speed());
    /*
     * 诊断: 一眼看出灯现在归谁管 ——
     *   path=fx 且 external/aime/bana 全 no  -> 固件自己在播待机灯效
     *   path=fade                             -> 外部下发颜色 (游戏/HID 工具)
     *   只要 external/aime/bana 里有 YES, 就不该再看到待机灯效插播
     */
    printf("    State: path=%s, external=%s, aime=%s, bana=%s\n",
           light_mode_name(),
           light_external_active() ? "YES" : "no",
           aime_is_active() ? "YES" : "no",
           bana_is_active() ? "YES" : "no");
    printf("    Hold: %s, Color: %06lX\n",
           light_hold_active() ? "ON" : "OFF",
           (unsigned long)light_hold_color());
}

static void display_reader()
{
    printf("[Reader]\n");
    printf("    Virtual AIC: %s\n", aic_cfg->reader.virtual_aic ? "ON" : "OFF");
    printf("    Mode: %s\n", mode_name(aic_cfg->reader.mode));
    if (aic_cfg->reader.mode == MODE_AUTO) {
        printf("    Detected: %s\n", mode_name(aic_runtime.mode));
    }
    if ((aic_runtime.mode == MODE_AIME0) || (aic_runtime.mode == MODE_AIME1)) {
        printf("    AIME Pattern: %s\n", aime_get_mode_string());
    }

    /*
     * AimeIO over HID 的诊断: 主机发来的报告数 / 我们发出去的响应数。
     *   rx=0      -> 主机的命令根本没进固件 (OUT 这条路不通)
     *   rx>0 tx=0 -> 命令进来了, 但响应发不出去
     */
    uint32_t rx_r = 0, rx_b = 0, tx_r = 0, tx_b = 0;
    aime_hid_stats(&rx_r, &rx_b, &tx_r, &tx_b);
    printf("    AimeIO HID: rx %lu reports/%lu bytes, tx %lu reports/%lu bytes\n",
           (unsigned long)rx_r, (unsigned long)rx_b,
           (unsigned long)tx_r, (unsigned long)tx_b);
}

static void disp_list()
{
    for (int i = 0; i < 4; i++) {
        printf("    SLOT %d:", i);
        if (aic_cfg->autopin.entries[i].uidlen == 0) {
            printf(" Empty\n");
            continue;
        }
        printf(" UID: ");
        for (int j = 0; j < aic_cfg->autopin.entries[i].uidlen; j++) {
            printf("%02x", aic_cfg->autopin.entries[i].uid[j]);
        }
        printf(" PIN: %.15s", aic_cfg->autopin.entries[i].pin);
        if (aic_cfg->autopin.entries[i].swipe) {
            printf(" [Swipe]");
        }
        if (aic_cfg->autopin.entries[i].delay < 100) {
            printf(" [Delay: %ds]", aic_cfg->autopin.entries[i].delay);
        }
        printf("\n");
    }
}

static void display_autopin()
{
    printf("[AUTO PIN-Entry]\n");
    printf("    Status: %s\n", aic_cfg->autopin.enabled ? "ON" : "OFF");
    disp_list();
}

static void handle_display()
{
    display_sys();
    display_nfc();
    display_light();
    display_reader();
    display_autopin();
}

static void handle_save()
{
    save_request(true);
}

static void handle_factory_reset()
{
    config_factory_reset();
    printf("Factory reset done.\n");
}

/*
 * nfc                 手动读一次卡
 * nfc spi             显示 PN5180 的 SPI 时序
 * nfc spi <low> <high> 设置 (微秒, 0 = 用默认值)
 *
 * PN5180 每次 SPI 收发原本固定等 2ms + 3ms, 一次寻卡十几次收发, 这是读卡慢
 * 的主要来源。往下调能成倍加快, 但调到模块吃不消就会读不到卡 —— 所以做成
 * 现场可调, 自己找那个临界点。
 */
static void handle_nfc_spi(int argc, char *argv[])
{
    const char *usage = "Usage: nfc spi [<nss_low_us> <nss_high_us>]\n"
                        "   0 = default ("
                        STR(NFC_SPI_LOW_WAIT_US_DEFAULT) "/"
                        STR(NFC_SPI_HIGH_WAIT_US_DEFAULT) "us)\n";

    if (argc == 0) {
        uint32_t low, high;
        nfc_get_spi_timing(&low, &high);
        printf("SPI timing: NSS-low %luus, NSS-high %luus\n",
               (unsigned long)low, (unsigned long)high);
        return;
    }

    if (argc != 2) {
        printf("%s", usage);
        return;
    }

    int low = cli_extract_non_neg_int(argv[0], 0);
    int high = cli_extract_non_neg_int(argv[1], 0);
    if ((low < 0) || (low > NFC_SPI_WAIT_US_MAX) ||
        (high < 0) || (high > NFC_SPI_WAIT_US_MAX)) {
        printf("%s", usage);
        return;
    }

    AIC_CFG_NFC_SPI_LOW = low / 100;
    AIC_CFG_NFC_SPI_HIGH = high / 100;

    uint32_t eff_low = AIC_CFG_NFC_SPI_LOW ? AIC_CFG_NFC_SPI_LOW * 100
                                           : NFC_SPI_LOW_WAIT_US_DEFAULT;
    uint32_t eff_high = AIC_CFG_NFC_SPI_HIGH ? AIC_CFG_NFC_SPI_HIGH * 100
                                             : NFC_SPI_HIGH_WAIT_US_DEFAULT;
    nfc_set_spi_timing(eff_low, eff_high);
    config_changed();

    printf("SPI timing set to NSS-low %luus, NSS-high %luus\n",
           (unsigned long)eff_low, (unsigned long)eff_high);
    printf("Try reading a card; if it fails, raise the values or use 0 0 for default.\n");
}

/*
 * nfc rx [<ms>]
 * 等卡响应的超时。实体卡 1~2ms 就答, 手机/手表上的 FeliCa (HCE) 要几毫秒到
 * 几十毫秒才醒 —— 读不到手机卡时把这个调大试试。
 */
static void handle_nfc_rx(int argc, char *argv[])
{
    const char *usage = "Usage: nfc rx [<ms>]\n"
                        "   5..200, 默认 " STR(NFC_RX_TIMEOUT_MS_DEFAULT) "ms\n";

    if (argc == 0) {
        printf("Card response timeout: %dms\n", nfc_get_rx_timeout());
        return;
    }

    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    int ms = cli_extract_non_neg_int(argv[0], 0);
    if ((ms < NFC_RX_TIMEOUT_MS_MIN) || (ms > NFC_RX_TIMEOUT_MS_MAX)) {
        printf("%s", usage);
        return;
    }

    AIC_CFG_NFC_RX_TIMEOUT_SET(ms);
    nfc_set_rx_timeout(ms);
    config_changed();

    printf("Card response timeout set to %dms\n", nfc_get_rx_timeout());
}

static void handle_nfc(int argc, char *argv[])
{
    if (argc >= 1 && (cli_match_prefix((const char *[]){ "spi" }, 1, argv[0]) == 0)) {
        handle_nfc_spi(argc - 1, argv + 1);
        return;
    }

    if (argc >= 1 && (cli_match_prefix((const char *[]){ "rx" }, 1, argv[0]) == 0)) {
        handle_nfc_rx(argc - 1, argv + 1);
        return;
    }

    printf("NFC module: %s\n", nfc_module_name());

    nfc_rf_field(true);
    nfc_card_t card = nfc_detect_card();
    nfc_rf_field(false);

    printf("Card: %s", nfc_card_type_str(card.card_type));
    for (int i = 0; i < card.len; i++) {
        printf(" %02x", card.uid[i]);
    }
    printf("\n");
}

static void handle_virtual(int argc, char *argv[])
{
    const char *usage = "Usage: virtual <on|off>\n";
    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    const char *commands[] = { "on", "off" };
    int match = cli_match_prefix(commands, 2, argv[0]);
    if (match < 0) {
        printf("%s", usage);
        return;
    }

    aic_cfg->reader.virtual_aic = (match == 0);

    aime_virtual_aic(aic_cfg->reader.virtual_aic);
    config_changed();
    display_reader();
}

static void handle_mode(int argc, char *argv[])
{
    const char *usage = "Usage: mode <auto|aime0|aime1|bana>\n"
                        "    auto: Auto detect\n"
                        "    aime0: Sega Aime 0\n"
                        "    aime1: Sega Aime 1\n"
                        "    bana: Bandai Namco\n";
    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    reader_mode_t newmode = MODE_NONE;
    const char *commands[] = { "auto", "aime0", "aime1", "bana" };
    int match = cli_match_prefix(commands, 4, argv[0]);
    switch (match) {
        case 0:
            newmode = MODE_AUTO;
            break;
        case 1:
            newmode = MODE_AIME0;
            break;
        case 2:
            newmode = MODE_AIME1;
            break;
        case 3:
            newmode = MODE_BANA;
            break;
        default:
            printf("%s", usage);
            return;
    }

    aic_cfg->reader.mode = newmode;
    aic_runtime.mode = (newmode == MODE_AUTO) ? MODE_NONE : newmode;
    config_changed();
    display_reader();
}

static void handle_light_effect(int argc, char *argv[]);

static void handle_light_speed(int argc, char *argv[]);

static void handle_light_test(int argc, char *argv[]);

static void handle_light_hold(int argc, char *argv[]);

static void handle_light_color(int argc, char *argv[]);

static void handle_light(int argc, char *argv[])
{
    const char *usage = "Usage: light <rgb|led|both|off>\n"
                        "       light effect <ring|aurora|comet|sync|cyber|off>\n"
                        "       light speed <25..1000>\n"
                        "       light test              (红->绿->蓝, 校准 rgb-order)\n"
                        "       light hold <on|off>     (忽略游戏/HID 颜色, 固定显示)\n"
                        "       light color <RRGGBB>    (固定颜色, 默认 FFFFFF)\n";

    if (argc == 2 && (cli_match_prefix((const char *[]){ "effect" }, 1, argv[0]) == 0)) {
        handle_light_effect(argc - 1, argv + 1);
        return;
    }

    if (argc == 2 && (cli_match_prefix((const char *[]){ "speed" }, 1, argv[0]) == 0)) {
        handle_light_speed(argc - 1, argv + 1);
        return;
    }

    if (argc == 1 && (cli_match_prefix((const char *[]){ "test" }, 1, argv[0]) == 0)) {
        handle_light_test(argc - 1, argv + 1);
        return;
    }

    if (argc == 2 && (cli_match_prefix((const char *[]){ "hold" }, 1, argv[0]) == 0)) {
        handle_light_hold(argc - 1, argv + 1);
        return;
    }

    if (argc == 2 && (cli_match_prefix((const char *[]){ "color" }, 1, argv[0]) == 0)) {
        handle_light_color(argc - 1, argv + 1);
        return;
    }

    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    const char *commands[] = { "rgb", "led", "both", "off" };
    int match = cli_match_prefix(commands, 4, argv[0]);
    if (match == 0) {
        aic_cfg->light.rgb_en = true;
        aic_cfg->light.led = false;
    } else if (match == 1) {
        aic_cfg->light.rgb_en = false;
        aic_cfg->light.led = true;
    } else if (match == 2) {
        aic_cfg->light.rgb_en = true;
        aic_cfg->light.led = true;
    } else if (match == 3) {
        aic_cfg->light.rgb_en = false;
        aic_cfg->light.led = false;
    } else {
        printf("%s", usage);
        return;
    }
    config_changed();
    display_light();
}

static void handle_light_effect(int argc, char *argv[])
{
    const char *usage = "Usage: light effect <ring|aurora|comet|sync|cyber|off>\n"
                        "  ring = 单圈彩虹 (默认), off = 不播待机灯效\n";

    const char *names[LIGHT_FX_NUM + 1];
    for (int i = 0; i < LIGHT_FX_NUM; i++) {
        names[i] = light_fx_name(i);
    }
    names[LIGHT_FX_NUM] = "off";

    int fx_id = -1;
    if ((argv[0][0] >= '0') && (argv[0][0] <= '9')) {
        fx_id = cli_extract_non_neg_int(argv[0], 0);
        if ((fx_id >= LIGHT_FX_NUM) && (fx_id != LIGHT_FX_OFF)) {
            fx_id = -1;
        }
    } else {
        fx_id = cli_match_prefix(names, LIGHT_FX_NUM + 1, argv[0]);
        if (fx_id == LIGHT_FX_NUM) {
            fx_id = LIGHT_FX_OFF;
        }
    }

    if (fx_id < 0) {
        printf("%s", usage);
        return;
    }

    AIC_CFG_LIGHT_FX = fx_id;
    /* 用户在命令行/网页上显式选了灯效: 解除"外部控灯"抑制, 立刻给看效果 */
    light_external_set(false);
    light_fx(fx_id, light_fx_speed(), aic_cfg->light.level_active, 0);
    config_changed();
    display_light();
}

static void handle_light_speed(int argc, char *argv[])
{
    const char *usage = "Usage: light speed <25..1000>   (100 = 基准速度)\n";

    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    int percent = cli_extract_non_neg_int(argv[0], 0);
    if ((percent < LIGHT_FX_SPEED_MIN) || (percent > LIGHT_FX_SPEED_MAX)) {
        printf("%s", usage);
        return;
    }

    light_fx_speed_set(percent);
    light_external_set(false);
    light_fx(AIC_CFG_LIGHT_FX, light_fx_speed(), aic_cfg->light.level_active, 0);
    config_changed();
    display_light();
}

/*
 * light test
 * 依次点亮 红 -> 绿 -> 蓝, 各 1 秒, 用来校准 rgb-order:
 * 如果看到的是 绿->红->蓝, 说明 rgb-order 设反了 (GRB/RGB 互换)。
 */
static void handle_light_test(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    printf("Test: RED -> GREEN -> BLUE (1s each)\n");
    printf("  If you see GREEN -> RED -> BLUE, the rgb-order is wrong.\n");
    printf("  Current order: %s\n", light_get_rgb_order_string(aic_cfg->light.rgb_order));

    light_fade_n(1, 3, 0xff0000, 1000, 0x00ff00, 1000, 0x0000ff, 1000);
}

/*
 * light hold <on|off>
 * 固定颜色模式: 忽略游戏/HID 下发的颜色, 灯一直显示一个固定颜色。
 * 游戏自己在那闪读卡器灯的时候用这个压住它。
 */
static void handle_light_hold(int argc, char *argv[])
{
    const char *usage = "Usage: light hold <on|off>\n"
                        "  on = 不理游戏/HID 下发的颜色, 固定显示 light color 设的颜色\n";

    const char *commands[] = { "on", "off" };
    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    int match = cli_match_prefix(commands, 2, argv[0]);
    if (match < 0) {
        printf("%s", usage);
        return;
    }

    bool on = (match == 0);
    AIC_CFG_LIGHT_HOLD_SET(on);
    light_hold_set(on);

    if (!on) {
        /* 关掉之后回到灯效 (顺便解除外部控灯抑制) */
        light_external_set(false);
        light_fx(AIC_CFG_LIGHT_FX, light_fx_speed(), aic_cfg->light.level_active, 0);
    }

    config_changed();
    display_light();
}

/*
 * light color <RRGGBB>
 * 设定固定颜色 (默认白), 并自动打开 hold。
 */
static void handle_light_color(int argc, char *argv[])
{
    const char *usage = "Usage: light color <RRGGBB>   (例如 light color FFFFFF)\n";

    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    const char *s = argv[0];
    if (*s == '#') {
        s++;
    }

    uint32_t color = 0;
    int digits = 0;
    for (; (digits < 6) && (s[digits] != '\0'); digits++) {
        char c = s[digits];
        uint32_t v;
        if ((c >= '0') && (c <= '9')) {
            v = c - '0';
        } else if ((c >= 'a') && (c <= 'f')) {
            v = c - 'a' + 10;
        } else if ((c >= 'A') && (c <= 'F')) {
            v = c - 'A' + 10;
        } else {
            printf("%s", usage);
            return;
        }
        color = (color << 4) | v;
    }

    if (digits != 6) {
        printf("%s", usage);
        return;
    }

    AIC_CFG_LIGHT_HOLD_COLOR_SET(color);
    AIC_CFG_LIGHT_HOLD_SET(true);
    light_hold_color_set(color);
    light_hold_set(true);

    printf("Hold color set to %06lX (hold ON)\n", (unsigned long)color);
    config_changed();
    display_light();
}

static void handle_rgb_order(int argc, char *argv[])
{
    const char *usage = "Usage: rgb-order <grb|brg|rgb|rbg>\n";
    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    const char *commands[] = { "grb", "brg", "rgb", "rbg" };
    int match = cli_match_prefix(commands, 4, argv[0]);
    if (match < 0) {
        printf("%s", usage);
        return;
    }

    aic_cfg->light.rgb_order = match;
    light_set_rgb_order(aic_cfg->light.rgb_order);
    config_changed();
    printf("RGB order set to %s.\n", commands[match]);
}

/*
 * 亮度只有一个了 (原来分"待机/刷卡"两档, 结果一进待机就变暗, 已经去掉)。
 * `level <0..255>` 会把两个字段设成同一个值, 兼容旧配置。
 */
static void handle_level(int argc, char *argv[])
{
    const char *usage = "Usage: level <0..255>\n"
                        "   亮度统一一档 (待机/刷卡不再区分)\n";
    if (argc != 1) {
        printf(usage);
        return;
    }

    int level = cli_extract_non_neg_int(argv[0], 0);
    if ((level < 0) || (level > 255)) {
        printf(usage);
        return;
    }

    aic_cfg->light.level_idle = level;
    aic_cfg->light.level_active = level;

    /* 正在播灯效的话立刻按新亮度重画 */
    light_fx(AIC_CFG_LIGHT_FX, light_fx_speed(), aic_cfg->light.level_active, 0);

    config_changed();
    display_light();
}

static void autopin_onoff(bool on)
{
    aic_cfg->autopin.enabled = on;
    config_changed();
    printf("Auto Pin-entry: %s\n", on ? "ON" : "OFF");
}

static void autopin_delete(int argc, char *argv[])
{
    const char *usage = "Usage: autopin delete <SLOT>\n"
                        "  SLOT: [0..3], all";
    if (argc != 1) {
        printf("%s", usage);
        return;
    }

    const char *slots[] = { "0", "1", "2", "3", "all" };
    int match = cli_match_prefix(slots, 5, argv[0]);
    if (match < 0) {
        printf("%s", usage);
        return;
    }
    if (match == 4) {
        memset(&aic_cfg->autopin.entries, 0, sizeof(aic_cfg->autopin.entries));
        printf("All slots cleared.\n");
    } else {
        memset(&aic_cfg->autopin.entries[match], 0,
               sizeof(aic_cfg->autopin.entries[match]));
        printf("Slot %d cleared.\n", match);
    }
    config_changed();
}

static int find_slot(const uint8_t uid[8], uint8_t uidlen)
{
    int slot = -1;
    for (int i = 0; i < 4; i++) {
        if ((aic_cfg->autopin.entries[i].uidlen == uidlen) &&
            (memcmp(aic_cfg->autopin.entries[i].uid, uid, uidlen) == 0)) {
            return i;
        }
        if ((slot < 0) && (aic_cfg->autopin.entries[i].uidlen == 0)) {
            slot = i;
        }
    }
    return slot;
}

static void autopin_add(int argc, char *argv[])
{
    const char *usage = "Usage: autopin add <PIN> swipe\n"
                        "       autopin add <PIN> <delay|both> [DELAY]\n"
                        "  PIN: 4 digits\n"
                        "  DELAY: [0..99] seconds\n"
                        "\"swipe\": swipe-triggered PIN-entry (not the first swipe);\n"
                        "\"delay\": delayed auto PIN-entry;\n"
                        "\"both\": both two methods.\n";
    if (argc < 2) {
        printf("%s", usage);
        return;
    }

    uint8_t uid[8];
    uint8_t uidlen;
    if (!cardio_get_last(uid, &uidlen)) {
        printf("No card detected.\n");
        return;
    }

    int slot = find_slot(uid, uidlen);
    if (slot < 0) {
        printf("No empty slots available.\n");
        return;
    }

    if (strlen(argv[0]) != 4) {
        printf("PIN must be 4 digits.\n");
        return;
    }

    for (int i = 0; i < 4; i++) {
        if (!isdigit((unsigned char)argv[0][i])) {
            printf("PIN must be 4 digits.\n");
            return;
        }
    }

    const char *commands[] = { "swipe", "delay", "both" };
    int match = cli_match_prefix(commands, count_of(commands), argv[1]);
    if (match < 0) {
        printf("%s", usage);
        return;
    }
    if (match == 0) {
        if (argc != 2) {
            printf("%s", usage);
            return;
        }
        aic_cfg->autopin.entries[slot].delay = 127; // disable delayed entry
        aic_cfg->autopin.entries[slot].swipe = true;
    } else {
        if (argc != 3) {
            printf("%s", usage);
            return;
        }
        int delay = cli_extract_non_neg_int(argv[2], 0);
        if ((delay < 0) || (delay > 99)) {
            printf("%s", usage);
            return;
        }
        aic_cfg->autopin.entries[slot].swipe = (match == 2);
        aic_cfg->autopin.entries[slot].delay = delay;
    }

    aic_cfg->autopin.entries[slot].uidlen = uidlen;
    memcpy(aic_cfg->autopin.entries[slot].uid, uid, uidlen);
    strcpy(aic_cfg->autopin.entries[slot].pin, argv[0]);

    config_changed();
    printf("Added to slot %d.\n", slot);
    disp_list();
}

static void handle_autopin(int argc, char *argv[])
{
    const char *usage = "Usage: autopin <on|off>\n"
                        "       autopin list\n"
                        "       autopin delete <SLOT>\n"
                        "       autopin add <PIN> swipe\n"
                        "       autopin add <PIN> <delay|both> [DELAY]\n";
    if (argc < 1) {
        printf("%s", usage);
        return;
    }

    const char *commands[] = { "on", "off", "list", "delete", "add" };
    int match = cli_match_prefix(commands, 5, argv[0]);
    if ((match == 0) || (match == 1)) {
        if (argc == 1) {
            autopin_onoff(match == 0);
            return;
        }
    } else if (match == 2) {
        if (argc == 1) {
            disp_list();
            return;
        }
    } else if (match == 3) {
        autopin_delete(argc - 1, argv + 1);
        return;
    } else if (match == 4) {
        autopin_add(argc - 1, argv + 1);
        return;
    }

    printf("%s", usage);
}

static void handle_debug()
{
    aic_runtime.debug = !aic_runtime.debug;
    nfc_runtime.debug = aic_runtime.debug;
    printf("Debug: %s\n", aic_runtime.debug ? "ON" : "OFF");
}

void commands_init()
{
    cli_register("display", handle_display, "Display all settings.");
    cli_register("save", handle_save, "Save config to flash.");
    cli_register("factory", handle_factory_reset, "Reset everything to default.");
    cli_register("nfc", handle_nfc, "NFC module.");
    cli_register("virtual", handle_virtual, "Virtual AIC card.");
    cli_register("mode", handle_mode, "Reader mode/protocol.");
    cli_register("light", handle_light, "Turn on/off lights, choose light effect.");
    cli_register("rgb-order", handle_rgb_order, "Set RGB order.");
    cli_register("level", handle_level, "Set light level.");
    cli_register("autopin", handle_autopin, "Auto pin-entry.");
    cli_register("debug", handle_debug, "Toggle debug.");
}
