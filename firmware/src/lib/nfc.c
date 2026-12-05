/*
 * NFC Reader Interface to real modules
 * WHowe <github.com/whowechina>
 *
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "hardware/gpio.h"

#include "nfc.h"
#include "pn5180.h"

#define DEBUG(...) { if (nfc_runtime.debug) printf(__VA_ARGS__); }

nfc_runtime_t nfc_runtime;

/* 只保留 PN5180 —— PN532 那条路径已整条移除 (见 CARD_READING.md) */
static enum {
    NFC_MODULE_PN5180 = 0,
    NFC_MODULE_UNKNOWN,
} nfc_module = NFC_MODULE_UNKNOWN;

static const char *nfc_module_names[] = {
    "PN5180",
    "Unknown",
};

const char *nfc_module_name()
{
    return nfc_module_names[nfc_module];
}

static const char *card_type_str[] = {
    "None",
    "MIFARE",
    "FeliCa",
    "15693"
};

const char *nfc_card_type_str(nfc_card_type card_type)
{
    if (card_type >= sizeof(card_type_str) / sizeof(card_type_str[0])) {
        return "Unknown";
    }
    return card_type_str[card_type];
}

const char *nfc_lookup_14443a_type(uint8_t sak)
{
    struct {
        uint8_t sak;
        const char *name;
    } table[] = {
        { 0x00, "Mifare Ultralight/NTAG" },
        { 0x08, "Mifare Classic 1K" },
        { 0x09, "Mifare Mini" },
        { 0x10, "Mifare Plus 2K SL2" },
        { 0x11, "Mifare Plus 4K SL2" },
        { 0x18, "Mifare Classic 4K" },
        { 0x20, "DESFire/ISO14443-4" },
        { 0x28, "JCOP/SmartMX" },

    };

    for (int i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (table[i].sak == sak) {
            return table[i].name;
        }
    }

    return "ISO14443A Unknown";
}

const char *nfc_lookup_felica_syscode(uint16_t syscode)
{
    struct {
        uint16_t syscode;
        const char *name;
    } table[] = {
        { 0x88B4, "Amusement IC" },
        { 0x0003, "Suica/Transit" },
        { 0xFE00, "FeliCa Lite-S" },
    };

    for (int i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (table[i].syscode == syscode) {
            return table[i].name;
        }
    }

    return "FeliCa Unknown";
}

static struct {
    uint16_t atqa;
    uint8_t sak;
    uint16_t syscode;
} last_meta;

struct {
    const char *(*firmware_ver)();
    bool (*poll_mifare)(uint8_t uid[7], int *len, uint16_t *atqa, uint8_t *sak);
    bool (*poll_felica)(uint8_t uid[8], uint8_t pmm[8], uint8_t syscode[2], bool from_cache);
    bool (*poll_vicinity)(uint8_t uid[8]);
    void (*rf_field)(bool on);
    bool (*mifare_auth)(const uint8_t uid[4], uint8_t block_id, uint8_t key_id, const uint8_t key[6]);
    bool (*mifare_read)(uint8_t block_id, uint8_t block_data[16]);
    bool (*felica_read)(uint16_t svc_code, uint16_t block_id, uint8_t block_data[16]);
    void (*set_wait_loop)(nfc_wait_loop_t loop);
    void (*select)(int phase);
    void (*deselect)();
    bool (*iso15693_read)(const uint8_t uid[8], uint8_t block_id, uint8_t block_data[4]);
} api[2] = {
    {
        pn5180_firmware_ver,
        pn5180_poll_mifare, pn5180_poll_felica, pn5180_poll_vicinity,
        pn5180_rf_field,
        pn5180_mifare_auth, pn5180_mifare_read,
        pn5180_felica_read,
        pn5180_set_wait_loop,
        pn5180_select,
        pn5180_deselect,
        pn5180_15693_read,
    },
    { 0 },
};

static struct {
    spi_inst_t *port;
    uint8_t rst;
    uint8_t nss;
    uint8_t busy;
} spi = {0};

static bool find_pn5180()
{
    if ((spi.port) && pn5180_init(spi.port, spi.rst, spi.nss, spi.busy)) {
        nfc_module = NFC_MODULE_PN5180;
        return true;
    }
    nfc_module = NFC_MODULE_UNKNOWN;
    return false;
}

void nfc_attach_spi(spi_inst_t *port, uint8_t rst, uint8_t nss, uint8_t busy)
{
    spi.port = port;
    spi.rst = rst;
    spi.nss = nss;
    spi.busy = busy;
}

static void gpio_uninit(uint8_t pin)
{
    gpio_set_function(pin, GPIO_FUNC_NULL);
    gpio_set_dir(pin, GPIO_IN);
    gpio_disable_pulls(pin);
}

bool nfc_init_spi(spi_inst_t *port, uint8_t miso, uint8_t sck, uint8_t mosi,
                 uint8_t rst, uint8_t nss, uint8_t busy)
{
    spi_init(port, 8 * 1000 * 1000);
    spi_set_format(port, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

    gpio_set_function(miso, GPIO_FUNC_SPI);
    gpio_set_function(sck, GPIO_FUNC_SPI);
    gpio_set_function(mosi, GPIO_FUNC_SPI);

    nfc_attach_spi(port, rst, nss, busy);

    if (!find_pn5180()) {
        gpio_uninit(miso);
        gpio_uninit(sck);
        gpio_uninit(mosi);
        return false;
    }

    return true;
}

void nfc_set_wait_loop(nfc_wait_loop_t loop)
{
    if (!api[nfc_module].set_wait_loop) {
        return;
    }
    api[nfc_module].set_wait_loop(loop);
}

const char *nfc_module_version()
{
    if (!api[nfc_module].firmware_ver) {
        return 0;
    }
    return api[nfc_module].firmware_ver();
}

static bool nfc_detect_mifare(nfc_card_t *card)
{
    uint8_t id[20] = { 0 };
    int len = sizeof(id);

    if (!api[nfc_module].poll_mifare ||
        !api[nfc_module].poll_mifare(id, &len, &last_meta.atqa, &last_meta.sak)) {
        return false;
    }

    card->card_type = NFC_CARD_MIFARE;
    card->len = len;
    memcpy(card->uid, id, len);

    last_meta.syscode = 0;

    return true;
}

static bool nfc_detect_felica(nfc_card_t *card)
{
    uint8_t id[20] = { 0 };

    if (!api[nfc_module].poll_felica ||
        !api[nfc_module].poll_felica(id, id + 8, id + 16, false)) {
        return false;
    }

    card->card_type = NFC_CARD_FELICA;
    card->len = 8;
    memcpy(card->uid, id, 8);
    memcpy(card->pmm, id + 8, 8);
    memcpy(card->syscode, id + 16, 2);

    last_meta.atqa = 0;
    last_meta.sak = 0;
    last_meta.syscode = ((uint16_t)card->syscode[0] << 8) | card->syscode[1];

    return true;
}

static bool nfc_detect_vicinity(nfc_card_t *card)
{
    uint8_t id[8] = { 0 };

    if (!api[nfc_module].poll_vicinity ||
        !api[nfc_module].poll_vicinity(id)) {
        return false;
    }

    card->card_type = NFC_CARD_VICINITY;
    card->len = 8;
    memcpy(card->uid, id, 8);

    last_meta.atqa = 0;
    last_meta.sak = 0;
    last_meta.syscode = 0;

    return true;
}

static bool rf_field_on = false;

void nfc_rf_field(bool on)
{
    rf_field_on = on;
    if (api[nfc_module].rf_field) {
        api[nfc_module].rf_field(on);
    }
}

/* 射频场当前是否开着 (CardIO 模式靠它做到"只开一次, 之后常开") */
bool nfc_rf_field_on(void)
{
    return rf_field_on;
}

/* PN5180 的 SPI 时序, 只有它用得上 */
void nfc_set_spi_timing(uint32_t low_us, uint32_t high_us)
{
    pn5180_set_spi_timing(low_us, high_us);
}

void nfc_get_spi_timing(uint32_t *low_us, uint32_t *high_us)
{
    pn5180_get_spi_timing(low_us, high_us);
}

void nfc_set_rx_timeout(int ms)
{
    pn5180_set_rx_timeout(ms);
}

int nfc_get_rx_timeout(void)
{
    return pn5180_get_rx_timeout();
}

/* 记住上一次读到的卡型, 下一轮先试这种 —— FeliCa 卡不用每轮都先白试一遍
 * 14443A, PN5180 上这一下能省掉一整套 reset + 射频配置 + 寻卡 */
static nfc_card_type preferred_type = NFC_CARD_MIFARE;

static bool nfc_detect_any(nfc_card_t *card)
{
    switch (preferred_type) {
        case NFC_CARD_FELICA:
            return nfc_detect_felica(card) || nfc_detect_mifare(card) ||
                   nfc_detect_vicinity(card);
        case NFC_CARD_VICINITY:
            return nfc_detect_vicinity(card) || nfc_detect_mifare(card) ||
                   nfc_detect_felica(card);
        default:
            return nfc_detect_mifare(card) || nfc_detect_felica(card) ||
                   nfc_detect_vicinity(card);
    }
}

nfc_card_t nfc_detect_card()
{
    nfc_card_t card = { 0 };

    if (nfc_detect_any(&card)) {
        preferred_type = card.card_type;
        return card;
    }

    card.card_type = NFC_CARD_NONE;
    return card;
}

nfc_card_t nfc_detect_card_ex(bool mifare, bool felica, bool vicinity)
{
    nfc_card_t card = { 0 };

    if ((mifare && nfc_detect_mifare(&card))
        || (felica && nfc_detect_felica(&card))
        || (vicinity && nfc_detect_vicinity(&card))) {
        return card;
    }

    card.card_type = NFC_CARD_NONE;
    return card;
}

void display_card(const nfc_card_t *card)
{
    if (card->card_type != NFC_CARD_NONE) {
        if (card->card_type == NFC_CARD_MIFARE) {
            const char *name = nfc_lookup_14443a_type(last_meta.sak);
            printf("\nMifare (%s %04X:%02X):", name, last_meta.atqa, last_meta.sak);
        } else if (card->card_type == NFC_CARD_FELICA) {
            const char *name = nfc_lookup_felica_syscode(last_meta.syscode);
            printf("\nFeliCa (%s %04X):", name, last_meta.syscode);
        } else if (card->card_type == NFC_CARD_VICINITY) {
            printf("\nISO15693:");
        } else {
            printf("\n%s:", nfc_card_type_str(card->card_type));
        }

        for (int i = 0; i < card->len; i++) {
            printf(" %02X", card->uid[i]);
        }
    }
}

bool nfc_mifare_auth(const uint8_t uid[4], uint8_t block_id, uint8_t key_id, const uint8_t *key)
{
    if (!api[nfc_module].mifare_auth) {
        return false;
    }
    DEBUG("\nAuth block %d key %d %.6s [", block_id, key_id, key);
    for (int i = 0; i < 6; i++) {
        DEBUG(" %02X", key[i]);
    }
    DEBUG(" ]");
    return api[nfc_module].mifare_auth(uid, block_id, key_id, key);
}

bool nfc_mifare_read(uint8_t block_id, uint8_t block_data[16])
{
    if (!api[nfc_module].mifare_read) {
        return false;
    }

    return api[nfc_module].mifare_read(block_id, block_data);
}

bool nfc_felica_read(uint16_t svc_code, uint16_t block_id, uint8_t block_data[16])
{
    if (!api[nfc_module].felica_read) {
        return false;
    }

    return api[nfc_module].felica_read(svc_code, block_id, block_data);
}

void nfc_select(int phase)
{
    if (api[nfc_module].select) {
        api[nfc_module].select(phase);
    }
}

void nfc_deselect()
{
    if (api[nfc_module].deselect) {
        api[nfc_module].deselect();
    }
}

bool nfc_15693_read(const uint8_t uid[8], uint8_t block_id, uint8_t block_data[4])
{
    if (!api[nfc_module].iso15693_read) {
        return false;
    }

    return api[nfc_module].iso15693_read(uid, block_id, block_data);
}
