/*
 * AimeIO over HID —— 见 aime_hid.h
 */

#include <string.h>

#include "pico/stdlib.h"

#include "tusb.h"

#include "usb_descriptors.h"
#include "aime_hid.h"

/* AIME 响应攒在这里, 等主机来取 */
#define AIME_OUT_SIZE 1024
static uint8_t out_buf[AIME_OUT_SIZE];
static volatile int out_head;
static volatile int out_tail;

/* 主机发来的 AIME 请求 */
#define AIME_IN_SIZE 512
static uint8_t in_buf[AIME_IN_SIZE];
static volatile int in_head;
static volatile int in_tail;

static volatile uint64_t last_rx_us;

/* 诊断计数: 有没有收到主机的报告 / 有没有把响应发出去 */
static volatile uint32_t rx_reports, rx_bytes, tx_reports, tx_bytes;

void aime_hid_stats(uint32_t *rx_r, uint32_t *rx_b, uint32_t *tx_r, uint32_t *tx_b)
{
    if (rx_r) *rx_r = rx_reports;
    if (rx_b) *rx_b = rx_bytes;
    if (tx_r) *tx_r = tx_reports;
    if (tx_b) *tx_b = tx_bytes;
}

#define AIME_HID_IDLE_US (15 * 1000000ULL)

void aime_hid_init(void)
{
    out_head = out_tail = 0;
    in_head = in_tail = 0;
}

bool aime_hid_connected(void)
{
    return (time_us_64() - last_rx_us) < AIME_HID_IDLE_US;
}

void aime_hid_write(const uint8_t *buf, int len)
{
    tx_bytes += len;

    for (int i = 0; i < len; i++) {
        int next = (out_head + 1) % AIME_OUT_SIZE;
        if (next == out_tail) {
            return;             /* 满了就丢 */
        }
        out_buf[out_head] = buf[i];
        out_head = next;
    }
}

int aime_hid_read(uint8_t *buf, int len)
{
    int count = 0;
    while ((count < len) && (in_tail != in_head)) {
        buf[count++] = in_buf[in_tail];
        in_tail = (in_tail + 1) % AIME_IN_SIZE;
    }
    return count;
}

void aime_hid_feed(const uint8_t *data, int len, uint8_t report_id)
{
    rx_reports++;

    /*
     * 中断 OUT: report_id 传进来是 0, buffer 第一字节才是真正的 report id, 要跳掉;
     * 控制传输那条路已经剥过, 不能跳。
     */
    if ((report_id == 0) && (len > 0) && (data[0] == REPORT_ID_AIME)) {
        data++;
        len--;
    }

    if (len < 1) {
        return;
    }

    int payload = data[0];              /* 第一个字节 = 有效长度 */
    if (payload > len - 1) {
        payload = len - 1;
    }
    if (payload <= 0) {
        return;
    }

    rx_bytes += payload;

    for (int i = 0; i < payload; i++) {
        int next = (in_head + 1) % AIME_IN_SIZE;
        if (next == in_tail) {
            break;
        }
        in_buf[in_head] = data[1 + i];
        in_head = next;
    }

    last_rx_us = time_us_64();
}

void aime_hid_task(void)
{
    /*
     * 报告 = [长度][数据...], 并且**必须补齐到整长 63 字节**。
     *
     * Windows 的 HID 驱动有一条硬规则: 输入报告长度必须正好等于报告描述符里声明
     * 的长度, 短报告会被**直接丢掉**。所以不能只发"实际用到的那几个字节" ——
     * 那正是之前"固件说发出去了 20 个报告, 但 PC 一个都收不到"的原因。
     * 有效长度由第一个字节告诉对方, 后面的补零没人看。
     */
    static uint8_t report[AIME_HID_PAYLOAD];

    while (out_tail != out_head) {
        if (!tud_hid_n_ready(ITF_HID_AIME)) {
            return;
        }

        int len = 0;
        while ((len < AIME_HID_PAYLOAD - 1) && (out_tail != out_head)) {
            report[1 + len] = out_buf[out_tail];
            out_tail = (out_tail + 1) % AIME_OUT_SIZE;
            len++;
        }

        report[0] = (uint8_t)len;
        memset(report + 1 + len, 0, AIME_HID_PAYLOAD - 1 - len);

        if (tud_hid_n_report(ITF_HID_AIME, REPORT_ID_AIME, report, AIME_HID_PAYLOAD)) {
            tx_reports++;
        }
    }
}
