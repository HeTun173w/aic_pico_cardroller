/*
 * CLI over HID
 *
 * 把 CLI 的输入输出挂到一条独立的 HID 接口上 (vendor-defined, usage page 0xFF00),
 * 这样网页可以用 WebHID 连, 不需要 COM 口。
 *
 * 做法是给 pico-sdk 的 stdio 加一个 driver:
 *   - out_chars() 把 printf 的输出塞进环形缓冲, cli_hid_task() 再推到 HID IN 报告
 *   - in_chars()  把主机通过 HID OUT 报告发来的字节交给 CLI
 * CLI 本身 (cli.c) 不用改, CDC 那条路也照旧可用。
 */

#ifndef CLI_HID_H
#define CLI_HID_H

#include <stdbool.h>
#include <stdint.h>

void cli_hid_init(void);

/* 主循环里调用: 把待发输出推给主机 */
void cli_hid_task(void);

/* 主机最近有没有在跟我们说话 (用来决定 CLI 要不要跑起来) */
bool cli_hid_connected(void);

/* TinyUSB 收到 HID OUT 报告时调用。
 * 注意: 中断 OUT 这条路 TinyUSB 不会剥掉 report id, 所以 buffer 第一字节就是它;
 * report_id 参数在这条路上恒为 0 (见 tusb hid_device.c), 靠这点区分。 */
void cli_hid_feed(const uint8_t *data, int len, uint8_t report_id);

#endif
