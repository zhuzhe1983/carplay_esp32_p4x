# Sila P4C5 6.2 寸板级驱动

面向已连接的 ESP32-P4 v3.2 + ESP32-C5 开发板。该层保留上游应用使用的 BSP 接口，移除 Tab5 的 IO 扩展器、显示器和充电器假设。

| 功能 | 配置 |
| --- | --- |
| 显示 | AXS15260D，物理 452×1280，RGB888，2 lane 1000Mbps，DPI 48MHz |
| 背光 / 共享复位 | GPIO30 PWM / GPIO26 |
| 触摸及 AXP2101 总线 | I2C0 SDA28 SCL29，触摸 0x3B，PMIC 0x34 |
| 触摸中断 | GPIO27 下降沿，任务读取并缓存物理坐标 |
| ES8389 控制总线 | I2C1 SDA7 SCL8 |
| ES8389 I2S | BCLK12、WS10、DOUT9、DIN11，无 MCLK，PA31 |
| SDMMC | CLK43、CMD44、D0/1/2/3=39/40/41/42，挂载失败不格式化 |

显示创建两个 DPI RGB888 帧缓冲；LVGL 使用 PSRAM 局部缓冲和软件旋转，视频应用可直接访问 DPI 缓冲。`bsp_display_rotate()` 必须在 LVGL 锁内调用。触摸读取回调只返回物理坐标，LVGL 9.3 在输入处理时执行显示方向转换。

ES8389 的扬声器和麦克风入口返回同一个双工 `esp_codec_dev` 句柄；重复 `open` 使用组件的幂等行为，应用应使用一致的采样格式，同时启停输入输出。当前 CarPlay 输出格式为 48kHz、16bit、双声道。此处没有复制 Tab5 的 ES8388/ES7210 双 Codec 配置。

AXP2101 电源层仅读取芯片 ID 和状态，不改写电压或充电策略；本组件仅提供共享 I2C 句柄。USB 接口没有已确认的软件可控 VBUS 开关，`bsp_feature_enable(BSP_FEATURE_USB, false)` 返回 `ESP_ERR_NOT_SUPPORTED`。启用 USB 功能不会建立 Type-C 主机供电或改变 CC 电阻，连接手机仍需验证主机接线和供电。

AXS15260 初始化表和触摸协议来自厂商示例，见相邻组件的 `PROVENANCE.md`。其余代码为当前适配新增。

CoreP4X 板型使用 `bsp/board.h` 与独立实现 `corep4x.c`；Sila 的旧头文件仍作兼容转发。CoreP4X 引脚、驱动来源和构建说明见 [CoreP4X / StackChan](../../docs/corep4x-stackchan.md)。
