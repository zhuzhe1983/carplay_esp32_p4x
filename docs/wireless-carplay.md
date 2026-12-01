# Sila P4C5 无线 CarPlay 可行性评估

核对日期：2026-12-01。对象：ESP32-P4 v3.2 + ESP32-C5，16 MiB Flash、32 MiB PSRAM，6.2 寸 AXS15260D 横屏 1280×452；当前 C5 链路为 SDIO 1 bit、40 MHz。板卡参数来自本次适配记录；本研究未操作设备，未测吞吐，也未验证无线会话。

## 当前结论

- **不改硬件，不能承诺完整的标准无线 CarPlay。** C5 缺少 Bluetooth Classic；仅补 Wi-Fi AP 和发现广播不能补齐标准发现、配对与自动重连链路。
- **可以研究 USB 首次设置后转 Wi-Fi 的实验路线，但尚未实现，也不能承诺绕过蓝牙后持续可用。** 必须分别证明首次设置、独立 Wi-Fi 会话、冷启动重连，不能以其中一项代替全部。
- **若目标是日常无线连接，应评估补充 Classic 控制器或成熟 CarPlay 接收模块。** 前者仍需完成协议和媒体适配；后者需取得模块接口文档并验证显示、触摸、音频与控制协议，不能承诺即插即用。

## 已核实的依据

### Bluetooth 是控制链路缺口

**事实：** Apple 的无线系统说明使用 Bluetooth 做发现和重连，涉及服务发现、iAP2 以及 Extended Inquiry Response。USB 初次配对可不发生蓝牙空口通信，但会通过 iAP2 交换 Bluetooth link key 并保存设备。标准自动重连先等待 Bluetooth 与 AP，再建立蓝牙 iAP2；因此“首次配对不用蓝牙空口”不等于“后续不需要蓝牙”。参考 [Apple WWDC2017/717，硬件、USB 配对与重连章节](https://developer.apple.com/videos/play/wwdc2017/717/)。

**事实：** Espressif 明确说明 C5 的 Bluedroid 和 NimBLE 都仅支持 LE，不支持 Classic。BLE 广播或 BluFi 配网不能直接替代上述控制链路。参考 [ESP32-C5 Bluetooth LE overview](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-guides/ble/overview.html)。

**推断：** Apple 所述 EIR、服务发现、蓝牙 iAP2 流程依赖 Classic 能力，现有 C5 无法单靠软件升级补齐。若实际 iOS 允许某种仅 Wi-Fi 的后续连接，需要独立实验取证；公开资料没有为本板保证这条路径。

### C5 具备 5 GHz AP 基础能力

**事实：** C5 支持 2.4/5 GHz、802.11ac/ax 及 SoftAP。ESP-IDF 提供 AP 模式与 `WIFI_BAND_MODE_5G_ONLY`；自动双频选择不表示同时工作在两个频段。参考 [C5 数据手册 v1.5](https://documentation.espressif.com/esp32-c5_datasheet_en.pdf) 和 [ESP-IDF v5.5.2 C5 Wi-Fi Driver](https://docs.espressif.com/projects/esp-idf/en/v5.5.2/esp32c5/api-guides/wifi.html#wi-fi-band-mode-configuration)。

**事实：** Apple 的公开说明推荐 5 GHz/802.11ac，并要求 AP 支持 Apple Device Information IE、Interworking IE、通过 Wi-Fi Alliance 认证；还要求位置数据。具备普通 SoftAP 能力不代表已经满足这些要求。参考 [Apple WWDC2017/717](https://developer.apple.com/videos/play/wwdc2017/717/)。

**待验证：** 本板所用 C5 固件、Hosted 主从版本及 RPC 接口能否配置 5 GHz AP、所需 IE、国家码与适用信道；iPhone 能否入网、发现并启动 CarPlay。不能把 C5 芯片规格等同于当前固件已经开放全部功能。

### 无线需要补齐压缩音频

**事实：** Apple 区分有线 LPCM 与无线压缩音频：媒体采用 AAC-LC，其他音频选择 Opus 或 AAC-ELD。参考 [Apple WWDC2016/722，音频章节](https://developer.apple.com/videos/play/wwdc2016/722/)。

**代码事实：** 当前 `components/airplay_session/airplay_audio.c` 仅接受 type 100/101 的 PCM 格式；`audioFormat` 未匹配 PCM 采样率时返回失败。已有音乐、提示音混音和麦克风采集可作为输出/输入层基础，但不构成 AAC/Opus 支持。

**待开发：** AAC-LC 媒体解码，Opus 或 AAC-ELD 的双向语音编解码，以及对应格式声明、SETUP、封包、时钟、抖动缓冲与丢包处理。压缩后的上下行还需接入既有加密与混音链路。不能只修改 `/info` 格式声明后继续将负载当 PCM。

### P4 的 H.264 能力不能按硬件编码规格估算

**事实：** P4 提供 H.264 硬件编码，官方框架的 H.264 解码仍由软件完成；硬件 MJPEG 解码不适用于 iPhone 发来的 H.264。参考 [Espressif GMF-Video 支持矩阵](https://docs.espressif.com/projects/esp-gmf/en/latest/gmf-framework/gmf-elements/gmf-video.html#soc-compatibility)。

**代码事实：** 本项目沿用 OpenH264 软件解码与低分辨率视频档位。上游公开基线以 890×240、目标 16 fps 输出并缩放；其声明适用 Tab5 P4 v1.x，不能直接视为本板 P4 v3.2 的性能验收。参考 [CarPlay-Tab5 README](https://github.com/sky18Dragon/CarPlay-Tab5)。

**推断：** 1280×452 是面板尺寸，不是可承诺的解码分辨率。转无线不会自动提高解码能力；新增压缩音频、网络转发、加密和缓冲会竞争 CPU/内存带宽。应先沿用可验证的低分辨率档位，再用真实手机的 SPS/PPS、Profile、LTR、帧率和显示耗时定档。

## 与现有有线实现的距离

本地代码审阅基线：`82b7f5882f449429d0248d8648cd60edc7b5d7f6` 加当前工作区的 Sila BSP 适配。本表描述源码，**不代表 Sila 板已经通过端到端验收**。

| 环节 | 现有基础 | 无线仍需完成或验证 |
| --- | --- | --- |
| 接入与认证 | USBMUX、Lockdown、USB iAP2、NCM；`main/iap2_client.cpp` 声明 `USBHostTransport` | Classic 发现/配对/持久化重连，或验证受限的 USB 设置实验路径；不能把 Lockdown trust 记录视为无线配对完成 |
| 网络与服务 | `main/airplay_service.c` 启动前要求 `ncm_host_ipv6()` 成功 | 抽象 USB/Wi-Fi transport，适配接口与地址作用域、服务发现、控制连接及断线状态机 |
| 视频与输入 | H.264 软件解码、PPA/显示、HID 触摸 | Wi-Fi 上真实视频、控制回传、丢包/断线恢复；保留解码预算 |
| 音频 | PCM、混音/ducking、麦克风接口 | 压缩编解码及协商、实际 Siri/通话双向音频 |
| 板级链路 | C5 SDIO 1 bit、40 MHz | AP 功能暴露、持续吞吐、延迟分布、音视频并发时的余量 |

源文件可与 [上游 iAP2 客户端](https://github.com/sky18Dragon/CarPlay-Tab5/blob/main/main/iap2_client.cpp)、[服务入口](https://github.com/sky18Dragon/CarPlay-Tab5/blob/main/main/airplay_service.c)、[音频接收器](https://github.com/sky18Dragon/CarPlay-Tab5/blob/main/components/airplay_session/airplay_audio.c) 对照；上游 `main` 会变化，应以本次本地基线和后续测试产物为准。

SDIO 1 bit×40 MHz 对应的单数据线原始位率约 40 Mbit/s（计算值），不是应用净吞吐。命令/帧开销、Hosted 传输、复制、Wi-Fi 重传、TCP 窗口和 P4 调度都会消耗余量。C5 数据手册的无线 PHY 速率也不能当作本板端到端吞吐。当前未实测，既不能据此宣告带宽不足，也不能承诺足够。

## 可执行的三条路线

| 路线 | 可以推进的工作 | 交付边界 |
| --- | --- | --- |
| 保持硬件，尝试完整标准无线 | 先补 AP、传输抽象、压缩音频，作为公共基础 | Classic 是已知硬件缺口；不能承诺完成标准首次无线配对和自动重连 |
| USB 初次设置后尝试 Wi-Fi | 明确实现 USB 无线设置消息及凭据持久化；验证手机入 AP、无线发现与媒体连接 | 属实验路线。即便某次成功，仍要证明拔线后会话、双方冷启动和多次重连；不能以 USB 交换 link key 推导无 BT 可行 |
| 增加 Classic 控制器或成熟接收模块 | Classic 方案先确认 HCI/主机栈、SDP/EIR、iAP2 可实现；模块方案先取得主机协议和数据样本 | 普通串口 SPP/音频蓝牙模块不等于 CarPlay 控制器；接收模块可能输出 H.264、原始视频或专有数据，仍需适配接口、触摸和音频，且带宽/引脚需复核 |

## 后续验证与停止条件

以下为计划，尚无本研究产生的通过记录：

1. **先保住有线基线。** 在本板验证 USB 连接、触摸、音乐、提示音和麦克风，记录实际视频解码/显示耗时、内存余量及现有状态机行为。
2. **独立测网络。** 验证 C5 5 GHz AP 与 P4 SDIO；测双向 TCP/UDP、长时间持续负载、延迟分位数、丢包、SDIO 错误。再与真实视频峰值和双向音频并发，不能只测平均码率。
3. **先证实控制路径。** USB 实验记录无线能力交换、手机授权、入网、发现及实际传输接口；如果手机必须等待 Classic，记录该阻塞点，不伪造成功状态或将有线媒体误记为无线。
4. **再补媒体。** 使用手机实际协商出的压缩格式，验证音乐/导航/Siri/通话，以及视频队列峰值、音画延迟、麦克风回声与断流恢复。
5. **单独验收重连。** 覆盖板卡冷启动、手机离开返回、Wi-Fi 开关、异常掉线和 USB/Wi-Fi 竞争；只有验证自动重连，才能承诺对应场景。实验性的手动入网不能替代这项。

可以承诺的是：现有有线协议与板级适配提供了研究基础，C5 具备 5 GHz 网络能力，缺口和验证路径已经明确。当前不能承诺的是：不改硬件完成标准无线 CarPlay、USB 一次配对后永久无蓝牙重连、1280×452 流畅解码，或任意外接模块免适配接入。

公开 WWDC 资料发表于 2016/2017 年，用于核对架构而非声称覆盖当前全部 CarPlay 规范；当前 iOS 行为、正式合规要求与本板运行结果仍需分别验证。本文引用的 Espressif 页面于 2026-12-01 核对，文档版本与本项目实际依赖须在实施时再次对齐。
