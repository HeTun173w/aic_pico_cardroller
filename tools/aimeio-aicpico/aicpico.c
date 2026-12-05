/*
 * aicpico.dll —— 给 segatools 用的 AimeIO 读卡器驱动
 *
 * 实现 segatools 的 AimeIO 接口 (aime_io_*)，内部通过 AIC Pico 的 **HID 接口**
 * (固件里的 "aimehid"，vendor usage page 0xFF00 / usage 0x02) 说 AIME 协议
 * (就是固件 lib/aime.c 里那一套帧格式)。
 *
 * 相比 "[aime] enable=0 + 改 COM 口号" 的老办法，好处是：
 *   - 完全不占 COM 口，不用管游戏期望的 COM 口号
 *   - 支持热插拔（掉了自动重连）
 *   - 可以和回车刷卡共存（认不到 Pico 上的卡时，回退到 segatools 原来的行为）
 *   - 游戏下发的 LED 颜色会透传到 Pico 的灯带
 *
 * segatools.ini:
 *   [aimeio]
 *   path=aicpico.dll
 *   [aicpico]
 *   port=            ; 一般留空 (自动找那条 HID 接口)；也可以填裸的 HID 设备路径
 *
 * 编译：见同目录 build.ps1（MinGW-w64: gcc -shared ... -lsetupapi -lhid）
 */

#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <initguid.h>
#include <devguid.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aimeio.h"

/* 编译期自检: 确保用的是 segatools 官方那份 AimeIO 头文件 */
#if !defined(AIMEO_API_VERSION_EXPECTED)
#define AIMEO_API_VERSION_EXPECTED 0x0100
#endif

/* ------------------------------------------------------------------ 协议 */

#define SYNC 0xE0        /* 帧同步字节 */
#define ESC  0xD0        /* 转义字节: 后面跟 (原字节 + 1) */

#define CMD_START_POLLING 0x40
#define CMD_STOP_POLLING  0x41
#define CMD_CARD_DETECT   0x42
#define CMD_EXT_BOARD_LED_RGB 0x81

#define CARD_TYPE_MIFARE 0x10
#define CARD_TYPE_FELICA 0x20
#define CARD_TYPE_VICINITY 0x30

#define TX_MAX 300

static uint8_t tx_seq;

/* 组帧: len, addr, seq, cmd, payload_len, payload..., checksum */
static int build_frame(uint8_t cmd, const uint8_t *payload, int plen, uint8_t *out)
{
    int len = 6 + plen;
    out[0] = (uint8_t)len;
    out[1] = 0x00;              /* addr: 读卡器固定 00 */
    out[2] = tx_seq++;
    out[3] = cmd;
    out[4] = (uint8_t)plen;
    if (plen > 0 && payload) {
        memcpy(out + 5, payload, plen);
    }

    uint8_t sum = 0;
    for (int i = 0; i < len; i++) {
        sum += out[i];
    }
    out[len] = sum;             /* 校验和: len..payload 之和 */

    return len + 1;             /* 含校验和的长度 */
}

/* 把帧打成线缆字节: 前面加同步头, 逐字节转义 */
static int frame_to_wire(const uint8_t *frame, int len, uint8_t *wire)
{
    int n = 0;
    wire[n++] = SYNC;
    for (int i = 0; i < len; i++) {
        uint8_t c = frame[i];
        if (c == SYNC || c == ESC) {
            wire[n++] = ESC;
            c--;
        }
        wire[n++] = c;
    }
    return n;
}

/* 收到的字节流解析器 (和固件 aime_feed 对称) */
struct rx_ctx {
    int state;        /* 0=等同步 1=收数据 2=等校验和 */
    int len;
    bool escaping;
    uint8_t buf[260];
    uint8_t sum;
};

static void rx_reset(struct rx_ctx *ctx)
{
    ctx->state = 0;
    ctx->len = 0;
    ctx->escaping = false;
    ctx->sum = 0;
}

/* 返回 true 表示凑齐了一整帧 (放在 ctx->buf, 长度 ctx->len, 校验已通过) */
static bool rx_feed(struct rx_ctx *ctx, uint8_t c)
{
    if (c == SYNC) {
        ctx->state = 1;
        ctx->len = 0;
        ctx->sum = 0;
        ctx->escaping = false;
        return false;
    }

    if (ctx->state == 0) {
        return false;
    }

    if (c == ESC) {
        ctx->escaping = true;
        return false;
    }

    if (ctx->escaping) {
        c++;
        ctx->escaping = false;
    }

    if (ctx->state == 2) {
        /* 这一字节是校验和 */
        bool ok = (ctx->sum == c);
        ctx->state = 0;
        return ok;
    }

    if (ctx->len >= (int)sizeof(ctx->buf)) {
        rx_reset(ctx);
        return false;
    }

    ctx->buf[ctx->len++] = c;
    ctx->sum += c;

    /* 头一个字节就是整帧长度, 到齐了就开始等校验和 */
    if (ctx->len == 1) {
        if (ctx->buf[0] < 6) {
            rx_reset(ctx);
        }
        return false;
    }
    if (ctx->len == ctx->buf[0]) {
        ctx->state = 2;
    }
    return false;
}

/* ------------------------------------------------------------- 串口与状态 */

static CRITICAL_SECTION lock;
static bool lock_ready;

static HANDLE port = INVALID_HANDLE_VALUE;
static wchar_t ini_path[MAX_PATH] = L".\\segatools.ini";
static wchar_t forced_port[64];        /* [aicpico] port= 指定的串口 */
static wchar_t log_path[MAX_PATH];     /* DLL 同目录的 aicpico.log */

struct card_state {
    bool mifare;
    bool felica;
    uint8_t mifare_uid[8];
    int mifare_len;
    uint8_t felica_idm[8];
};

static struct card_state shared_card;  /* 由 worker 线程更新, 加锁读 */
static uint32_t led_setting;
static bool led_dirty;

/* 回退用的配置 (和 segatools 自带的 aimeio 一样) */
static wchar_t cfg_aime_path[MAX_PATH];
static wchar_t cfg_felica_path[MAX_PATH];
static bool cfg_felica_gen;
static uint8_t cfg_scan_key;

static void dbg(const char *fmt, ...)
{
    /*
     * 同时写 DebugView (segatools 会显示) 和 DLL 同目录的 aicpico.log。
     *
     * 日志故意用纯 Win32 API (CreateFileW/WriteFile) 而不是 C 运行时的文件函数:
     * 后者会把 UCRT 的私有 API 集 (api-ms-win-crt-private-l1-1-0.dll) 拖进导入表,
     * 而那个 DLL 在很多 Windows 上并不存在 —— 结果 LoadLibrary 直接失败
     * (ERROR_MOD_NOT_FOUND 0x7e), 游戏里就只看到"加载 IO DLL 失败"。
     */
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    OutputDebugStringA(buf);

    if (log_path[0]) {
        HANDLE f = CreateFileW(log_path, FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            SYSTEMTIME st;
            char line[640];
            DWORD written = 0;
            int n;

            GetLocalTime(&st);
            n = snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d] %s",
                         st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);
            if (n > 0) {
                WriteFile(f, line, (DWORD)n, &written, NULL);
            }
            CloseHandle(f);
        }
    }
}

/* 从 "[aimeio] path=aicpico.dll" 这一行反推 ini 路径: 简化处理, 直接用当前目录 */
static void config_read(void)
{
    GetPrivateProfileStringW(L"aicpico", L"port", L"", forced_port, 64, ini_path);

    GetPrivateProfileStringW(L"aime", L"aimePath", L"DEVICE\\aime.txt",
                             cfg_aime_path, MAX_PATH, ini_path);
    GetPrivateProfileStringW(L"aime", L"felicaPath", L"DEVICE\\felica.txt",
                             cfg_felica_path, MAX_PATH, ini_path);
    cfg_felica_gen = GetPrivateProfileIntW(L"aime", L"felicaGen", 1, ini_path) != 0;
    cfg_scan_key = (uint8_t)GetPrivateProfileIntW(L"aime", L"scan", VK_RETURN, ini_path);
}

/* ------------------------------------------------------- HID 传输 */

/*
 * 不走 COM 口, 直接用 HID 跟读卡器说话 (固件里那条 "aimehid" 接口,
 * vendor usage page 0xFF00 / usage 0x02)。
 *
 * HID 报告是定长的, 而 AIME 帧长度不固定, 所以每个报告的第一字节是"本次有效
 * 数据长度", 后面才是数据 —— 两个方向都这样。Windows 的 WriteFile/ReadFile 会
 * 按报告的固定长度收发并补零, 没有这个长度字节就会往 AIME 字节流里注入垃圾。
 */

#define AIME_HID_VID 0xCAFF
#define AIME_HID_USAGE_PAGE 0xFF00
#define AIME_HID_USAGE 0x02
#define AIME_HID_REPORT_ID 2
#define AIME_HID_MAX_PAYLOAD 62     /* 报告里除"长度字节"外的数据上限 */

static HANDLE hid_read_event;
static HANDLE hid_write_event;
static OVERLAPPED hid_read_ov;
static uint8_t hid_read_buf[128];
static bool hid_read_pending;
static USHORT hid_out_report_len = 64;
static USHORT hid_in_report_len = 64;

/* 读请求还挂在设备上时先撤掉 */
static void cancel_pending_read(void)
{
    if (!hid_read_pending || (port == INVALID_HANDLE_VALUE)) {
        return;
    }

    CancelIoEx(port, &hid_read_ov);
    DWORD got = 0;
    GetOverlappedResult(port, &hid_read_ov, &got, TRUE);
    hid_read_pending = false;
}

/* 找带 vendor usage page 0xFF00 / usage 0x02 的那条 HID 接口 */
static bool find_hid_path(wchar_t *out, size_t out_chars)
{
    GUID guid;
    HidD_GetHidGuid(&guid);

    HDEVINFO devs = SetupDiGetClassDevsW(&guid, NULL, NULL,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs == INVALID_HANDLE_VALUE) {
        dbg("aicpico: SetupDiGetClassDevs 失败 (err %lu)\n", GetLastError());
        return false;
    }

    bool found = false;
    int seen = 0;
    int caff = 0;

    for (DWORD i = 0; !found; i++) {
        SP_DEVICE_INTERFACE_DATA ifd;
        memset(&ifd, 0, sizeof(ifd));
        ifd.cbSize = sizeof(ifd);
        if (!SetupDiEnumDeviceInterfaces(devs, NULL, &guid, i, &ifd)) {
            break;
        }
        seen++;

        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(devs, &ifd, NULL, 0, &need, NULL);
        if ((need == 0) || (need > 4096)) {
            continue;
        }

        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = malloc(need);
        if (!detail) {
            break;
        }
        memset(detail, 0, need);
        detail->cbSize = sizeof(*detail);

        if (SetupDiGetDeviceInterfaceDetailW(devs, &ifd, detail, need, NULL, NULL)) {
            HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                   OPEN_EXISTING, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                HIDD_ATTRIBUTES attr;
                attr.Size = sizeof(attr);
                if (HidD_GetAttributes(h, &attr) && (attr.VendorID == AIME_HID_VID)) {
                    caff++;
                    PHIDP_PREPARSED_DATA pp = NULL;
                    HIDP_CAPS caps;
                    if (HidD_GetPreparsedData(h, &pp)) {
                        if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                            dbg("aicpico: 候选 HID usage page %04X usage %02X "
                                "(in %u / out %u)\n",
                                caps.UsagePage, caps.Usage,
                                (unsigned)caps.InputReportByteLength,
                                (unsigned)caps.OutputReportByteLength);
                            if ((caps.UsagePage == AIME_HID_USAGE_PAGE) &&
                                (caps.Usage == AIME_HID_USAGE)) {
                                wcsncpy(out, detail->DevicePath, out_chars - 1);
                                out[out_chars - 1] = 0;
                                found = true;
                            }
                        }
                        HidD_FreePreparsedData(pp);
                    }
                }
                CloseHandle(h);
            }
        }
        free(detail);
    }

    SetupDiDestroyDeviceInfoList(devs);

    if (!found) {
        dbg("aicpico: 没找到 usage page %04X / usage %02X 的 HID 接口 "
            "(共 %d 个 HID 接口, 其中 CAFF 的 %d 个)\n",
            AIME_HID_USAGE_PAGE, AIME_HID_USAGE, seen, caff);
    }
    return found;
}

static bool open_port(void)
{
    wchar_t path[512] = { 0 };

    if (!find_hid_path(path, 512)) {
        /*
         * 自动查找失败才看 [aicpico] port=。
         * 注意: 串口版留下的 "port=COM7" 在这里是无效的 (那是串口不是 HID 路径),
         * 所以不能反过来"优先用 port=" —— 否则老配置会让 DLL 永远连不上。
         */
        if (forced_port[0]) {
            dbg("aicpico: 自动查找失败, 改用 port=%S (必须是 HID 设备路径)\n",
                forced_port);
            wcsncpy(path, forced_port, 511);
            path[511] = 0;
        } else {
            return false;
        }
    }

    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        dbg("aicpico: CreateFile(overlapped) 失败 (err %lu)\n", GetLastError());
        return false;
    }

    PHIDP_PREPARSED_DATA pp = NULL;
    HIDP_CAPS caps;
    if (!HidD_GetPreparsedData(h, &pp) ||
        (HidP_GetCaps(pp, &caps) != HIDP_STATUS_SUCCESS)) {
        dbg("aicpico: 读 HID 报告描述符失败 (err %lu)\n", GetLastError());
        if (pp) {
            HidD_FreePreparsedData(pp);
        }
        CloseHandle(h);
        return false;
    }
    hid_out_report_len = caps.OutputReportByteLength;
    hid_in_report_len = caps.InputReportByteLength;
    HidD_FreePreparsedData(pp);

    if ((hid_out_report_len == 0) || (hid_out_report_len > sizeof(hid_read_buf))) {
        hid_out_report_len = 64;
    }
    if ((hid_in_report_len == 0) || (hid_in_report_len > sizeof(hid_read_buf))) {
        hid_in_report_len = 64;
    }

    if (!hid_read_event) {
        hid_read_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    if (!hid_write_event) {
        hid_write_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    if (!hid_read_event || !hid_write_event) {
        CloseHandle(h);
        return false;
    }
    hid_read_pending = false;

    port = h;
    dbg("aicpico: 已通过 HID 连接 (in %u / out %u bytes)\n",
        (unsigned)hid_in_report_len, (unsigned)hid_out_report_len);
    return true;
}

static void close_port(void)
{
    if (port != INVALID_HANDLE_VALUE) {
        cancel_pending_read();
        CloseHandle(port);
        port = INVALID_HANDLE_VALUE;
    }
}

/* 设备还在不在 */
static bool device_alive(void)
{
    HIDD_ATTRIBUTES attr;
    attr.Size = sizeof(attr);
    return (port != INVALID_HANDLE_VALUE) && HidD_GetAttributes(port, &attr);
}

/*
 * 读一个 HID 报告 (最多等 timeout_ms)。
 *   返回 >0 字节数, 0 超时 (读请求继续挂着, 下次接着等), <0 设备出错。
 */
static int hid_read_report(int timeout_ms)
{
    if (port == INVALID_HANDLE_VALUE) {
        return -1;
    }

    if (!hid_read_pending) {
        memset(&hid_read_ov, 0, sizeof(hid_read_ov));
        hid_read_ov.hEvent = hid_read_event;
        ResetEvent(hid_read_event);

        DWORD got = 0;
        if (ReadFile(port, hid_read_buf, hid_in_report_len, &got, &hid_read_ov)) {
            return (int)got;                    /* 立刻完成 */
        }
        if (GetLastError() != ERROR_IO_PENDING) {
            return -1;
        }
        hid_read_pending = true;
    }

    if (timeout_ms < 0) {
        timeout_ms = 0;
    }
    if (WaitForSingleObject(hid_read_event, (DWORD)timeout_ms) != WAIT_OBJECT_0) {
        return 0;                               /* 超时 */
    }

    DWORD got = 0;
    if (!GetOverlappedResult(port, &hid_read_ov, &got, FALSE)) {
        hid_read_pending = false;
        return -1;
    }
    hid_read_pending = false;
    return (int)got;
}

/* 把一个报告写下去: 先试控制传输 (HidD_SetOutputReport, 兼容性最好),
 * 不行再走中断 OUT 端点 (WriteFile)。 */
static bool hid_write_report(const uint8_t *report)
{
    if (HidD_SetOutputReport(port, (PVOID)report, hid_out_report_len)) {
        return true;
    }

    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = hid_write_event;
    ResetEvent(hid_write_event);

    DWORD written = 0;
    if (WriteFile(port, report, hid_out_report_len, &written, &ov)) {
        return true;
    }
    if (GetLastError() != ERROR_IO_PENDING) {
        dbg("aicpico: 写报告失败 (err %lu)\n", GetLastError());
        return false;
    }
    if (WaitForSingleObject(hid_write_event, 500) != WAIT_OBJECT_0) {
        CancelIoEx(port, &ov);
        return false;
    }
    if (!GetOverlappedResult(port, &ov, &written, FALSE)) {
        dbg("aicpico: 写报告超时/失败 (err %lu)\n", GetLastError());
        return false;
    }
    return true;
}

static void drain_rx(void)
{
    /* 报告是离散的: 把已经排队的读光就行 */
    while (hid_read_report(0) > 0) {
        /* 丢掉 */
    }
}

/* 发一帧出去 (可能拆成多个报告) */
static bool send_cmd(uint8_t cmd, const uint8_t *payload, int plen)
{
    uint8_t frame[TX_MAX];
    uint8_t wire[TX_MAX * 2];
    int flen = build_frame(cmd, payload, plen, frame);
    int wlen = frame_to_wire(frame, flen, wire);

    for (int off = 0; off < wlen; off += AIME_HID_MAX_PAYLOAD) {
        int len = wlen - off;
        if (len > AIME_HID_MAX_PAYLOAD) {
            len = AIME_HID_MAX_PAYLOAD;
        }

        uint8_t report[2 + AIME_HID_MAX_PAYLOAD];
        memset(report, 0, sizeof(report));
        report[0] = AIME_HID_REPORT_ID;
        report[1] = (uint8_t)len;
        memcpy(report + 2, wire + off, len);

        if (!hid_write_report(report)) {
            return false;
        }
    }
    return true;
}

/* 等一帧响应 (最多 timeout_ms) */
static bool read_response(struct rx_ctx *ctx, uint8_t *out, int *out_len, int timeout_ms)
{
    uint64_t deadline = GetTickCount64() + timeout_ms;

    for (;;) {
        int64_t remain = (int64_t)deadline - (int64_t)GetTickCount64();
        int got = hid_read_report(remain > 0 ? (int)remain : 0);

        if (got < 0) {
            dbg("aicpico: 读报告出错 (err %lu)\n", GetLastError());
            return false;
        }

        if (got > 0) {
            static int logged;
            int off = (hid_read_buf[0] == AIME_HID_REPORT_ID) ? 1 : 0;
            if (logged < 5) {
                logged++;
                dbg("aicpico: 收到 %d 字节报告, 首字节 %02X (跳过 %d)\n",
                    got, hid_read_buf[0], off);
            }
            if (got > off) {
                int len = hid_read_buf[off];
                if (len > got - off - 1) {
                    len = got - off - 1;
                }
                for (int i = 0; i < len; i++) {
                    if (rx_feed(ctx, hid_read_buf[off + 1 + i])) {
                        memcpy(out, ctx->buf, ctx->len);
                        *out_len = ctx->len;
                        return true;
                    }
                }
            }
        }

        if (GetTickCount64() >= deadline) {
            return false;
        }
    }
}

/* --------------------------------------------------- 卡号格式 (与固件一致) */

/*
 * AIME 的 "classic Aime" 卡号是 10 字节, 而且必须是 **BCD** —— segatools 那边
 * (iccard/aime.c: aime_card_populate) 会逐字节检查 nibble 是否 <= 9, 因为它要把
 * 这串数字写进模拟 Mifare 卡的第 2 块 (真卡上印的 20 位卡号)。直接把 UID 的
 * 十六进制塞进去会被 segatools 以 "LUID must be binary-coded decimal" 拒掉。
 *
 * 做法: 把 UID 当成一个大整数, 转成 20 位十进制, 再按两位一字节打包成 BCD。
 * 同一张卡每次得到同一串数字, 所以服务器侧的账号是稳定的。
 */
static void make_aime_id(const struct card_state *c, uint8_t out[10])
{
    memset(out, 0, 10);

    if (c->mifare_len <= 0) {
        return;
    }

    unsigned long long v = 0;
    for (int i = 0; i < c->mifare_len && i < 8; i++) {
        v = (v << 8) | c->mifare_uid[i];
    }

    char dec[32];
    snprintf(dec, sizeof(dec), "%020llu", v);

    for (int i = 0; i < 10; i++) {
        int hi = dec[i * 2] - '0';
        int lo = dec[i * 2 + 1] - '0';
        out[i] = (uint8_t)((hi << 4) | lo);
    }
}

/* 把寻卡响应解成卡状态 (供 worker 线程与离线测试共用) */
static void decode_detect_response(const uint8_t *resp, int rlen, struct card_state *cs)
{
    memset(cs, 0, sizeof(*cs));

    /* resp: len, addr, seq, cmd, status, payload_len, payload... */
    if (rlen < 6 || resp[3] != CMD_CARD_DETECT || resp[4] != 0x00 || resp[5] < 1) {
        return;
    }

    const uint8_t *pl = resp + 6;
    int plen = resp[5];
    uint8_t count = pl[0];

    if (count != 1 || plen < 3) {
        return;
    }

    uint8_t type = pl[1];
    uint8_t idlen = pl[2];

    if (type == CARD_TYPE_MIFARE && plen >= 3 + idlen && idlen <= 8) {
        cs->mifare = true;
        cs->mifare_len = idlen;
        memcpy(cs->mifare_uid, pl + 3, idlen);
    } else if (type == CARD_TYPE_FELICA && plen >= 3 + 16) {
        cs->felica = true;
        memcpy(cs->felica_idm, pl + 3, 8);
    } else if (type == CARD_TYPE_VICINITY && plen >= 3 + 8) {
        /* 15693 也按 classic Aime 上报: 01 + UID 后 7 字节 */
        cs->mifare = true;
        cs->mifare_len = 7;
        memcpy(cs->mifare_uid, pl + 3 + 1, 7);
    }
}

/* ------------------------------------------------------------------ 线程 */

static HANDLE worker;
static volatile LONG worker_stop;

static DWORD WINAPI worker_main(LPVOID param)
{
    (void)param;
    struct rx_ctx rx;
    rx_reset(&rx);

    uint64_t next_reopen = 0;

    while (!worker_stop) {
        if (port == INVALID_HANDLE_VALUE) {
            if (GetTickCount64() >= next_reopen) {
                if (!open_port()) {
                    next_reopen = GetTickCount64() + 1000;   /* 每秒找一次 */
                } else {
                    rx_reset(&rx);
                    /* 开射频场开始轮询 */
                    uint8_t p = 0x03;
                    send_cmd(CMD_START_POLLING, &p, 1);
                    Sleep(20);
                    drain_rx();
                    rx_reset(&rx);
                }
            }
            Sleep(50);
            continue;
        }

        /* 有灯色要下发就优先发 (游戏切状态时会调) */
        if (led_dirty) {
            uint32_t color;
            EnterCriticalSection(&lock);
            color = led_setting;
            led_dirty = false;
            LeaveCriticalSection(&lock);

            uint8_t p[3] = { (uint8_t)(color >> 16), (uint8_t)(color >> 8), (uint8_t)color };
            if (!send_cmd(CMD_EXT_BOARD_LED_RGB, p, 3)) {
                close_port();
                continue;
            }
            /* 固件会回一个空响应, 丢掉即可 */
            uint8_t resp[260];
            int rlen = 0;
            read_response(&rx, resp, &rlen, 20);
        }

        /* 寻卡 */
        drain_rx();
        rx_reset(&rx);
        if (!send_cmd(CMD_CARD_DETECT, NULL, 0)) {
            close_port();
            continue;
        }

        uint8_t resp[260];
        int rlen = 0;
        struct card_state cs;

        /*
         * 等卡响应最多 300ms: 固件一次寻卡要 100~200ms (默认 SPI 时序下更久),
         * 原来只等 40ms 会每次都超时, 于是每 3ms 就重发一次请求 —— 固件那边
         * 请求堆积、响应被拖到秒级, 游戏自然读不到卡。
         */
        if (read_response(&rx, resp, &rlen, 300)) {
            decode_detect_response(resp, rlen, &cs);
        } else {
            memset(&cs, 0, sizeof(cs));
            /* 没等到响应: 可能设备被拔了 */
            if (!device_alive()) {
                close_port();
                continue;
            }
        }

        EnterCriticalSection(&lock);
        shared_card = cs;
        LeaveCriticalSection(&lock);

        /* 别刷太快: 固件一次寻卡要 100~200ms, 轮询间隔给足, 免得请求堆积 */
        Sleep(10);
    }

    close_port();
    return 0;
}

/* ------------------------------------------------------- 回车刷卡回退 */

static uint8_t fallback_aime_id[10];
static uint8_t fallback_felica_id[8];
static bool fallback_aime_present;
static bool fallback_felica_present;

static bool read_id_file(const wchar_t *path, uint8_t *bytes, size_t nbytes)
{
    FILE *f = _wfopen(path, L"r");
    if (!f) {
        return false;
    }
    memset(bytes, 0, nbytes);
    for (size_t i = 0; i < nbytes; i++) {
        int byte = 0;
        if (fscanf(f, "%02x ", &byte) != 1) {
            fclose(f);
            return false;
        }
        bytes[i] = (uint8_t)byte;
    }
    fclose(f);
    return true;
}

static bool generate_felica(const wchar_t *path, uint8_t *bytes, size_t nbytes)
{
    srand((unsigned)time(NULL));
    for (size_t i = 0; i < nbytes; i++) {
        bytes[i] = (uint8_t)rand();
    }
    bytes[0] &= 0x0F;

    FILE *f = _wfopen(path, L"w");
    if (!f) {
        return false;
    }
    for (size_t i = 0; i < nbytes; i++) {
        fprintf(f, "%02X", bytes[i]);
    }
    fprintf(f, "\n");
    fclose(f);
    return true;
}

static void fallback_poll(void)
{
    fallback_aime_present = false;
    fallback_felica_present = false;

    if (!(GetAsyncKeyState(cfg_scan_key) & 0x8000)) {
        return;
    }
    if (read_id_file(cfg_aime_path, fallback_aime_id, sizeof(fallback_aime_id))) {
        fallback_aime_present = true;
        return;
    }
    if (read_id_file(cfg_felica_path, fallback_felica_id, sizeof(fallback_felica_id))) {
        fallback_felica_present = true;
        return;
    }
    if (cfg_felica_gen &&
        generate_felica(cfg_felica_path, fallback_felica_id, sizeof(fallback_felica_id))) {
        fallback_felica_present = true;
    }
}

/* ------------------------------------------------------------ 导出接口 */

uint16_t aime_io_get_api_version(void)
{
    return 0x0100;
}

HRESULT aime_io_init(void)
{
    InitializeCriticalSection(&lock);
    lock_ready = true;

    port = INVALID_HANDLE_VALUE;
    config_read();

    if (forced_port[0]) {
        dbg("aicpico: [aicpico] port=%S\n", forced_port);
    }

    worker = CreateThread(NULL, 0, worker_main, NULL, 0, NULL);
    if (worker == NULL) {
        dbg("aicpico: 无法创建轮询线程\n");
        return E_FAIL;
    }

    return S_OK;
}

HRESULT aime_io_nfc_poll(uint8_t unit_no)
{
    if (unit_no != 0) {
        return S_OK;
    }

    struct card_state cs;
    EnterCriticalSection(&lock);
    cs = shared_card;
    LeaveCriticalSection(&lock);

    if (!cs.mifare && !cs.felica) {
        fallback_poll();
    } else {
        fallback_aime_present = false;
        fallback_felica_present = false;
    }

    return S_OK;
}

HRESULT aime_io_nfc_get_aime_id(uint8_t unit_no, uint8_t *luid, size_t luid_size)
{
    if (unit_no != 0 || luid == NULL) {
        return S_FALSE;
    }

    struct card_state cs;
    EnterCriticalSection(&lock);
    cs = shared_card;
    LeaveCriticalSection(&lock);

    if (cs.mifare) {
        uint8_t id[10];
        make_aime_id(&cs, id);
        memcpy(luid, id, luid_size < 10 ? luid_size : 10);
        return S_OK;
    }
    if (fallback_aime_present) {
        memcpy(luid, fallback_aime_id, luid_size < 10 ? luid_size : 10);
        return S_OK;
    }

    return S_FALSE;
}

HRESULT aime_io_nfc_get_felica_id(uint8_t unit_no, uint64_t *idm)
{
    if (unit_no != 0 || idm == NULL) {
        return S_FALSE;
    }

    struct card_state cs;
    EnterCriticalSection(&lock);
    cs = shared_card;
    LeaveCriticalSection(&lock);

    uint8_t bytes[8];
    bool have = false;

    if (cs.felica) {
        memcpy(bytes, cs.felica_idm, 8);
        have = true;
    } else if (fallback_felica_present) {
        memcpy(bytes, fallback_felica_id, 8);
        have = true;
    }

    if (!have) {
        return S_FALSE;
    }

    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v = (v << 8) | bytes[i];
    }
    *idm = v;
    return S_OK;
}

void aime_io_led_set_color(uint8_t unit_no, uint8_t r, uint8_t g, uint8_t b)
{
    if (unit_no != 0 || !lock_ready) {
        return;
    }
    EnterCriticalSection(&lock);
    led_setting = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    led_dirty = true;
    LeaveCriticalSection(&lock);
}

/* ------------------------------------------------------------ DLL 生命周期 */

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved)
{
    (void)reserved;

    if (reason == DLL_PROCESS_ATTACH) {
        /* 日志写在 DLL 同目录 (也就是游戏目录)。这里只用 Win32 API, 不碰 CRT 的
         * 文件函数, 免得把 UCRT 私有 API 拉进导入表导致整个 DLL 加载失败。 */
        wchar_t path[MAX_PATH];
        if (GetModuleFileNameW(self, path, MAX_PATH)) {
            wchar_t *slash = wcsrchr(path, L'\\');
            if (slash) {
                slash[1] = 0;
                lstrcpynW(log_path, path, MAX_PATH - 16);
                lstrcatW(log_path, L"aicpico.log");
            }
        }
    }

    if (reason == DLL_PROCESS_DETACH) {
        worker_stop = 1;
        if (worker) {
            WaitForSingleObject(worker, 200);
            CloseHandle(worker);
            worker = NULL;
        }
        close_port();
        if (lock_ready) {
            DeleteCriticalSection(&lock);
            lock_ready = false;
        }
    }

    return TRUE;
}
