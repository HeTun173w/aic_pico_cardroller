# Cardroller

给 Cardroller 使用的 AIC Pico 特供版，硬件固定为 **Raspberry Pi Pico（RP2040）+ PN5180（SPI）+ 28 颗 WS2812 灯带**。

保留 AIME / Bandai Namco / CardIO、AimeIO over HID、WebHID 配置、灯效、配置存储及 Autopin。仅支持 RP2040；构建其他主控时 CMake 会报错。

## 目录

- `firmware/`：固件源码、读卡优化及灯效说明。
- `Configurator/index.html`：Cardroller 网页配置台，无外部依赖。
- `tools/aimeio-aicpico/`：可选的 Windows AimeIO DLL 源码和离线协议检查。
- `tools/light_preview/`：网页灯效对拍脚本和参考数据。
- `docs/`：接线参考与上游署名。
- `build.ps1`：Windows 固件构建入口；`dist/` 为本地构建输出，不提交仓库。

## 接线

以 `firmware/src/board_defs.h` 为准，以下编号均为 GPIO 编号。

| PN5180 信号 | Pico GPIO |
| --- | --- |
| MISO | 16 |
| NSS | 17 |
| SCK | 18 |
| MOSI | 19 |
| BUSY | 26 |
| RST | 27 |

WS2812 数据接 GPIO 12，默认 GRB 顺序、28 颗灯，9×5 长方形边框。电源接法参阅[上游 PN5180 接线图](docs/pico_pn5180_wiring.png)。

## 构建固件

需要 CMake、Ninja、Arm GNU Toolchain（arm-none-eabi）及 Raspberry Pi Pico SDK。本地依赖源码版本为 2.2.0，SDK 的 TinyUSB 子模块必须完整。

```powershell
git clone --branch 2.2.0 --recurse-submodules https://github.com/raspberrypi/pico-sdk.git ../pico-sdk
./build.ps1 -SdkPath ../pico-sdk
```

工具须在 PATH 中，生成文件为 `dist/cardroller-rp2040.uf2`。按住 Pico 的 BOOTSEL 接入 USB，将 UF2 拷入设备。已有设备配置需按实际需求保留或重设。

Linux/macOS 可直接使用 CMake：

```sh
PICO_SDK_PATH=../pico-sdk cmake -G Ninja -S firmware -B build -DPICO_BOARD=pico -DPICO_PLATFORM=rp2040 -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

输出为 `build/src/aic_pico.uf2`。

## 网页配置

使用支持 WebHID 的桌面版 Chrome / Edge。在 `Configurator` 目录执行 `python -m http.server 8000`，打开 `http://localhost:8000` 连接设备。修改后保存配置。

CLI 使用 `clihid`；游戏串口使用 `aimeport`；可选 DLL 使用 `aimehid`。USB 标识和协议保持现有兼容性。

AimeIO DLL 编译及使用参见 [驱动说明](tools/aimeio-aicpico/README.md)。固件细节见[读卡说明](firmware/CARD_READING.md)和[灯效说明](firmware/LIGHT_EFFECTS.md)。

## 检查

```sh
node tools/light_preview/check_fx_math.js
```

这是网页灯效与保存的参考数据对拍，不能代替实际固件或硬件测试。重新生成参考数据需要 Python、numpy、Pillow；在 `tools/light_preview` 下运行 `python make_reference.py`。

## 来源与许可

基于 WHowe（whowechina）的 [AIC Pico](https://github.com/whowechina/aic_pico) 修改，保留原始版权声明。沿用 [CC BY-NC 4.0](LICENSE.txt)；上游致谢见 [ATTRIBUTION](docs/ATTRIBUTION.txt)。
