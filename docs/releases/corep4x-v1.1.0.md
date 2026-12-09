# CarPlay + StackChan Body · CoreP4X 1.1.0

CoreP4X 专用有线／无线 CarPlay 固件，可搭配 StackChan Body。1.1.0 新增 USB Classic Bluetooth 配对及 Wi-Fi 无线 CarPlay，已实测画面、触摸和 P4X 扬声器音乐播放，音质正常。

## 无线 CarPlay 所需硬件

- **M5Stack CoreP4X（ESP32-P4）**。
- **M5Stack C6 AddOn**：提供 2.4 GHz Wi-Fi，传输 CarPlay 画面和声音。CoreP4X 本身不带 Wi-Fi。
- **VCK V-BTD05 USB 蓝牙适配器，CSR8510 芯片，蓝牙 4.0 + EDR + LE**：插在 CoreP4X 的 **USB-A Host**。
  本次实测硬件商品页：[VCK CSR8510 / V-BTD05](https://www.vck.com.cn/?list_6/67.html)。
- StackChan Body 为可选附件，不是无线 CarPlay 的必需部件。

蓝牙用于发现、配对和会话引导；音乐与画面通过 C6 的 Wi-Fi 传输。C6 自带 BLE 不能替代 CSR8510 的经典蓝牙。
当前已验证上述 CSR8510 实物；同名芯片的其他 USB 适配器不保证兼容。**Broadcom BCM20702 仍为待适配，不计入本版支持列表。**

## 首次无线连接

1. 安装 C6 AddOn，把 CSR8510 适配器插入 CoreP4X USB-A，开机并保持 iPhone 的蓝牙、Wi-Fi 已开启。
2. 在 iPhone「设置 → 蓝牙」选择 **CoreP4X CarPlay**，核对两端的配对数字并分别确认。
3. 允许 iPhone 的 CarPlay／无线 CarPlay 提示；设备会提供 Wi-Fi 连接信息，手机连接后进入 CarPlay。
4. 如未自动重新连接，可在 iPhone 蓝牙设置中点已配对的 CoreP4X CarPlay。播放音乐时，声音应从 CoreP4X 扬声器输出。

设备热点为 **Carplay-Core-P4X**，密码 **12345678**。无线 CarPlay 工作时优先保留设备热点连接，暂停加入其他 Wi-Fi，避免信道变化影响媒体。热点不提供互联网转发。

## 保留的功能

- 同一固件支持有线和无线 CarPlay；默认 USB-A Host。有线时拔下蓝牙适配器，改接已解锁的 iPhone。
- 480×480 物理屏幕；CarPlay 视频可选 320×320、400×400、480×480，默认 320×320。较高分辨率增加软件解码负载。
- 显示和触摸按 StackChan 安装方向旋转 180°；设备端可调音量、屏幕亮度。
- AAC-LC 无线音乐、Opus 语音通道及麦克风上行；音乐、语音和导航使用独立播放通道。
- StackChan Body 场景：停止、随机张望、跳舞、暖色呼吸小夜灯、左右分区红蓝预警及水平巡逻。
- 顶部前后顺序滑动切换场景，中区长按停止；保留角度、速度和反馈限位，开机不自动启动电机。
- 本地网页控制和五个已签名 Siri 快捷指令，支持通过 HTTP 切换 Body 场景；可与无线 CarPlay 共用设备热点。

Safari 访问 **http://stackchan.local/**，备用 **http://192.168.4.1/**，8080 端口保留兼容。
在网页点击「添加 Siri 指令」，打开下载的 `.shortcut` 并确认添加。手机需允许访问本地网络；VPN 若接管本地路由，可能影响网页和 HTTP 指令。
没有启用无线 CarPlay 时，也可在网页保存现有 2.4 GHz Wi-Fi，通过同一局域网访问 `stackchan.local`。

当前是单屏 CarPlay 接收器。手机界面若显示 CarPlay Ultra，不代表提供 Ultra 原生仪表、多屏或车辆控制功能。
本次无线画面、操作和音乐已实测；其他手机／蓝牙模块的兼容性、通话和长时间重连仍需继续验证。

## 烧录与接线

M5Burner 使用 **`carplay-corep4x-stackchan-v1.1.0-full.bin`，烧录地址 0x0**。
镜像由构建产生的引导器、分区表和应用合并，不包含设备 Flash 回读、个人 Wi-Fi 密码或手机配对记录。
它会替换官方固件布局，并清空覆盖范围内的设置；升级后需重新配置和配对。应用位于 0x20000，请勿把应用单段文件当作完整镜像。

通过 CoreP4X 调试 Type-C 或 Body 后方调试 Type-C 接电脑烧录。默认 USB-A Host 接蓝牙适配器／有线 iPhone；
与 microSD 同面的 Type-C Host 可通过串口 `usb port c` 保存并重启后选择，`usb port a` 切回 USB-A。
当前一次只启用一个 Host 口，不支持 USB-A 蓝牙适配器与另一个 Type-C Host 同时工作。调试 Type-C 用途不同。

未连接手机时点 `Device settings`，连接后从 CarPlay 中的 CoreP4X 设置图标进入。Body 首次使用可先执行 `Motor test → Detect`。
固件仅适用于 **CoreP4X**，不适用于 CoreS3、Tab5 或 Sila。

## 源码与构建

对应源码见同版本附件 **`carplay-corep4x-stackchan-v1.1.0-source.zip`**，包含 CoreP4X 源码、构建配置、依赖锁和 OpenH264 源码。
GitHub 自动生成的仓库快照不代替该附件。使用 **ESP-IDF v5.5.3**：

```sh
source /path/to/esp-idf-v5.5.3/export.sh
mkdir -p build-corep4x
cp config/corep4x.release.sdkconfig build-corep4x/sdkconfig
./scripts/build.sh --board corep4x --software-auth
```

依赖由 ESP Component Manager 按 `dependencies.lock` 获取，包括 `esp_audio_codec 2.6.2`。
上游：[sky18Dragon/CarPlay-Tab5](https://github.com/sky18Dragon/CarPlay-Tab5)。感谢 Carplay-S3、DiPlay、LIVI、Cisco OpenH264、Espressif 和 M5Stack 开源项目。
遵循 GPL-3.0-or-later，第三方许可见 `LICENSE`、`THIRD_PARTY_NOTICES.md`、`licenses/` 及组件 NOTICE。
沿用仓库已公开的共享实验性软件认证材料；本项目未获得 Apple／MFi 认证。

## English

CoreP4X 1.1.0 adds **Wireless CarPlay** while retaining wired CarPlay and optional StackChan Body scenes.
Wireless requires **M5Stack C6 AddOn** for 2.4 GHz Wi-Fi and a **VCK V-BTD05 / CSR8510 USB Bluetooth 4.0 + EDR + LE adapter** in CoreP4X USB-A Host.
Tested adapter: https://www.vck.com.cn/?list_6/67.html . BCM20702 support is still TODO.

Pair with **CoreP4X CarPlay** in iPhone Bluetooth settings, confirm the matching numbers on both devices and allow CarPlay.
Wi-Fi carries the picture and audio; Bluetooth handles discovery/pairing/session setup. Real wireless picture, touch/control and speaker music playback have been tested.
AP: **Carplay-Core-P4X / 12345678**. Local Body controls: **http://stackchan.local/** or **http://192.168.4.1/**, including signed Siri Shortcut downloads.

Flash the merged `full.bin` at **0x0**. Its fresh partition image clears settings/pairings within the covered range. CoreP4X only; not CoreS3, Tab5 or Sila.
One selected USB Host port is active at a time. This is a single-display CarPlay receiver, not an implementation of CarPlay Ultra vehicle instruments.
Use the named `source.zip` attachment for corresponding source. GPL-3.0-or-later; not an Apple/MFi-certified product.
