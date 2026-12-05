/*
 * AimeIO over HID
 *
 * 让 PC 侧的 AimeIO DLL 不走 COM 口, 直接用 HID 跟读卡器说话。
 * 走的还是同一套 AIME 协议字节流 (0xE0 同步 / 0xD0 转义 ...), 只是搬运工换成了 HID。
 *
 * HID 报告是定长的, 而 AIME 帧长度不固定, 所以每个报告第一个字节是"本次有效数据
 * 长度", 后面跟着数据 —— 两个方向都这样。Windows 那边 WriteFile/ReadFile 会按
 * 报告的固定长度收发并补零, 没有这个长度字节就会往流里注入垃圾。
 */

#ifndef AIME_HID_H
#define AIME_HID_H

#include <stdbool.h>
#include <stdint.h>

void aime_hid_init(void);

/* 主循环里调用: 把待发的 AIME 响应推给主机 */
void aime_hid_task(void);

/* 主机最近有没有在跟我们说话 */
bool aime_hid_connected(void);

/* 取走主机发来的 AIME 字节 (给 main.c 的读卡器输入用), 返回取到的字节数 */
int aime_hid_read(uint8_t *buf, int len);

/* 把 AIME 响应字节放进发送队列 (aime 的输出回调会调它) */
void aime_hid_write(const uint8_t *buf, int len);

/* TinyUSB 收到 HID OUT 报告时调用。
 * 注意: 中断 OUT 这条路 TinyUSB 不会剥掉 report id, 所以 buffer 第一字节就是它;
 * report_id 参数在这条路上恒为 0 (见 tusb hid_device.c), 靠这点区分。 */
void aime_hid_feed(const uint8_t *data, int len, uint8_t report_id);

/* 诊断计数 (rx 报告数/字节数, tx 报告数/字节数), 给 display 用 */
void aime_hid_stats(uint32_t *rx_reports, uint32_t *rx_bytes,
                    uint32_t *tx_reports, uint32_t *tx_bytes);

#endif
