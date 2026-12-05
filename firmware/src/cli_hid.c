/*
 * CLI over HID —— 见 cli_hid.h
 */

#include <string.h>

#include "pico/stdlib.h"
#include "pico/stdio/driver.h"

#include "tusb.h"

#include "usb_descriptors.h"
#include "cli_hid.h"

/* 输出环形缓冲: printf 的东西先攒着, 等主机来取 */
#define OUT_BUF_SIZE 2048
static char out_buf[OUT_BUF_SIZE];
static volatile int out_head;
static volatile int out_tail;

/* 输入环形缓冲: 主机发来的字节 */
#define IN_BUF_SIZE 512
static char in_buf[IN_BUF_SIZE];
static volatile int in_head;
static volatile int in_tail;

static volatile uint64_t last_rx_us;

/* 多久没收到主机数据就算断开 (网页那边会定期发个换行做心跳) */
#define CLI_HID_IDLE_US (10 * 1000000ULL)

static void out_chars(const char *buf, int len)
{
    for (int i = 0; i < len; i++) {
        int next = (out_head + 1) % OUT_BUF_SIZE;
        if (next == out_tail) {
            return;             /* 满了就丢, 不能阻塞 */
        }
        out_buf[out_head] = buf[i];
        out_head = next;
    }
}

static void out_flush(void)
{
    /* 不阻塞等待, 交给 cli_hid_task() */
}

static int in_chars(char *buf, int len)
{
    int count = 0;
    while ((count < len) && (in_tail != in_head)) {
        buf[count++] = in_buf[in_tail];
        in_tail = (in_tail + 1) % IN_BUF_SIZE;
    }
    return count;
}

static stdio_driver_t cli_hid_driver = {
    .out_chars = out_chars,
    .out_flush = out_flush,
    .in_chars = in_chars,
    .set_chars_available_callback = NULL,
    .next = NULL,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .last_ended_with_cr = false,
    .crlf_enabled = true,
#endif
};

void cli_hid_init(void)
{
    out_head = out_tail = 0;
    in_head = in_tail = 0;
    stdio_set_driver_enabled(&cli_hid_driver, true);
}

bool cli_hid_connected(void)
{
    return (time_us_64() - last_rx_us) < CLI_HID_IDLE_US;
}

void cli_hid_feed(const uint8_t *data, int len, uint8_t report_id)
{
    /*
     * 中断 OUT: report_id 传进来是 0, 而 buffer 第一字节才是真正的 report id,
     * 得先跳掉; 控制传输 (SET_REPORT) 那条路已经剥过了, 不能跳。
     */
    if ((report_id == 0) && (len > 0) && (data[0] == REPORT_ID_CLI)) {
        data++;
        len--;
    }

    if (len > CLI_HID_PAYLOAD) {
        len = CLI_HID_PAYLOAD;
    }

    for (int i = 0; i < len; i++) {
        /* 主机可能把报告补齐过, 尾部的 NUL 直接忽略 (命令行里没有 NUL) */
        if (data[i] == 0) {
            continue;
        }

        int next = (in_head + 1) % IN_BUF_SIZE;
        if (next == in_tail) {
            break;              /* 满了就丢 */
        }
        in_buf[in_head] = (char)data[i];
        in_head = next;
    }

    last_rx_us = time_us_64();
}

void cli_hid_task(void)
{
    /*
     * 报告 = [长度][文本...], 并且补齐到整长 63 字节 ——
     * Windows 的 HID 驱动会丢掉长度不足的输入报告, 所以不能只发实际用到的那几个字节。
     * 网页那边按第一个字节取有效长度。
     */
    static uint8_t report[CLI_HID_PAYLOAD];

    while (out_tail != out_head) {
        if (!tud_hid_n_ready(ITF_HID_CLI)) {
            return;
        }

        int len = 0;
        while ((len < CLI_HID_PAYLOAD - 1) && (out_tail != out_head)) {
            report[1 + len] = out_buf[out_tail];
            out_tail = (out_tail + 1) % OUT_BUF_SIZE;
            len++;
        }

        report[0] = (uint8_t)len;
        memset(report + 1 + len, 0, CLI_HID_PAYLOAD - 1 - len);

        tud_hid_n_report(ITF_HID_CLI, REPORT_ID_CLI, report, CLI_HID_PAYLOAD);
    }
}
