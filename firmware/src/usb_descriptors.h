#ifndef USB_DESCRIPTORS_H_
#define USB_DESCRIPTORS_H_

#include "common/tusb_common.h"
#include "device/usbd.h"

enum {
    REPORT_ID_EAMU = 1,
    REPORT_ID_FELICA = 2,
    REPORT_ID_LIGHTS = 3,
    REPORT_ID_CLI = 1,      /* CLI over HID (自己一条接口) */
    REPORT_ID_AIME = 2,     /* AimeIO over HID (自己一条接口) */
};

/* CLI over HID: 单独的 vendor-defined 接口, 收发同一套 report id。
 * 每个 report 最多 CLI_HID_PAYLOAD 字节文本 (report id 由协议层另外带上) */
#define CLI_HID_PAYLOAD 63

/* AimeIO over HID: 第二条 vendor-defined 接口, 跑和 CDC aimeport 一样的
 * AIME 协议字节流。collection usage 用 0x02 以便和上面那条 (0x01) 区分。 */
#define AIME_HID_PAYLOAD 63
#define AIME_HID_USAGE 0x02

#define AIC_PICO_REPORT_DESC_AIME_HID                                     \
    HID_USAGE_PAGE_N(HID_USAGE_PAGE_VENDOR, 2),                           \
    HID_USAGE(AIME_HID_USAGE),                                            \
    HID_COLLECTION(HID_COLLECTION_APPLICATION),                           \
      HID_REPORT_ID(REPORT_ID_AIME)                                       \
      HID_USAGE(0x02),                                                    \
      HID_LOGICAL_MIN(0x00),                                              \
      HID_LOGICAL_MAX_N(0xff, 2),                                         \
      HID_REPORT_SIZE(8),                                                 \
      HID_REPORT_COUNT(AIME_HID_PAYLOAD),                                 \
      HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),                  \
      HID_USAGE(0x03),                                                    \
      HID_LOGICAL_MIN(0x00),                                              \
      HID_LOGICAL_MAX_N(0xff, 2),                                         \
      HID_REPORT_SIZE(8),                                                 \
      HID_REPORT_COUNT(AIME_HID_PAYLOAD),                                 \
      HID_OUTPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),                 \
    HID_COLLECTION_END

/* HID 接口编号 (和 usb_descriptors.c 里的 interface 顺序一致) */
#define ITF_HID_CARDIO 0
#define ITF_HID_NKRO   1
#define ITF_HID_LIGHT  2
#define ITF_HID_CLI    3
#define ITF_HID_AIME   4

#define AIC_PICO_REPORT_DESC_CLI \
    TUD_HID_REPORT_DESC_GENERIC_INOUT(CLI_HID_PAYLOAD, HID_REPORT_ID(REPORT_ID_CLI))

#define AIC_PICO_REPORT_DESC_CARDIO                        \
    HID_USAGE_PAGE_N(0xffca, 2),                           \
    HID_USAGE(0x01),                                       \
      HID_COLLECTION(HID_COLLECTION_APPLICATION),          \
        HID_REPORT_ID(REPORT_ID_EAMU)                      \
        HID_USAGE_PAGE_N(0xffca, 2),                       \
        HID_USAGE(0x41),                                   \
        HID_LOGICAL_MIN(1), HID_LOGICAL_MAX(0xff),         \
        HID_REPORT_SIZE(8), HID_REPORT_COUNT(8),           \
        HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), \
                                                           \
        HID_REPORT_ID(REPORT_ID_FELICA)                    \
        HID_USAGE_PAGE_N(0xffca, 2),                       \
        HID_USAGE(0x42),                                   \
        HID_LOGICAL_MIN(1), HID_LOGICAL_MAX(0xff),         \
        HID_REPORT_SIZE(8), HID_REPORT_COUNT(8),           \
        HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), \
    HID_COLLECTION_END

#define AIC_PICO_REPORT_DESC_NKRO                          \
    HID_USAGE_PAGE(HID_USAGE_PAGE_DESKTOP),                \
    HID_USAGE(HID_USAGE_DESKTOP_KEYBOARD),                 \
    HID_COLLECTION(HID_COLLECTION_APPLICATION),            \
        /* Modifier */                                     \
        HID_REPORT_SIZE(1),                                \
        HID_REPORT_COUNT(8),                               \
        HID_USAGE_PAGE(HID_USAGE_PAGE_KEYBOARD),           \
        HID_USAGE_MIN(224),                                \
        HID_USAGE_MAX(231),                                \
        HID_LOGICAL_MIN(0),                                \
        HID_LOGICAL_MAX(1),                                \
        HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), \
        /* LED output that we don't care */                \
        HID_REPORT_COUNT(5),                               \
        HID_REPORT_SIZE(1),                                \
        HID_USAGE_PAGE(HID_USAGE_PAGE_LED),                \
        HID_USAGE_MIN(1),                                  \
        HID_USAGE_MAX(5),                                  \
        HID_OUTPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),\
        HID_REPORT_COUNT(1),                               \
        HID_REPORT_SIZE(3),                                \
        HID_OUTPUT(HID_CONSTANT),                          \
        /* Full Keyboard Bitmap */                         \
        HID_REPORT_SIZE(1),                                \
        HID_REPORT_COUNT(120),                             \
        HID_LOGICAL_MIN(0),                                \
        HID_LOGICAL_MAX(1),                                \
        HID_USAGE_PAGE(HID_USAGE_PAGE_KEYBOARD),           \
        HID_USAGE_MIN(0),                                  \
        HID_USAGE_MAX(119),                                \
        HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE), \
    HID_COLLECTION_END

#define HID_STRING_MINIMUM(x) HID_REPORT_ITEM(x, 8, RI_TYPE_LOCAL, 1)
#define HID_STRING_MAXIMUM(x) HID_REPORT_ITEM(x, 9, RI_TYPE_LOCAL, 1)

#define AIC_PICO_REPORT_DESC_LIGHT                         \
  HID_USAGE_PAGE(HID_USAGE_PAGE_DESKTOP),                  \
  HID_USAGE(0x00),                                         \
    HID_COLLECTION(HID_COLLECTION_APPLICATION),            \
      HID_REPORT_ID(REPORT_ID_LIGHTS)                      \
      HID_REPORT_COUNT(3), HID_REPORT_SIZE(8),             \
      HID_LOGICAL_MIN(0x00), HID_LOGICAL_MAX_N(0x00ff, 2), \
      HID_USAGE_PAGE(HID_USAGE_PAGE_ORDINAL),              \
      HID_STRING_MINIMUM(9), HID_STRING_MAXIMUM(12),       \
      HID_USAGE_MIN(8), HID_USAGE_MAX(11),                 \
      HID_OUTPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),  \
      HID_REPORT_COUNT(15), HID_REPORT_SIZE(8),            \
      HID_INPUT(HID_CONSTANT | HID_VARIABLE | HID_ABSOLUTE), \
      HID_COLLECTION_END

#endif
