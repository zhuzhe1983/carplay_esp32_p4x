# CarPlay + StackChan Body · CoreP4X 1.0.0

适配 **M5Stack CoreP4X（ESP32-P4）**，支持有线 CarPlay，并可搭配 StackChan Body 与 C6 AddOn。
这是 CoreP4X 专用固件，不适用于 CoreS3、Tab5 或 Sila P4C5。

## 已实现

- 有线 CarPlay：视频、触摸、音乐、导航播报及设备端设置入口。
- 480×480 物理屏幕；提供 320×320、400×400、480×480 视频档位，默认 320×320。分辨率越高，解码负载越高。
- 按 StackChan 安装方向旋转显示和触摸 180°；可调节音量与亮度。
- StackChan Body 五个场景：停止、随机张望、跳舞、暖色呼吸小夜灯、红蓝分区预警及水平巡逻。
- 顶部前后顺序滑动切换场景，中区长按停止；动作受位置反馈、角度及速度限位约束。
- C6 AddOn 提供控制热点，也可加入现有 2.4 GHz Wi-Fi 并通过 `http://stackchan.local/` 访问控制页。
- 网页提供五个已签名 Siri 快捷指令下载，通过本地 HTTP 切换场景；需在 iPhone 上添加并允许本地网络访问。
- 优化音频实时处理与内部内存分配；修正 C6 SDIO 外部 DMA 缓冲对齐。

## 烧录与接线

M5Burner 上传的是 `carplay-corep4x-stackchan-v1.0.0-full.bin`，烧录地址 **0x0**。
镜像来自引导器、分区表和应用构建文件，不含设备 Flash 回读、个人 Wi-Fi 密码或手机配对记录。
它会替换官方固件布局，并清空覆盖范围内的设置。应用实际位于 0x20000，请勿将应用单段文件当作完整镜像烧录。

1. 通过 CoreP4X 调试 Type-C 或 Body 后方调试 Type-C 连接电脑，选择 CoreP4X 并烧录。
2. 默认使用 CoreP4X **USB-A Host** 接入已解锁的 iPhone，并完成手机端的信任/CarPlay 提示。
3. 也支持与 microSD 同面的 **Type-C Host**（丝印 `USB-C POWER OUT ONLY`）；
   需在调试串口发送 `usb port c` 后重启。切回 USB-A 使用 `usb port a`。
   调试 Type-C 与 Host Type-C 用途不同。
4. 未连接手机时点 `Device settings`；连接后可从 CarPlay 的 CoreP4X 设置图标进入。
5. Body 首次使用先在 `Motor test → Detect` 检测；开机保持停止，不自动启动电机。

有 C6 AddOn 时，热点为 **Carplay-Core-P4X**，密码 **12345678**。
Safari 访问 `http://stackchan.local/`，备用入口 `http://192.168.4.1/`。
可在页面配置现有 Wi-Fi；手机与设备在同一局域网时继续使用 `.local` 地址。
热点保留，但不提供互联网转发。Siri 快捷指令通过手机本地网络访问设备，不依赖无线 CarPlay。

## TODO

- 无线 CarPlay：后续适配 USB Classic Bluetooth 控制器 **CSR8510、Broadcom BCM20702**，
  完成蓝牙配对、会话建立与 Wi-Fi 媒体传输。目前固件尚不支持无线 CarPlay。

## 源码与构建

完整对应源码在同版本附件 `carplay-corep4x-stackchan-v1.0.0-source.zip` 中，包含本次 CoreP4X 改动、
构建配置和 OpenH264 解码器源码。GitHub 自动生成的仓库快照不代替此附件。

使用 **ESP-IDF v5.5.3**，在源码目录执行：

```sh
source /path/to/esp-idf-v5.5.3/export.sh
mkdir -p build-corep4x
cp config/corep4x.release.sdkconfig build-corep4x/sdkconfig
./scripts/build.sh --board corep4x --software-auth
```

依赖由 ESP Component Manager 按 `dependencies.lock` 获取。上游为
[sky18Dragon/CarPlay-Tab5](https://github.com/sky18Dragon/CarPlay-Tab5)，感谢其及 Carplay-S3、DiPlay、
Cisco OpenH264、M5Stack 开源项目的贡献。遵循 GPL-3.0-or-later，第三方许可见源码中的
`LICENSE`、`THIRD_PARTY_NOTICES.md` 和 `licenses/`。
固件沿用仓库已公开的共享实验性软件认证材料；这是社区项目，未获得 Apple/MFi 认证。

## English

Wired CarPlay receiver for M5Stack CoreP4X, with optional StackChan Body scenes and C6 AddOn
local web/Siri Shortcut controls. Flash the merged `full.bin` at **0x0**. The image uses a fresh
CoreP4X partition layout and clears settings in its covered range. Default iPhone connection: USB-A Host;
the microSD-side Type-C Host can be selected with the serial command `usb port c`.
Wireless CarPlay is a TODO for CSR8510/BCM20702 USB Bluetooth adapters and is not supported yet.
Use the named `source.zip` attachment for the corresponding source. Not an Apple/MFi-certified product.
