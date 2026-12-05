# Cardroller

给 Cardroller 使用的 AIC Pico 特供版，硬件固定为 **Raspberry Pi Pico（RP2040）+ PN5180（SPI）+ 28 颗 WS2812 灯带**。

保留 AIME / Bandai Namco / CardIO、AimeIO over HID、WebHID 配置、灯效、配置存储及 Autopin。仅支持 RP2040；构建其他主控时 CMake 会报错。

## 相对上游的改动

对比基准：[whowechina/aic_pico @ 9317b08](https://github.com/whowechina/aic_pico/tree/9317b0813ab1d1ea73db3a29f9c399c1728aec7f)（2026-12-05 核对时的上游 HEAD）。以下根据源码差异整理。

| 项目 | 上游 | Cardroller 特供版 |
| --- | --- | --- |
| 主控与构建 | Pico / Pico 2，多硬件固件目标 | 固定 Pico / RP2040；CMake 拒绝其他板卡或平台 |
| NFC 模块 | PN532（I2C）及 PN5180（SPI） | 仅 PN5180，删除 PN532 驱动、I2C 探测和相应链接依赖 |
| 外设 | AIC Key / Touch 的屏幕、触摸、键盘、加速度计 | 删除对应驱动、GUI、字体、图像及转换工具；保留 Autopin 的 USB 按键输入 |
| USB 接口 | 2 个 CDC 串口、3 个 HID 接口 | 1 个游戏串口 `aimeport`、5 个 HID 接口；增加 `clihid` 与 `aimehid` |
| 配置通道 | 串口 CLI / 网页配置 | CLI 改走 HID，网页使用 WebHID，不再占用 CLI 串口 |
| AimeIO | 无本仓库这份 HID DLL | 新增 Windows AimeIO DLL 源码，通过 `aimehid` 传输 AIME 帧，可选用于 segatools |
| CardIO 上报 | 卡状态变化最小上报间隔 1000 ms | 改为 40 ms；这是节流参数，并非实测端到端延迟 |
| 寻卡 | 按固定卡型顺序轮询 | 优先尝试上次成功的卡型；FeliCa 增加复用射频配置的热路径 |
| PN5180 收发 | 固定 SPI 等待和响应等待逻辑 | SPI NSS 低/高等待可配置；响应使用 RX IRQ 等待和可调超时，等待期间继续服务 USB |
| 灯效 | 通用彩虹和硬件相关灯光逻辑 | 适配 28 灯矩形边框，增加 5 种灯效、速度调节、固定颜色及外部控灯协调 |
| 网页界面 | 通用 AIC 配置页面 | 中文 Cardroller 配置台，含 28 灯实时预览、PN5180 参数、Autopin 和保存提示 |
| 分发 | 上游 PCB、外壳模型、图片及固件 | 当前源码树移除无关制作素材和旧二进制；Actions 编译并生成专用分发包 |

### 保留的功能

AIME、Bandai Namco、CardIO、FeliCa / ISO14443A / ISO15693 读卡、Virtual AIC、Autopin 和配置持久化均源自上游，仍予保留；这些协议与 Autopin 不是本分支新发明的功能。卡片能否用于具体游戏取决于卡型、协议及游戏配置。

### 读卡和灯光的具体变化

- `firmware/src/cardio.c`：缩短状态变化上报节流，移除通用 CardIO 循环中每轮强制关场的操作。
- `firmware/src/lib/nfc.c`：记录上次成功卡型并优先轮询，删除只供屏幕显示使用的卡名识别链路。
- `firmware/src/lib/pn5180.c`：增加 RX IRQ 等待、可调响应超时和 SPI 时序；连续 FeliCa 轮询可复用射频配置。切换卡型或失败路径仍可能复位/重配，不能据此保证所有手机、手表均兼容。
- `firmware/src/light.c`：提供 `ring`（单圈彩虹）、`aurora`（极光）、`comet`（彗星）、`sync`（全灯同步）、`cyber`（霓虹对撞），支持 `off`。默认速度 200%，可调范围 25%～1000%；灯效速度及固定颜色设置可保存。
- `firmware/src/config.h`：复用原配置中的保留字节存放新参数；保留已弃用的 LCD 字段以维持原结构布局。仍需检查旧设备配置值是否符合本分支的实际设置。

这些改动的目的包括降低等待和减少射频中断，但尚未提供实机延迟、吞吐量或手机/手表兼容性测试数据。

### 升级时需要注意

- USB 接口组合已改变，因此自动计算的 USB PID 也随之改变；首次升级后请重新选择设备、检查串口号。保留的是设备协议用途与接口兼容设计，USB 标识并非完全未变。
- CLI 只有 HID 通道，旧的 CLI 串口连接方式不再适用；游戏串口 `aimeport` 继续保留。
- AimeIO DLL 对 FeliCa 原样使用 IDm；经典 Mifare Aime 使用 UID 转换的 20 位十进制 BCD 卡号。它与串口模式的卡号可能不同，切换后可能识别为另一张卡，详见[驱动说明](tools/aimeio-aicpico/README.md)。
- 屏幕、触摸、实体键盘和加速度计已移除；原来的按键刷机方式不再适用，使用 Pico 的 BOOTSEL 或 CLI `update`。

## 下载与刷写

从 [Releases](https://github.com/HeTun173w/aic_pico_cardroller/releases) 下载：

- `cardroller-rp2040.uf2`：RP2040 专用固件。
- `cardroller-rp2040-package.zip`：固件、Windows x64 `aicpico.dll`、网页配置台、使用说明和许可。
- `SHA256SUMS.txt`：固件与分发包的 SHA-256 校验值。

按住 Pico 的 BOOTSEL 接入 USB，将 UF2 拷入 `RPI-RP2`。此固件不能用于 Pico 2 / RP2350。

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

CLI 使用 `clihid`；游戏串口使用 `aimeport`；可选 DLL 使用 `aimehid`。USB 接口组合和 PID 与上游有变化，升级后需重新选择设备；详见上面的升级说明。

AimeIO DLL 编译及使用参见 [驱动说明](tools/aimeio-aicpico/README.md)。固件细节见[读卡说明](firmware/CARD_READING.md)和[灯效说明](firmware/LIGHT_EFFECTS.md)。

## GitHub 云端编译与发布

[Build Cardroller](https://github.com/HeTun173w/aic_pico_cardroller/actions/workflows/build.yml) 工作流使用 Ubuntu 24.04、Arm GNU 工具链、Pico SDK 2.2.0 及其 TinyUSB 子模块构建 RP2040 固件，并交叉编译 Windows x64 AimeIO DLL。

- 推送 `main` 会执行构建、灯效基准检查并上传 Actions artifact。
- 在 Actions 中选择 **Run workflow**，填写 `release_tag`（如 `v0.1.0`），构建成功后会创建对应 Release 并上传 UF2、ZIP 和校验文件。
- 留空 `release_tag` 只构建；每次发布应使用新的版本标签。
- ZIP 内的 `SOURCE_COMMIT.txt` 记录实际构建的源码提交。

Actions artifact 用于构建检查，长期下载入口是 Releases。这里的分发文件是 Release assets，不是 GitHub Packages 的容器或语言包。

## 检查

```sh
node tools/light_preview/check_fx_math.js
```

现有网页灯效检查覆盖 5 种效果、10 个时间点、28 颗灯、3 个颜色通道，共 4200 次通道比较，当前与保存基准最大偏差为 0。这是网页与参考数据对拍，不能代替实际固件或硬件测试。重新生成参考数据需要 Python、numpy、Pillow；在 `tools/light_preview` 下运行 `python make_reference.py`。

## 来源与许可

基于 WHowe（whowechina）的 [AIC Pico](https://github.com/whowechina/aic_pico) 修改，保留原始版权声明。沿用 [CC BY-NC 4.0](LICENSE.txt)；上游致谢见 [ATTRIBUTION](docs/ATTRIBUTION.txt)。
