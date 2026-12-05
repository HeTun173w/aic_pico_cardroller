/*
 * PN5180 NFC Reader
 * WHowe <github.com/whowechina>
 *
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "hardware/gpio.h"
#include "hardware/spi.h"

#include "nfc.h"
#include "pn5180.h"

#define DEBUG(...) { if (nfc_runtime.debug) printf(__VA_ARGS__); }

#define IO_TIMEOUT_US 1000
#define PN5180_I2C_ADDRESS 0x24

#define CMD_WRITE_REG 0x00
#define CMD_WRITE_REG_OR 0x01
#define CMD_WRITE_REG_AND 0x02
#define CMD_READ_REG 0x04
#define CMD_WRITE_EEPROM 0x06
#define CMD_READ_EEPROM 0x07
#define CMD_SEND_DATA 0x09
#define CMD_READ_DATA 0x0a
#define CMD_MIFARE_AUTHENTICATE 0x0c
#define CMD_LOAD_RF_CONFIG 0x11
#define CMD_RF_ON 0x16
#define CMD_RF_OFF 0x17
#define CMD_MIFARE_READ 0x30

static spi_inst_t *spi_port;
static uint8_t gpio_rst;
static uint8_t gpio_nss;
static uint8_t gpio_busy;
static uint8_t version[2];

static void gpio_uninit(uint8_t pin)
{
    gpio_set_function(pin, GPIO_FUNC_NULL);
    gpio_set_dir(pin, GPIO_IN);
    gpio_disable_pulls(pin);
}

bool pn5180_init(spi_inst_t *port, uint8_t rst, uint8_t nss, uint8_t busy)
{
    gpio_init(nss);
    gpio_set_dir(nss, GPIO_OUT);
    gpio_pull_up(nss);
    gpio_put(nss, 1);

    gpio_init(rst);
    gpio_set_dir(rst, GPIO_OUT);
    gpio_pull_up(rst);
    gpio_put(rst, 1);

    gpio_init(busy);
    gpio_set_dir(busy, GPIO_IN);
    gpio_pull_down(busy);

    spi_port = port;
    gpio_rst = rst;
    gpio_nss = nss;
    gpio_busy = busy;

    pn5180_read_eeprom(0x12, version, sizeof(version));

    if ((version[0] <= 15) && (version[1] >= 2) && (version[1] <= 15)) {
        return true;
    }

    gpio_uninit(nss);
    gpio_uninit(rst);
    gpio_uninit(busy);
    return false;
}

const char *pn5180_firmware_ver()
{
    static char ver_str[8];
    sprintf(ver_str, "%d.%d", version[1], version[0]);
    return ver_str;
}

static pn5180_wait_loop_t wait_loop = NULL;

static inline bool _wait_until(bool when_not_busy, uint32_t timeout_ms)
{
    uint64_t now = time_us_64();
    uint64_t timeout = now + (timeout_ms * 1000);
    uint64_t next_waitloop_time = now + 1000;

    while (time_us_64() <= timeout) {
        if (when_not_busy) {
            if (!gpio_get(gpio_busy)) {
                return true;
            }
        }
        sleep_us(10);
        if (time_us_64() >= next_waitloop_time) {
            if (wait_loop) {
                wait_loop();
            }
            next_waitloop_time += 1000;
        }
    }
    return false;
}

static inline bool wait_not_busy()
{
    return _wait_until(true, 100);
}

static inline void wait_ms(uint32_t time_ms)
{
    _wait_until(false, time_ms);
}

/*
 * NSS 拉低后 / 拉高后的等待时间。
 * 原版是写死的 2ms + 3ms —— 每次 SPI 收发都要空等 5ms, 而一次寻卡有十几次收发,
 * 一轮下来就是几十上百毫秒, 这才是"读卡慢"的大头。
 * 这些延时是为了迁就市面模块的时序问题而加的, 直接删掉有读不到卡的风险,
 * 所以做成可配置: 默认保持原值, 用户可以用 "nfc spi <low_us> <high_us>" 自己往下试。
 */
static uint32_t nss_low_wait_us = NFC_SPI_LOW_WAIT_US_DEFAULT;
static uint32_t nss_high_wait_us = NFC_SPI_HIGH_WAIT_US_DEFAULT;

void pn5180_set_spi_timing(uint32_t low_us, uint32_t high_us)
{
    nss_low_wait_us = low_us;
    nss_high_wait_us = high_us;
}

void pn5180_get_spi_timing(uint32_t *low_us, uint32_t *high_us)
{
    *low_us = nss_low_wait_us;
    *high_us = nss_high_wait_us;
}

static inline void delay_us_serviced(uint32_t us)
{
    uint64_t timeout = time_us_64() + us;
    uint64_t next_waitloop = time_us_64() + 1000;

    while (time_us_64() < timeout) {
        if (wait_loop && (time_us_64() >= next_waitloop)) {
            wait_loop();
            next_waitloop += 1000;
        }
        sleep_us(10);
    }
}

static inline bool begin_transmission()
{
    if (!wait_not_busy()) {
        return false;
    }
    gpio_put(gpio_nss, 0);
    delay_us_serviced(nss_low_wait_us);
    return true;
}

static inline void end_transmission()
{
    gpio_put(gpio_nss, 1);
    delay_us_serviced(nss_high_wait_us);
}

void pn5180_set_wait_loop(pn5180_wait_loop_t loop)
{
    wait_loop = loop;
}

static bool read_write(const void *data, uint8_t len, uint8_t *buf, uint8_t buf_len)
{
    if (!begin_transmission()) {
        return false;
    }

    spi_write_blocking(spi_port, data, len);
    end_transmission();

    if (!buf || (buf_len == 0)) {
        return true;
    }

    if (!begin_transmission()) {
        return false;
    }

    spi_read_blocking(spi_port, 0, buf, buf_len);
    end_transmission();

    return true;
}

static bool write_reg(uint8_t cmd, uint8_t reg, uint32_t v32)
{
    uint8_t buf[] = { cmd, reg, v32 & 0xff, (v32 >> 8) & 0xff,
                                (v32 >> 16) & 0xff, (v32 >> 24) & 0xff };
    return read_write(buf, sizeof(buf), NULL, 0);
}

void pn5180_write_reg(uint8_t reg, uint32_t v32)
{
    write_reg(CMD_WRITE_REG, reg, v32);
}

void pn5180_or_reg(uint8_t reg, uint32_t mask)
{
    write_reg(CMD_WRITE_REG_OR, reg, mask);
}

void pn5180_and_reg(uint8_t reg, uint32_t mask)
{
    write_reg(CMD_WRITE_REG_AND, reg, mask);
}

uint32_t pn5180_read_reg(uint8_t reg)
{
    uint8_t buf[] = { CMD_READ_REG, reg };
    uint8_t out[4];
    read_write(buf, sizeof(buf), out, sizeof(out));
    return out[0] | (out[1] << 8) | (out[2] << 16) | (out[3] << 24);
}

void pn5180_send_data(const uint8_t *data, uint8_t len, uint8_t last_bits)
{
    uint8_t buf[len + 2];
    buf[0] = CMD_SEND_DATA;
    buf[1] = last_bits;
    memmove(buf + 2, data, len);
    read_write(buf, sizeof(buf), NULL, 0);
}

/* 等卡响应的超时 (毫秒), 可用 "nfc rx <ms>" 调; 手机这类慢卡需要给足时间 */
static int rx_timeout_ms = NFC_RX_TIMEOUT_MS_DEFAULT;

void pn5180_set_rx_timeout(int ms)
{
    if (ms < NFC_RX_TIMEOUT_MS_MIN) {
        ms = NFC_RX_TIMEOUT_MS_MIN;
    }
    if (ms > NFC_RX_TIMEOUT_MS_MAX) {
        ms = NFC_RX_TIMEOUT_MS_MAX;
    }
    rx_timeout_ms = ms;
}

int pn5180_get_rx_timeout(void)
{
    return rx_timeout_ms;
}

/* FeliCa 的射频配置是否已经就绪 (手机需要连续的场, 不能每轮都复位重配) */
static bool felica_warm;

/* 已经双重校验过的卡: 同一张卡继续在读头上时就不必每轮再校验一遍 */
static uint8_t confirmed_idm[8];
static bool have_confirmed;

/*
 * 等"收到新数据"中断 (RX_IRQ = bit0), 最多 timeout_ms。
 *
 * 原版是"发完命令 sleep_ms(1) 然后直接读缓冲", 有两个问题:
 *   - 实体卡 1ms 内就答得上来, 但手机/手表上的 FeliCa (HCE 模拟) 要几毫秒到
 *     几十毫秒才醒, 固定 1ms 直接读空;
 *   - 读之前不看中断/RX 状态, 拿到的是上一轮的残留数据 (把 nfc spi 调小、
 *     SPI 变快之后, 原来那点隐含等待也没了)。
 */
static bool wait_rx_irq(int timeout_ms)
{
    uint64_t deadline = time_us_64() + (uint64_t)timeout_ms * 1000;
    uint64_t next_loop = time_us_64() + 1000;

    for (;;) {
        if ((pn5180_get_irq() & 0x01) != 0) {   /* RX_IRQ */
            return true;
        }
        if (time_us_64() >= deadline) {
            return false;
        }
        if (wait_loop && (time_us_64() >= next_loop)) {
            wait_loop();
            next_loop += 1000;
        }
        sleep_us(100);
    }
}

/* 发一条命令并等响应到齐: 返回 true 表示收到了正好 expect 个字节 */
static bool transceive(const uint8_t *cmd, uint8_t len, uint8_t last_bits, uint32_t expect)
{
    pn5180_clear_irq(0x000fffff);
    pn5180_send_data(cmd, len, last_bits);

    if (!wait_rx_irq(rx_timeout_ms)) {
        return false;
    }

    return (pn5180_get_rx() & 0x1ff) == expect;
}

/* 发命令并只等 RX 中断 (FeliCa 的响应自带长度字段, 不必再读一次 RX_STATUS) */
static bool send_wait_rx(const uint8_t *cmd, uint8_t len, uint8_t last_bits)
{
    pn5180_clear_irq(0x000fffff);
    pn5180_send_data(cmd, len, last_bits);
    return wait_rx_irq(rx_timeout_ms);
}

void pn5180_read_data(uint8_t *data, uint8_t len)
{
    uint8_t buf[] = { CMD_READ_DATA, 0x00 };
    read_write(buf, sizeof(buf), data, len);
}

void pn5180_read_eeprom(uint8_t addr, uint8_t *buf, uint8_t len)
{
    uint8_t cmd[3] = { CMD_READ_EEPROM, addr, len };
    read_write(cmd, sizeof(cmd), buf, len);
}

void pn5180_load_rf_config(uint8_t tx_cfg, uint8_t rx_cfg)
{
    uint8_t buf[] = { CMD_LOAD_RF_CONFIG, tx_cfg, rx_cfg};
    read_write(buf, sizeof(buf), NULL, 0);
}

void pn5180_rf_field(bool on)
{
    uint8_t buf[] = { on ? CMD_RF_ON : CMD_RF_OFF, 0 };
    read_write(buf, sizeof(buf), NULL, 0);
}

void pn5180_reset()
{
    gpio_put(gpio_rst, 0);
    sleep_us(20);
    gpio_put(gpio_rst, 1);
    sleep_ms(1);
    while ((pn5180_get_irq() & (1 << 2)) == 0) {
        if (wait_loop) {
            wait_loop();
        }
        sleep_ms(1);
    }

    pn5180_clear_irq(0xffffffff); // clear all flags
}

uint32_t pn5180_get_irq()
{
    return pn5180_read_reg(PN5180_REG_IRQ_STATUS);
}

void pn5180_clear_irq(uint32_t mask)
{
    pn5180_write_reg(PN5180_REG_IRQ_CLEAR, mask);
}

uint32_t pn5180_get_rx()
{
    return pn5180_read_reg(PN5180_REG_RX_STATUS);
}

static void rf_crc_off()
{
    pn5180_and_reg(PN5180_REG_CRC_TX_CONFIG, 0xfffffffe);
    pn5180_and_reg(PN5180_REG_CRC_RX_CONFIG, 0xfffffffe);
}

static void rf_crc_on()
{
    pn5180_or_reg(PN5180_REG_CRC_TX_CONFIG, 0x01);
    pn5180_or_reg(PN5180_REG_CRC_RX_CONFIG, 0x01);
}

static struct {
    uint8_t atqa[2];
    uint8_t buf[5];
    uint8_t sak;
    uint8_t uid[7];
    uint8_t len;
    bool ready;
} mi_poll;

static bool anti_collision(uint8_t code, uint8_t uid[5], uint8_t *sak)
{
    rf_crc_off();
    uint8_t cmd[7] = { code, 0x20 };
    if (!transceive(cmd, 2, 0, 5)) {
        return false;
    }
    pn5180_read_data(cmd + 2, 5); // uid
    memmove(uid, cmd + 2, 5);

    rf_crc_on();
    cmd[0] = code;
    cmd[1] = 0x70;
    if (!transceive(cmd, 7, 0, 1)) {
        return false;
    }
    pn5180_read_data(sak, 1); // sak
    return true;
}

static void poll_mifare_0()
{
    felica_warm = false;        /* 换了 14443A 的射频配置, FeliCa 那边不再"热" */
    pn5180_reset();
    pn5180_load_rf_config(0x00, 0x80);
    pn5180_rf_field(true);
    rf_crc_off();
}

static void poll_mifare_1()
{
    pn5180_and_reg(PN5180_REG_IRQ_CLEAR, 0x000fffff);
    pn5180_and_reg(PN5180_REG_SYSTEM_CONFIG, 0xfffffff8);
    pn5180_or_reg(PN5180_REG_SYSTEM_CONFIG, 0x03);

    mi_poll.len = 0;
    mi_poll.ready = true;

    uint8_t cmd[1] = {0x26};
    if (!transceive(cmd, 1, 7, 2)) {
        mi_poll.ready = false;
        return;
    }
    pn5180_read_data(mi_poll.atqa, 2);
}

static void poll_mifare_2()
{
    if (!mi_poll.ready) {
        return;
    }

    if (!anti_collision(0x93, mi_poll.buf, &mi_poll.sak)) {
        return;
    }

    mi_poll.len = 0;
    if ((mi_poll.sak & 0x04) == 0) {
        memmove(mi_poll.uid, mi_poll.buf, 4);
        mi_poll.len = 4;
    } else if (mi_poll.buf[0] == 0x88) {
        memmove(mi_poll.uid, mi_poll.buf + 1, 3);
        if (!anti_collision(0x95, mi_poll.buf, &mi_poll.sak)) {
            return;
        }
        if (mi_poll.sak != 0xff) {
            memmove(mi_poll.uid + 3, mi_poll.buf, 4);
            mi_poll.len = 7;
        }
    }
}

bool pn5180_poll_mifare(uint8_t uid[7], int *len, uint16_t *atqa, uint8_t *sak)
{
    poll_mifare_0();
    poll_mifare_1();
    poll_mifare_2();

    memcpy(uid, mi_poll.uid, mi_poll.len);
    *len = mi_poll.len;

    if ((*len > 0) && atqa && sak) {
        *atqa = ((uint16_t)mi_poll.atqa[1] << 8) | mi_poll.atqa[0];
        *sak = mi_poll.sak;
    }

    return *len > 0;
}

static uint8_t idm_cache[8] = {0};

bool pn5180_poll_felica(uint8_t uid[8], uint8_t pmm[8], uint8_t syscode[2], bool from_cache)
{
    /*
     * 只在"还没配好"或"上一轮没读到"时才复位重配。
     *
     * 原版每一轮寻卡都 pn5180_reset() + load_rf_config(), 射频场会断一次 ——
     * 实体卡无所谓, 但手机/手表上的 FeliCa 是 HCE 模拟的, 需要连续的场维持
     * NFC 握手, 每轮断一次就永远读不到。所以这里把"热路径"保持住。
     */
    if (!felica_warm) {
        pn5180_reset();
        pn5180_load_rf_config(0x09, 0x89);
        pn5180_rf_field(true);
        pn5180_and_reg(PN5180_REG_SYSTEM_CONFIG, 0xffffffbf);
        pn5180_or_reg(PN5180_REG_SYSTEM_CONFIG, 0x03);
        felica_warm = true;
    }

    uint8_t cmd[] = {0x06, 0x00, 0xff, 0xff, 0x01, 0x00};

    struct __attribute__((packed)) {
        uint8_t len;
        uint8_t cmd;
        uint8_t idm[8];
        uint8_t pmm[8];
        uint8_t syscode[2];
    } out = { 0 };

    if (!send_wait_rx(cmd, sizeof(cmd), 0x00)) {
        felica_warm = false;   /* 没答上来: 下一轮重新复位, 别把芯片留在怪状态 */
        have_confirmed = false;
        return false;
    }
    pn5180_read_data((uint8_t *)&out, sizeof(out));

    if ((out.len != sizeof(out)) || (out.cmd != 0x01)) {
        felica_warm = false;
        have_confirmed = false;
        return false;
    }

    /* 和上一轮已确认的卡一致 —— 就不用再做双重校验了 (省 5 次 SPI 收发) */
    bool same_as_confirmed = have_confirmed &&
                             (memcmp(confirmed_idm, out.idm, 8) == 0);

    memcpy(uid, out.idm, 8);
    memcpy(pmm, out.pmm, 8);
    memcpy(syscode, out.syscode, 2);

    if (!same_as_confirmed) {
        /*
         * 新卡 / 换卡了: 做一次双重校验 (防误读)。
         * 手机常常没法在极短时间内连答两次:
         *   第二次答得一样   -> 通过
         *   第二次答得不一样 -> 判为不稳定, 拒绝
         *   第二次干脆没答   -> 接受第一次 (手机的正常表现)
         */
        if (send_wait_rx(cmd, sizeof(cmd), 0x00)) {
            pn5180_read_data((uint8_t *)&out, sizeof(out));
            if ((out.len == sizeof(out)) && (out.cmd == 0x01) &&
                (memcmp(uid, out.idm, 8) != 0)) {
                felica_warm = false;
                have_confirmed = false;
                return false;
            }
        }
        memcpy(confirmed_idm, uid, 8);
        have_confirmed = true;
    }

    memcpy(idm_cache, uid, 8);
    return true;
}

bool pn5180_poll_vicinity(uint8_t uid[8])
{
    felica_warm = false;        /* 换了 15693 的射频配置 */
    pn5180_reset();
    pn5180_load_rf_config(0x0d, 0x8d);
    pn5180_rf_field(true);

    pn5180_clear_irq(0x0fffff);
    pn5180_and_reg(PN5180_REG_SYSTEM_CONFIG, 0xfffffff8);
    pn5180_or_reg(PN5180_REG_SYSTEM_CONFIG, 0x03);

    uint8_t cmd[] = {0x26, 0x01, 0x00};
    pn5180_send_data(cmd, 3, 0);

    sleep_ms(1);

    if ((pn5180_get_irq() & 0x4000) == 0) {
        pn5180_rf_field(false);
        return false;
    }

    while ((pn5180_get_irq() & 0x01) == 0) {
        if (wait_loop) {
            wait_loop();
        }
        sleep_ms(1);
    }

    int len = pn5180_get_rx() & 0x1ff;

    bool result = false;
    if (len == 10) {
        uint8_t id[10];
        pn5180_read_data(id, len);
        for (int i = 0; i < 8; i++) {
            uid[i] = id[9 - i]; // 15693 stores id in reversed byte order
        }
        result = true;
    }

    return result;
}

bool pn5180_mifare_auth(const uint8_t uid[4], uint8_t block_id, uint8_t key_id, const uint8_t key[6])
{
    static struct {
        uint32_t time;
        uint8_t uid[4];
        uint8_t key_id;
        uint8_t block_id;
        bool result;
    } cache = { 0 };

    uint32_t now = time_us_32();
    if ((now < cache.time + 1000000) &&
        (memcmp(cache.uid, uid, 4) == 0) &&
        (cache.key_id == key_id) &&
        (cache .block_id == block_id)) {
        cache.time = now;
        return cache.result;
    }

    cache.time = now;
    memcpy(cache.uid, uid, 4);
    cache.key_id = key_id;
    cache.block_id = block_id;
    cache.result = false;

    struct __attribute__((packed)) {
        uint8_t cmd;
        uint8_t key[6];
        uint8_t key_id;
        uint8_t block_id;
        uint8_t uid[4];
    } cmd = {
        .cmd = CMD_MIFARE_AUTHENTICATE,
        .key = { key[0], key[1], key[2], key[3], key[4], key[5] },
        .key_id = key_id ? 0x61 : 0x60,
        .block_id = block_id,
        .uid = { uid[0], uid[1], uid[2], uid[3] }
    };

    uint8_t response = 0;
    read_write(&cmd, sizeof(cmd), &response, 1);

    if ((response == 1) || (response == 2)) {
        DEBUG("\nPN5180 Mifare auth failed: %d, [%02x:%d]", response, cmd.key_id, cmd.block_id);
        return false;
    }

    uint8_t ignored[16];
    if (!pn5180_mifare_read((block_id & 0xfc) + 1, ignored)) {
        DEBUG("\nPN5180 Mifare auth check bad");
        return false;
    }

    cache.result = true;

    return true;
}

bool pn5180_mifare_read(uint8_t block_id, uint8_t block_data[16])
{
    static struct {
        uint8_t block_id;
        uint32_t time;
        uint8_t data[16];
    } cache[3] = { 0 };

    uint32_t now = time_us_32();

    if (block_id < 3) {
        if ((cache[block_id].block_id == block_id) &&
            (now < cache[block_id].time + 1000000)) {
            memcpy(block_data, cache[block_id].data, 16);
            cache[block_id].time = now;
            return true;
        }
    }

    uint8_t cmd[] = { CMD_MIFARE_READ, block_id };
    pn5180_send_data(cmd, sizeof(cmd), 0);

    wait_ms(5);

    uint16_t len = pn5180_get_rx() & 0x1ff;
    if (len != 16) {
        DEBUG("\nPN5180 Mifare read error (block %d): %d", block_id, len);
        return false;
    }

    pn5180_read_data(block_data, 16);

    if (block_id < 3) {
        memcpy(cache[block_id].data, block_data, 16);
        cache[block_id].block_id = block_id;
        cache[block_id].time = time_us_32();
    }

    return true;
}

bool pn5180_felica_read(uint16_t svc_code, uint16_t block_id, uint8_t block_data[16])
{
    uint8_t cmd[] = {0x10, 0x06,
                    idm_cache[0], idm_cache[1],
                    idm_cache[2], idm_cache[3],
                    idm_cache[4], idm_cache[5],
                    idm_cache[6], idm_cache[7],
                    0x01, svc_code & 0xff, svc_code >> 8,
                    0x01, block_id >> 8, block_id & 0xff};

	pn5180_send_data(cmd, sizeof(cmd), 0x00);
    sleep_ms(1);

    struct __attribute__((packed)) {
        uint8_t len;
        uint8_t cmd;
        uint8_t idm[8];
        uint16_t status;
        uint8_t block_num;
        uint8_t data[16];
    } out = { 0 };
    pn5180_read_data((uint8_t *)&out, sizeof(out));

    if ((out.len != sizeof(out)) || (out.cmd != 0x07) || (out.status != 0x00)) {
        DEBUG("\nPN5180 Felica read failed [%04x:%04x]", svc_code, block_id);
        memset(block_data, 0, 16);
        return false;
    }

    memcpy(block_data, out.data, 16);
    return true;
}

void pn5180_select(int phase)
{
    if (phase == 0) {
        poll_mifare_0();
    } else {
        poll_mifare_1();
    }
}

void pn5180_deselect()
{
    poll_mifare_2();
}

bool pn5180_15693_read(const uint8_t uid[8], uint8_t block_id, uint8_t block_data[4])
{
    uint8_t cmd[] = { 0x22, 0x20, uid[7], uid[6], uid[5], uid[4],
                      uid[3], uid[2], uid[1], uid[0], block_id } ;
    pn5180_send_data(cmd, sizeof(cmd), 0);

    wait_ms(5);

    uint32_t status = pn5180_get_irq();
    if (0 == (status & 0x4000)) {
        return false;
    }

    while (0 == (status & 0x01)) {
        wait_ms(5);
        status = pn5180_get_irq();
    }

    uint16_t len = pn5180_get_rx() & 0x1ff;

    uint8_t buf[5] = { 0 };

    if (len > sizeof(buf)) {
        return false;
    }

    pn5180_read_data(buf, len);
    if ((buf[0] & 0x01) != 0) {
        return false;
    }

    memcpy(block_data, buf + 1, 4);

    return true;
}
