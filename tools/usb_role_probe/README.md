# USB-C 角色诊断固件

仅用于 Sila P4C5（ESP32-P4 v3.2、16MiB Flash）确认手机能否通过现有 C-C 线把板子枚举为 USB Device。它不运行 CarPlay，不初始化屏幕、音频、SD、C5，不发送任何 HID 按键或中断报告。屏幕可能保持旧画面或停止刷新，测试后恢复正常应用。

API 参考本机 ESP-IDF v5.5.3 的 `examples/peripherals/usb/device/tusb_hid`。使用组件管理器固定 `espressif/esp_tinyusb=2.0.1`，其余依赖由本目录 `dependencies.lock` 固定。

描述符为制造商 `Sila`、产品 `USBRoleProbe`、HID Boot Keyboard、Self Powered、100mA、Remote Wakeup 关闭。高速原生 UTMI 接口作 Device，USB Serial/JTAG 控制台仍使用独立 GPIO24/25。板上没有接入 GPIO 的 VBUS 电压检测，因此本诊断不启用 PHY 的 VBUS 监测；描述符自供电声明不意味着已实现合规的热插拔电源检测。不要把它用于产品固件。

```sh
source ~/.espressif/frameworks/esp-idf-v5.5.3/export.sh
idf.py -C tools/usb_role_probe build
```

只将 `build/usb_role_probe.bin` 写入现有 Sila 分区表的应用起点 `0x20000`；保留原有引导器、分区表和 NVS。**不要执行本项目生成的全套 flash 命令，也不要刷入其单应用分区表。** 此项目定义相同 factory 起点和容量，仅供链接及大小检查。

由主调试流程执行刷写并负责恢复；该项目的构建脚本不会接触串口。

日志含义：

- `READY`：设备栈已启动，尚不能证明手机连接。
- `DESCRIPTOR device/configuration/string/HID report`：描述符回调被请求，能观察尚未配置时的枚举进度。
- `MOUNT`：主机已经发送有效 `SET_CONFIGURATION`，证明当前主机—板子 Device 方向的数据链路可以枚举。
- `UNMOUNT/SUSPEND/RESUME`：断开或电源状态变化。
- `STATUS`：每两秒输出连接、挂载、挂起、速度和回调计数。

即使手机成功枚举这个诊断 Device，也不代表 CarPlay、P4 Host 方向或 iAP2 认证成功；它用于区分 Type-C 角色与数据线问题。

## 仅刷应用时的内存布局约束

当前正常引导器使用 L2 256KB、128B cache line、HEX PSRAM 200MHz 和 PSRAM XIP。本项目的 `CACHE_*`、`SPIRAM*` 及实验特性配置逐项匹配正常固件；即使应用不使用屏幕或大缓存，也不能任意关闭 PSRAM 或改变缓存大小。

首次诊断镜像采用默认 128KB L2、64B cache line、关闭 PSRAM。其入口 `0x4ff2048a` 落在已安装引导器的缓存保留区域 `0x4ff00000..0x4ff3ffff`，应用尚未执行 `app_main()` 就触发 Illegal instruction。SDK `components/esp_system/ld/esp32p4/memory.ld.in` 定义 `SRAM_START = 0x4FF00000 + CONFIG_CACHE_L2_CACHE_SIZE`，因此只换应用时必须保留与引导器相同的布局。

修正版入口已通过镜像检查确认为 `0x4ff4048a`，IRAM 从 `0x4ff40000` 开始，IROM/DROM 映射到 `0x48000020/0x48020020`。这只证明链接布局已校正，真实启动及 USB 枚举仍由主调试流程上板验证。
