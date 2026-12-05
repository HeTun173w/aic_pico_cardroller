# aicpico.dll —— 给 segatools 用的 AimeIO 读卡器驱动

让 segatools 通过 **AimeIO** 接口直接使用 AIC Pico 读卡器，代替"[aime] enable=0 + 改 COM 口号"的老办法。

## 它是什么

`AimeIO` 是 segatools 的 **PC 侧可插拔读卡器接口**（`aime_io_*` 函数），不是一个串口协议。
segatools 自带的实现是从 `aime.txt` / `felica.txt` 读卡号、按住回车"刷卡"；
把 `[aimeio] path=` 指向别的 DLL，就能换成真正的读卡器。

这个 `aicpico.dll` 就是那份 DLL：它自己去找设备上那条 **AimeIO over HID 接口**
（vendor usage page `0xFF00` / usage `0x02`，接口名 `aimehid`），
用 AIME 协议（`firmware/src/lib/aime.c` 里那一套帧格式）跟 Pico 说话。

**走 HID，不占 COM 口。**

## 相比串口方式的优点

| | 串口方式 (`[aime] enable=0`) | 本 DLL (AimeIO over HID) |
|---|---|---|
占用 COM 口 | 要，而且必须是**游戏期望的那个** | **不占 COM 口** |
热插拔 | 拔了要重启游戏 | 掉了自动重连 |
和回车刷卡共存 | 不能 | 能（认不到 Pico 上的卡时回退到原来的行为） |
LED 灯效 | 游戏下发的颜色会到灯带 | 同样会到灯带 |

## 安装

1. 把 `aicpico.dll` 放到游戏目录（和 `segatools.ini`、`inject.exe` 同目录）。
2. 改 `segatools.ini`：

```ini
[aime]
; 必须为 1：启用 segatools 的读卡器 hook（AimeIO 挂在它上面）
enable=1

[aimeio]
path=aicpico.dll
```

3. 启动游戏，刷卡。

> 如果游戏目录里以前按"修改游戏所需端口号"改过 AMDaemon 的读卡器端口，需要先还原，
> 否则 AimeIO 这条路不会生效。

## 配置项（可选）

```ini
[aicpico]
; 一般留空：自动找那条 usage page 0xFF00 / usage 0x02 的 HID 接口。
; 调试时也可以填裸的 HID 设备路径（设备管理器 → 人机接口设备 → 属性 → 设备路径）。
port=
```

`[aime]` 段原有的 `scan` / `felicaPath` / `felicaGen` 对"回车刷卡"回退依然有效。

## 卡号格式（重要）

* **FeliCa 卡（Amusement IC / Suica 等）**：直接把卡里的 **IDm 原样**传给游戏，
  和串口模式下完全一致，已有账号不受影响。
* **classic Aime（Mifare）卡**：segatools 要求这条路给出的是 **10 字节 BCD**
  （20 位十进制数字，它会写进模拟 Mifare 卡的第 2 块），所以这里把卡上 UID
  当成一个大整数转成 20 位十进制再打包。
  **同一张卡每次结果一样**，但这个数字和串口模式下的卡号不同 ——
  也就是说：以前用串口模式玩 Mifare 卡建过的存档，换到 AimeIO 会被当成另一张卡。
  FeliCa 卡没有这个问题。

## HID 上的 AIME 帧格式

HID 报告是定长的，AIME 帧长度不固定，所以**每个报告的第一个字节是"本次有效数据长度"**，
后面才是数据；两个方向都这样。Windows 的 `WriteFile` / `ReadFile` 会按报告固定长度
收发并补零，没有这个长度字节就会往 AIME 字节流里注入垃圾。

```
host -> device : [report id 2][len][data...]   长度最大 62
device -> host : [report id 2][len][data...]
```

## 排查

日志看 segatools 的控制台输出：

* `aicpico: 已通过 HID 连接 (in 64 / out 64 bytes)` —— 找到并打开了读卡器
* 一直不出现这句：设备没插、固件太旧（没有 `aimehid` 接口），或者那条 HID 接口被禁用；
  也可以用 `[aicpico] port=` 写死设备路径试试。
* 出现 `NFC Assembly: Using custom IO DLL: aicpico.dll` 才说明 DLL 被加载了。

## 自己编译

```powershell
# 需要 MinGW-w64
gcc -shared -O2 -o aicpico.dll aicpico.c aicpico.def -lsetupapi -lhid
```

## 离线自检

不接硬件也能验证"DLL 组帧 ↔ 固件解帧"是否一致：

```powershell
gcc -O2 -o test_frames.exe test_frames.c -lsetupapi -lhid
python test_protocol.py
```

`test_protocol.py` 里的固件侧解析逻辑是从 `firmware/src/lib/aime.c` 的
`aime_feed()` / `send_response()` 原样搬过来的（长度、地址、序号、命令、
校验和、`0xE0/0xD0` 转义），会检查：

1. DLL 发出的 5 种请求帧固件能不能解析；
2. 固件回的响应 DLL 能不能解析出正确卡号；
3. classic Aime 的 10 字节卡号是否满足 segatools 的 **BCD 硬性要求**。
