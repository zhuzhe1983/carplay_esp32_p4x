# ESP32-P4 CarPlay：Sila 与 M5Stack CoreP4X

将 [CarPlay-Tab5](https://github.com/sky18Dragon/CarPlay-Tab5) 的有线 CarPlay 接收端移植到峰睿擎嵌 / Sila ESP32-P4 + ESP32-C5 开发板。目标为本次已连接的 **P4 v3.2、16 MiB Flash、32 MiB PSRAM、6.2 寸 AXS15260D**。

支持两种独立板型；默认构建仍为 Sila：

| 板型 | CarPlay | 附加功能 |
| --- | --- | --- |
| Sila ESP32-P4/C5 | 有线 | 6.2 寸宽屏、触摸、设备端设置 |
| M5Stack CoreP4X | 有线／无线 | 方屏、StackChan Body 场景、网页及 Siri 快捷指令 |

## CoreP4X 1.1.0：无线 CarPlay

无线模式需要 **CoreP4X + M5Stack C6 AddOn + CSR8510 USB 经典蓝牙适配器**。
已实测的硬件为 **VCK V-BTD05，CSR8510，蓝牙 4.0 + EDR + LE**，插入 CoreP4X USB-A Host：
[适配器商品页](https://www.vck.com.cn/?list_6/67.html)。蓝牙负责配对和会话引导，C6 的 2.4 GHz Wi-Fi 传输画面与声音。
无线画面、触摸操作和扬声器音乐播放已实测，用户确认音质正常。BCM20702 仍待适配。

在 iPhone 蓝牙设置中选择 **CoreP4X CarPlay**，核对两端数字并确认，允许 CarPlay 后连接。
同一固件保留有线模式及可选的 StackChan Body 场景；网页和 Siri HTTP 指令可复用设备热点。
热点 **Carplay-Core-P4X / 12345678**，控制页 **http://stackchan.local/** 或 **http://192.168.4.1/**。
当前是单屏 CarPlay，未提供 Ultra 原生仪表或多屏显示。

- [CoreP4X 1.1.0 固件与对应源码](https://github.com/zhuzhe1983/sila_esp32p4xc5_carplay/releases/tag/corep4x-v1.1.0)
- [烧录、无线配对和硬件要求](docs/releases/corep4x-v1.1.0.md)
- [CoreP4X / StackChan 说明](docs/corep4x-stackchan.md) · [无线实现与验证记录](docs/corep4x-wireless-carplay.md)

CoreP4X 构建：

```sh
source /path/to/esp-idf-v5.5.3/export.sh
python3 scripts/fetch_openh264.py
./scripts/build.sh --board corep4x --software-auth
```

## Sila P4C5 状态

硬件详情见厂商的 [ESP32-P4 + ESP32-C5 开发板介绍](https://www.wanglinfeng.fun/products/esp32p4.html)。本文 Flash 容量和引脚配置以本次实测的 6.2 寸板卡为准，不代表其他硬件版本已验证。

已在 iPhone 16 / iOS 26.6、OTG 转接接线下完成 USB 枚举、手机信任、TLS、iAP2 认证和 AirPlay 配对，进入 `Streaming`，真实 890×240 视频持续解码并提交到屏幕。用户已确认 CarPlay 画面显示和触摸正常。已修复宽屏比例更新后 HID 触摸范围未同步、导致媒体启动报错及后续超时的问题。**Sila 的扬声器听感、麦克风、通话和重连仍需分别确认。** Sila 无线 CarPlay 尚未实现，详见[无线可行性评估](docs/wireless-carplay.md)。

## 项目来源与致谢

感谢 **[sky18Dragon](https://github.com/sky18Dragon)** 及 **[CarPlay-Tab5](https://github.com/sky18Dragon/CarPlay-Tab5)** 项目的贡献者开放有线 CarPlay 接收端实现。本项目基于其提交 [`82b7f588`](https://github.com/sky18Dragon/CarPlay-Tab5/commit/82b7f5882f449429d0248d8648cd60edc7b5d7f6)，在其协议、媒体和测试基础上，完成 Sila P4C5 的屏幕、触摸、音频、电源及 USB 接入适配。

同时感谢上游所引用的 Carplay-S3 / DiPlay 贡献者、Cisco OpenH264，以及提供 AXS15260 驱动的厂商开源项目。原有版权和许可证声明均予保留，详细来源见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)；Tab5 原始说明保存在 [docs/UPSTREAM-README.md](docs/UPSTREAM-README.md)。

## Sila P4C5 硬件与改动

| 部分 | 本板配置 |
| --- | --- |
| 主控 | ESP32-P4 v3.2，400 MHz；此构建支持 v3.1–v3.99 |
| 屏幕 | AXS15260D，物理 452×1280 RGB888，旋转为 1280×452 |
| 显示控制 | RESET GPIO26、背光 GPIO30；P4 v3 PHY 时钟由 SDK 选择 |
| 触摸 / PMIC | SDA28、SCL29、INT27；触摸 0x3B，AXP2101 0x34 |
| 音频 | ES8389，SDA7/SCL8；BCLK12、WS10、DOUT9、DIN11、PA31，无 MCLK |
| 无线 | ESP32-C5；本次有线固件不修改或启用 C5 固件 |
| SD | CLK43、CMD44、D0–D3=39/40/41/42；缺卡继续运行，不自动格式化 |

替换了 Tab5 BSP、充电器和 IO 扩展器假设；AXP2101 只读状态，保留原供电及充电设置。视频输出、清屏和主机 UI 使用 RGB888；PPA 实际缩放以 1/16 为步长，触摸按实际画面区域映射，黑边不触发新按下。手机收到约 149:53 的宽屏信息，源视频仍沿用上游低分辨率软件解码档位，不能承诺原生 1280×452 解码帧率。

[上板记录](docs/bringup-20261201.md) · [板级代码说明](components/sila_board/README.md) · [厂商驱动来源](components/esp_lcd_axs15260/PROVENANCE.md) · [上游原始说明](docs/UPSTREAM-README.md)

## 构建

需要 **ESP-IDF v5.5.3**，该版本支持 P4 v3；本机目录为 `~/.espressif/frameworks/esp-idf-v5.5.3`。组件版本记录在 `dependencies.lock`，正常构建不需要 M5Stack BSP。

```sh
source ~/.espressif/frameworks/esp-idf-v5.5.3/export.sh
python3 scripts/fetch_openh264.py
./scripts/build.sh --software-auth
```

软件认证沿用上游公开的实验性身份，项目未获 Apple 认证；身份启用不等于手机端已验证。默认不传 `--software-auth` 的构建没有认证材料，无法进入 CarPlay。

若下载 OpenH264 时 GitHub API 限流，可从 Cisco OpenH264 的 `652bdb7719f30b52b08e506645a7322ff1b2cc6f`（v2.6.0）检出源码，放入 `external/openh264`；不得任意换版本。工程文件和内部 API 仍保留部分 `tab5` 名称，输出应用文件为 `build/carplay_tab5.bin`。

## 备份、刷写与恢复

本设备原固件已完整备份到本地 `backups/`，每个 1 MiB 块独立读取两次并校验一致。备份含个人配置，不进入 Git 或固件包。读取时 esptool 5.3 在固定地址中断，ESP-IDF v5.5.3 环境中的 esptool 4.14 已验证可用。每台设备、每次新备份使用独立文件名；脚本拒绝覆盖完整备份。只有同一设备且中途未刷写时，才可用 `--resume` 继续未完成的分块。

```sh
# 在已激活的 IDF 5.5.3 环境中，首次改写另一台设备前先备份。
python3 scripts/backup_device.py --port PORT --output backups/original-device.bin

# 当前 Sila 分区布局的安装；写三个独立段，保留段间原有数据。
idf.py -p PORT flash
```

本项目应用偏移为 **0x20000**，不是上游 Tab5 的 0x10000。分区布局如下：

| 区域 | 偏移 | 大小 / 处理 |
| --- | --- | --- |
| Bootloader / 分区表 | 0x2000 / 0x8000 | 替换为 Sila 构建 |
| 原小智 NVS / OTA 数据 | 0x9000 / 0xD000 | 保留，不作 CarPlay 配置使用 |
| CarPlay 应用 | 0x20000 | 最多 0x7C0000 字节 |
| CarPlay NVS | 0x7E0000 | 0x6000；首次初始化可能擦除此区域 |
| 原素材 | 0x820000 | 0x7E0000，保留 |

CarPlay NVS 位于原小智应用分区内部；恢复原小智需要完整备份，不能仅恢复分区表。恢复时使用从同一台设备读取的备份，并核对其配套 JSON 元数据中的 SHA256；不要使用其他设备的完整备份。

```sh
# 将路径替换成从同一台设备读取的原始完整备份，先核对对应 JSON 中的 SHA256。
python3 -m esptool --chip esp32p4 -p PORT write_flash --flash_size 16MB \
  0x0 backups/original-device.bin
```

发布包使用 `python3 scripts/release.py --auth local --build-dir build --package-only`，只打包三个独立段及清单。**不要把带填充空洞的合并镜像当作保留原配置的刷写方式。**

## 通过 OTG 连接 iPhone

本次成功联调使用 iPhone 16 / iOS 26.6。板上两个 Type-C 口分工不同：丝印 **UART** 的口连接电脑，用于供电、刷写和日志；丝印 **USB** 的原生数据口通过 OTG 转接连接手机。不要把 UART 误看成“ULTRA”。

准备一只 **USB-C 公头转 USB-A 母口的 OTG 转接头**，以及一条 **USB-A 公头转 USB-C 公头的数据线**。OTG 转接头插在板子一侧，接线如下：

```text
Mac / 电脑 ── USB 数据线 ── 板上「UART」口
                            供电、刷机、串口日志

板上「USB」口
    │
    └─ USB-C 公 → USB-A 母 OTG 转接头
                         │
                  USB-A 公 → USB-C 公数据线
                         │
                       iPhone
```

1. 先将电脑连接到板上 UART 口，刷入普通 CarPlay 固件并保留这条连接。
2. 把 OTG 的 C 公头插入板上 USB 口，再接 A 转 C 手机数据线。
3. 解锁 iPhone，接入数据线；首次连接如出现“信任此电脑”或允许使用 CarPlay 的提示，按手机提示确认。后续会复用已保存的信任记录。
4. 等待配对和认证完成。正常情况下状态进入 `Streaming`，板上显示 CarPlay，触摸可操作手机界面；点击“Sila 设置”可调节板端音量和亮度，并返回 CarPlay。

当前固件使用 **P4 USB Host → iPhone USB Device** 的接入路径。实测 C-C 直连时，iPhone 会作为主机枚举板上的 Device 诊断程序，与此接入路径不同；换成上述 OTG 接法后已成功建立真实 CarPlay 视频会话。线材具备数据能力不代表当前 USB 角色已经正确。

板上原生 Type-C 的 CC 为固定下拉，未确认有受软件控制的 VBUS 开关。OTG 成功结果仅对应本次接线和供电组合；其他转接器、额外电源或硬件版本仍需核实。当前使用 SDK 公共根端口 API 进行逻辑断开和重新枚举，故障恢复效果尚未专门验收。

排查连接时，先看串口日志：

- `active=0 connected=0`、`USBMUX IDLE`：尚未枚举到 USB 设备，先检查端口、OTG、数据线、手机解锁状态和供电。
- `USB ready`：只表示 USB 接入阶段已开始，尚不能代表 CarPlay 会话成功。
- 已发现 Apple 设备但随后失败：保留从启动到首次报错的完整日志；后续 `timeout` 可能只是首次失败后的重试结果。当前源码已修复宽屏 HID 范围不一致导致的媒体启动失败。

临时 Device 方向诊断项目见 [USB 角色探针](tools/usb_role_probe/README.md)。它不运行 CarPlay；只刷应用时，缓存、PSRAM 和 XIP 布局必须匹配现有引导器，测试结束须恢复普通 CarPlay 固件。

## 验证

```sh
./scripts/test_host.sh
./scripts/test_ui.sh
./scripts/test_crypto.sh       # 需要激活 IDF 环境
./scripts/test_decoder.sh build
```

主机回归涵盖协议、配对状态机、加密、音频封包、High/LTR 解码 CRC、PPA 量化后的触摸边界；UI 测试使用 1280×452 RGB888 并输出截图。主机测试不能证明面板物理显示或实际声音。

可选上板媒体诊断单独构建，默认生产构建不包含测试视频：

```sh
idf.py -B build-diag -DSDKCONFIG=build-diag/sdkconfig \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;config/diagnostics.defaults' \
  -DTAB5_SOFTWARE_AUTH=OFF build
```

诊断只验证已知 H.264 样本的解码 CRC 和真实 PPA/DSI 提交，不能代表 CarPlay 认证、手机连接或真实流性能。最终交付应恢复普通固件。

GPL-3.0-or-later；第三方组件保留各自许可，见 `LICENSE`、`THIRD_PARTY_NOTICES.md` 和 `licenses/`。
