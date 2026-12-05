/*
 * NFC Operations
 * WHowe <github.com/whowechina>
 *
 */

#ifndef NFC_H
#define NFC_H

#include <stdint.h>
#include <stdbool.h>
#include "hardware/spi.h"

typedef enum {
    NFC_CARD_NONE = 0,
    NFC_CARD_MIFARE,
    NFC_CARD_FELICA,
    NFC_CARD_VICINITY,
} nfc_card_type;

const char *nfc_card_type_str(nfc_card_type card_type);

typedef void (*nfc_wait_loop_t)();
typedef struct {
    nfc_card_type card_type;
    uint16_t len;
    union {
        uint8_t uid[8];
        uint8_t idm[8];
    };
    uint8_t pmm[8];
    uint8_t syscode[2];
} nfc_card_t;

typedef struct {
    bool debug;
} nfc_runtime_t;

extern nfc_runtime_t nfc_runtime;

/* 只有 PN5180 (SPI) 一个模块了, 见 lib/pn5180.c */
bool nfc_init_spi(spi_inst_t *port, uint8_t miso, uint8_t sck, uint8_t mosi,
                  uint8_t rst, uint8_t nss, uint8_t busy);

/* PN5180 的 SPI 时序 (NSS 拉低/拉高后的等待, 微秒)。
 * 默认值是原版写死的 2ms / 3ms —— 每次 SPI 收发都空等这么久, 一次寻卡有十几次
 * 收发, 是读卡慢的主要来源。可用 "nfc spi <low> <high>" 命令现场调小。 */
#define NFC_SPI_LOW_WAIT_US_DEFAULT 2000
#define NFC_SPI_HIGH_WAIT_US_DEFAULT 3000
#define NFC_SPI_WAIT_US_MAX 20000
void nfc_set_spi_timing(uint32_t low_us, uint32_t high_us);
void nfc_get_spi_timing(uint32_t *low_us, uint32_t *high_us);

/*
 * 等卡响应的超时 (毫秒)。实体卡 1~2ms 就答得上来, 但手机/手表上的 FeliCa
 * (HCE 模拟) 要几毫秒到几十毫秒才醒 —— 这个值太小会读不到手机卡。
 * 用 "nfc rx <ms>" 调整。
 */
#define NFC_RX_TIMEOUT_MS_DEFAULT 30
#define NFC_RX_TIMEOUT_MS_MIN 5
#define NFC_RX_TIMEOUT_MS_MAX 200
void nfc_set_rx_timeout(int ms);
int nfc_get_rx_timeout(void);

/* port and gpio should be initialized before attach */
void nfc_attach_spi(spi_inst_t *port, uint8_t rst, uint8_t nss, uint8_t busy);
/* nfc_init_spi() 里已经完成初始化, 不再需要单独调用 */


/* should be called only after init */
void nfc_set_wait_loop(nfc_wait_loop_t loop);

void nfc_rf_field(bool on);
/* 射频场是否开着 (CardIO 模式用它避免每个轮询周期反复开关场) */
bool nfc_rf_field_on(void);

nfc_card_t nfc_detect_card();
nfc_card_t nfc_detect_card_ex(bool mifare, bool felica, bool vicinity);

const char *nfc_lookup_14443a_type(uint8_t sak);
const char *nfc_lookup_felica_syscode(uint16_t syscode);

void display_card(const nfc_card_t *card);

const char *nfc_module_name();
const char *nfc_module_version();

bool nfc_mifare_auth(const uint8_t uid[4], uint8_t block_id, uint8_t key_id, const uint8_t *key);
bool nfc_mifare_read(uint8_t block_id, uint8_t block_data[16]);

bool nfc_felica_read(uint16_t svc_code, uint16_t block_id, uint8_t block_data[16]);

bool nfc_15693_read(const uint8_t uid[8], uint8_t block_id, uint8_t block_data[4]);

void nfc_select(int phase);
void nfc_deselect();

#endif
