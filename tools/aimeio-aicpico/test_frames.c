/*
 * 离线协议自检: 不接硬件, 只验证 aicpico.dll 的组帧/解帧与固件 lib/aime.c 一致。
 *
 *   test_frames gen   <detect|start|stop|version|led>   -> 打印要发出去的线缆字节(hex)
 *   test_frames parse <hex>                             -> 喂给 DLL 的解帧器, 打印解析结果
 *
 * 与 tools/aimeio-aicpico/test_protocol.py 配合使用。
 */
#include <stdio.h>
#include <string.h>

#include "aicpico.c"

static int hex2bin(const char *hex, uint8_t *out, int max)
{
    int n = 0;
    for (const char *p = hex; p[0] && p[1] && n < max; p += 2) {
        unsigned v = 0;
        if (sscanf(p, "%2x", &v) != 1) {
            break;
        }
        out[n++] = (uint8_t)v;
    }
    return n;
}

/*
 * 按游戏 (segatools) 的方式加载 aicpico.dll 并调用 AimeIO 接口。
 * 游戏里报的错在这里能拿到明文原因。
 *
 *   test_frames dll [DLL 路径] [秒数]
 */
static int test_dll(const wchar_t *path, int seconds)
{
    printf("== 按游戏的方式加载 DLL ==\n");
    printf("路径: %S\n", path);

    HMODULE h = LoadLibraryW(path);
    if (h == NULL) {
        DWORD e = GetLastError();
        printf("LoadLibrary 失败: 0x%lx\n", (unsigned long)e);
        switch (e) {
            case 126: printf("  126 = ERROR_MOD_NOT_FOUND  -> 依赖的 DLL 缺失\n"); break;
            case 193: printf("  193 = ERROR_BAD_EXE_FORMAT -> 位数不对! 游戏 32 位就必须用 32 位 DLL\n"); break;
            case 127: printf("  127 = ERROR_PROC_NOT_FOUND -> 依赖里缺导出函数\n"); break;
            case 5:   printf("  5   = ERROR_ACCESS_DENIED  -> 权限/被占用\n"); break;
            default: break;
        }
        return 1;
    }
    printf("LoadLibrary 成功\n");

    uint16_t (*get_version)(void) = (void *)GetProcAddress(h, "aime_io_get_api_version");
    HRESULT (*init)(void) = (void *)GetProcAddress(h, "aime_io_init");
    HRESULT (*poll)(uint8_t) = (void *)GetProcAddress(h, "aime_io_nfc_poll");
    HRESULT (*get_aime)(uint8_t, uint8_t *, size_t) = (void *)GetProcAddress(h, "aime_io_nfc_get_aime_id");
    HRESULT (*get_felica)(uint8_t, uint64_t *) = (void *)GetProcAddress(h, "aime_io_nfc_get_felica_id");
    void (*set_led)(uint8_t, uint8_t, uint8_t, uint8_t) = (void *)GetProcAddress(h, "aime_io_led_set_color");

    const char *names[] = { "aime_io_get_api_version", "aime_io_init", "aime_io_nfc_poll",
                            "aime_io_nfc_get_aime_id", "aime_io_nfc_get_felica_id",
                            "aime_io_led_set_color" };
    void *fns[] = { (void *)get_version, (void *)init, (void *)poll,
                    (void *)get_aime, (void *)get_felica, (void *)set_led };
    int missing = 0;
    for (int i = 0; i < 6; i++) {
        if (fns[i] == NULL) {
            printf("  缺少导出: %s\n", names[i]);
            missing++;
        }
    }
    if (missing) {
        FreeLibrary(h);
        return 1;
    }

    printf("API 版本: %04x (segatools 要求 < 0200)\n", get_version());
    printf("aime_io_init: 0x%08lx\n", (unsigned long)init());
    if (set_led) {
        set_led(0, 0x00, 0x80, 0x00);
    }

    int hits = 0;
    uint64_t deadline = GetTickCount64() + (uint64_t)seconds * 1000;
    while (GetTickCount64() < deadline) {
        if (poll(0) == S_OK) {
            uint8_t luid[10] = { 0 };
            uint64_t idm = 0;
            if (get_felica && (get_felica(0, &idm) == S_OK)) {
                printf("  FeliCa IDm = %016llx\n", (unsigned long long)idm);
                hits++;
            } else if (get_aime && (get_aime(0, luid, 10) == S_OK)) {
                printf("  Aime LUID = ");
                for (int i = 0; i < 10; i++) {
                    printf("%02x", luid[i]);
                }
                printf("\n");
                hits++;
            }
        }
        Sleep(50);
    }

    printf("== 轮询结束, 读到卡 %d 次 ==\n", hits);
    FreeLibrary(h);
    return 0;
}

/*
 * 接上硬件跑: 打开那条 AimeIO HID 接口, 开射频场, 连续寻卡几秒。
 * 不接游戏也能看出 HID 这条通不通。
 *
 *   test_frames hid [秒数]
 */
static int test_hid(int seconds)
{
    wcscpy(log_path, L"aicpico_test.log");
    _wremove(log_path);

    printf("== AimeIO over HID 自检 ==\n");
    fflush(stdout);

    if (!open_port()) {
        printf("打不开 HID 接口。看 aicpico_test.log 里的候选接口列表。\n");
        return 1;
    }

    struct rx_ctx rx;
    rx_reset(&rx);

    uint8_t p = 0x03;
    if (!send_cmd(CMD_START_POLLING, &p, 1)) {
        printf("发送 start polling 失败\n");
        close_port();
        return 1;
    }
    Sleep(50);
    drain_rx();
    rx_reset(&rx);

    uint32_t color = 0x00ff00;      /* 顺手点个绿灯, 证明 LED 通道也通 */
    uint8_t rgb[3] = { (uint8_t)(color >> 16), (uint8_t)(color >> 8), (uint8_t)color };
    send_cmd(CMD_EXT_BOARD_LED_RGB, rgb, 3);
    {
        uint8_t resp[260];
        int rlen = 0;
        read_response(&rx, resp, &rlen, 100);
    }

    int ok = 0;
    int rounds = 0;
    uint64_t deadline = GetTickCount64() + (uint64_t)seconds * 1000;

    while (GetTickCount64() < deadline) {
        drain_rx();
        rx_reset(&rx);

        if (!send_cmd(CMD_CARD_DETECT, NULL, 0)) {
            printf("发送寻卡失败 (设备掉了?)\n");
            break;
        }

        uint8_t resp[260];
        int rlen = 0;
        rounds++;

        if (read_response(&rx, resp, &rlen, 200)) {
            struct card_state cs;
            decode_detect_response(resp, rlen, &cs);

            if (cs.mifare) {
                printf("  读到卡: MIFARE len=%d uid=", cs.mifare_len);
                for (int i = 0; i < cs.mifare_len; i++) {
                    printf("%02x", cs.mifare_uid[i]);
                }
                uint8_t aid[10];
                make_aime_id(&cs, aid);
                printf("  aime_id=");
                for (int i = 0; i < 10; i++) {
                    printf("%02x", aid[i]);
                }
                printf("\n");
                ok++;
            } else if (cs.felica) {
                printf("  读到卡: FeliCa idm=");
                for (int i = 0; i < 8; i++) {
                    printf("%02x", cs.felica_idm[i]);
                }
                printf("\n");
                ok++;
            } else if (rounds % 50 == 1) {
                printf("  (还没卡, 已轮询 %d 次)\n", rounds);
            }
        } else if (rounds % 50 == 1) {
            printf("  第 %d 次寻卡没有响应\n", rounds);
        }

        Sleep(50);
    }

    printf("== 共轮询 %d 次, 读到卡 %d 次 ==\n", rounds, ok);
    close_port();
    return ok > 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if ((argc >= 2) && (strcmp(argv[1], "hid") == 0)) {
        return test_hid((argc >= 3) ? atoi(argv[2]) : 5);
    }

    if ((argc >= 2) && (strcmp(argv[1], "dll") == 0)) {
        wchar_t path[MAX_PATH] = L"aicpico.dll";
        int secs = 5;
        if (argc >= 3) {
            MultiByteToWideChar(CP_ACP, 0, argv[2], -1, path, MAX_PATH);
        }
        if (argc >= 4) {
            secs = atoi(argv[3]);
        }
        return test_dll(path, secs);
    }

    if (argc < 3) {
        fprintf(stderr, "usage: test_frames gen <cmd> | parse <hex> | hid [sec] | dll [path] [sec]\n");
        return 2;
    }

    if (strcmp(argv[1], "gen") == 0) {
        uint8_t frame[TX_MAX];
        uint8_t wire[TX_MAX * 2];
        int flen = 0;

        if (strcmp(argv[2], "detect") == 0) {
            flen = build_frame(CMD_CARD_DETECT, NULL, 0, frame);
        } else if (strcmp(argv[2], "start") == 0) {
            uint8_t p = 0x03;
            flen = build_frame(CMD_START_POLLING, &p, 1, frame);
        } else if (strcmp(argv[2], "stop") == 0) {
            flen = build_frame(CMD_STOP_POLLING, NULL, 0, frame);
        } else if (strcmp(argv[2], "version") == 0) {
            flen = build_frame(0x30, NULL, 0, frame);
        } else if (strcmp(argv[2], "led") == 0) {
            uint8_t p[3] = { 0x11, 0x22, 0x33 };
            flen = build_frame(CMD_EXT_BOARD_LED_RGB, p, 3, frame);
        } else {
            fprintf(stderr, "unknown cmd\n");
            return 2;
        }

        int wlen = frame_to_wire(frame, flen, wire);
        for (int i = 0; i < wlen; i++) {
            printf("%02x", wire[i]);
        }
        printf("\n");
        return 0;
    }

    if (strcmp(argv[1], "parse") == 0) {
        uint8_t bin[1024];
        int n = hex2bin(argv[2], bin, sizeof(bin));

        struct rx_ctx rx;
        rx_reset(&rx);
        for (int i = 0; i < n; i++) {
            if (rx_feed(&rx, bin[i])) {
                printf("cmd=%02x addr=%02x seq=%02x status=%02x plen=%d payload=",
                       rx.buf[3], rx.buf[1], rx.buf[2], rx.buf[4], rx.buf[5]);
                for (int j = 0; j < rx.buf[5]; j++) {
                    printf("%02x", rx.buf[6 + j]);
                }
                if (rx.buf[3] == CMD_CARD_DETECT) {
                    struct card_state cs;
                    decode_detect_response(rx.buf, rx.len, &cs);
                    printf(" | card=");
                    if (cs.mifare) {
                        uint8_t id[10];
                        make_aime_id(&cs, id);
                        printf("mifare len=%d aime_id=", cs.mifare_len);
                        for (int j = 0; j < 10; j++) {
                            printf("%02x", id[j]);
                        }
                    } else if (cs.felica) {
                        printf("felica idm=");
                        for (int j = 0; j < 8; j++) {
                            printf("%02x", cs.felica_idm[j]);
                        }
                    } else {
                        printf("none");
                    }
                }
                printf("\n");
                return 0;
            }
        }
        printf("NOFRAME\n");
        return 1;
    }

    fprintf(stderr, "unknown mode\n");
    return 2;
}
