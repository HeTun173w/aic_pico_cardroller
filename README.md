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

## 固件烧录教程（Windows）

本教程适用于 Cardroller 的 **Raspberry Pi Pico / RP2040 + PN5180**。使用支持数据传输的 USB 线；仅能充电的线无法烧录。

### 1. 下载正确的固件

打开[最新 Release](https://github.com/HeTun173w/aic_pico_cardroller/releases/latest)，在 **Assets** 中下载 `cardroller-rp2040.uf2`。如果下载的是 `cardroller-rp2040-package.zip`，先解压，再找到里面的同名 UF2。

烧录时只复制 `.uf2` 文件。ZIP、`aicpico.dll`、网页 `index.html` 和 GitHub 自动提供的 `Source code` 压缩包均不是可烧录固件。本版本不能用于 Pico 2 / RP2350 或 PN532 硬件。

需要核对文件时，一并下载 `SHA256SUMS.txt`，在 PowerShell 中执行：

```powershell
Get-FileHash ./cardroller-rp2040.uf2 -Algorithm SHA256
```

将输出的 Hash 与 `SHA256SUMS.txt` 对应文件的值比较，字母大小写不影响结果。

### 2. 进入 BOOTSEL 模式

1. 关闭正在连接读卡器的游戏、串口工具或网页配置台，断开 Pico 的 USB。
2. 按住 Pico 板上的 **BOOTSEL** 按钮。
3. 保持按住按钮，将 USB 数据线接入电脑。
4. 电脑识别出名为 **RPI-RP2** 的磁盘后，松开 BOOTSEL。

BOOTSEL 是 Pico 板上的按钮；Cardroller 外壳如遮住按钮，需要先打开外壳以便操作。不要按上游 AIC Key / Touch 的按键组合，本分支已移除相应逻辑。

### 3. 复制 UF2 并等待重启

打开资源管理器中的 `RPI-RP2`，将下载的 **`cardroller-rp2040.uf2` 拖入这个磁盘**，等待文件复制结束。

写入完成后，`RPI-RP2` 通常会自动消失，Pico 会重启进入 Cardroller 固件。这是正常现象。烧录过程不要拔掉 USB，也不要将文件复制到电脑的普通硬盘来代替 `RPI-RP2`。

### 4. 烧录后检查

1. 设备重启后，以正常方式连接 USB，无需按住 BOOTSEL。正常运行时通常不会显示 `RPI-RP2` 磁盘。
2. 解压分发包，进入其中的 `Configurator` 文件夹；或使用本仓库的 `Configurator` 目录。
3. 在该目录打开终端，执行 `python -m http.server 8000`，用桌面版 Chrome / Edge 打开 `http://localhost:8000`。
4. 在页面中连接设备，选择 CLI 对应的 `clihid`，查看系统与 NFC 状态，确认能识别 PN5180，再检查灯带和刷卡响应。
5. 根据实际硬件调整亮度、灯效、RGB 顺序及其他配置，修改后保存。

本固件的配置接口为 WebHID，不会出现旧版 CLI 串口。游戏使用的 `aimeport` 串口与可选的 AimeIO `aimehid` 接口用途不同；不要用游戏串口连接网页配置台。

### 升级已有 Cardroller 固件

可以重复上述 BOOTSEL 步骤。如果现有固件的 WebHID CLI 仍能正常连接，也可在配置台的原始命令行输入 `update`，设备会重启进入 USB 烧录模式，再把新的 UF2 复制到 `RPI-RP2`。

升级前记录所需的设置；升级后重新检查配置、设备选择和 COM 口号。新固件与上游的 USB 接口组合不同，Windows 可能重新枚举设备。

### 常见问题

| 现象 | 处理方法 |
| --- | --- |
| 按住 BOOTSEL 插入后没有 `RPI-RP2` | 更换确认可传数据的 USB 线，直连电脑 USB 口，重新按住 BOOTSEL 后插入；必要时换电脑排查 |
| 拷入 UF2 后磁盘消失 | 一般是写入完成并自动重启，按“烧录后检查”验证设备 |
| 正常接入时没有 `RPI-RP2` | 正常运行固件通常不会提供磁盘；需要重新烧录时再进入 BOOTSEL |
| 配置台看不到设备 | 使用支持 WebHID 的桌面版 Chrome / Edge 和 localhost 页面，关闭其他占用连接的工具，重新连接并选择 `clihid` |
| 灯不亮或颜色顺序错误 | 检查供电、GPIO 12 数据线、亮度、灯光开关及 RGB 顺序；烧录成功不代表外部接线正确 |
| PN5180 不被识别或无法刷卡 | 对照下方 GPIO 表检查接线和供电，先确认配置台能识别模块，再排查具体卡型、读卡参数和游戏设置 |

云端编译通过仅说明代码能生成固件和 DLL，仍需在你的 Cardroller 上验证实际读卡、灯光和游戏兼容性。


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
