# CoreP4X：CSR8510 / BCM20702 无线 CarPlay 适配记录

更新：2026-12-09。对象为 CoreP4X + USB Classic Bluetooth + C6 AddOn，可搭配 StackChan Body。
Sila 评估仍在 [wireless-carplay.md](wireless-carplay.md)；本次蓝牙功能仅在 CoreP4X 配置编译。

## 当前实测与边界

CSR8510 已插入 CoreP4X USB-A。前一版已实测手机 SSP 配对、蓝牙和 Wi-Fi 两次 iAP2 认证、
AP 自动连接、RTSP Pair-Verify、type130 隧道、CarPlay 画面及操作；用户确认 Body HTTP 语音指令可用。
当时未提供无线压缩音频，iPhone 的输出列表没有 CarPlay，点 P4X 界面播放音乐仍从手机出声。

当前已写入 AAC-LC/type102 和 Opus/type100、101 音频实现。
板上自检通过：`result=0 ready=1 AAC=3 OpusRX=15 OpusTX=15`，32KiB 音频任务栈余量10872字节。
新版已由 iPhone 建立无线媒体连接并成功播放音乐，配对记录保留。
**用户已确认无线音乐播放成功、音质正常。导航混音、Siri 麦克风/回复和重连仍需分别验收。**

实机验证应用（发布前内部版本）SHA-256：
`99084589973d0bac0de56f4ba1f3e8d7399b0e30de6534ed18a0929fd7b1fb41`。
CoreP4X 1.1.0 已发布到 [GitHub Release](https://github.com/zhuzhe1983/sila_esp32p4xc5_carplay/releases/tag/corep4x-v1.1.0)，并提交 M5Burner，状态为公开、待审核；公共资料更新同样待审核。1.0.0 发布包保留。提交回执见 [publication.json](releases/corep4x-v1.1.0-publication.json)。

| 项目 | 实际状态 |
| --- | --- |
| USB-A CSR8510 | `0a12:0001`，full-speed，HCI6，manufacturer10，revision22bb |
| 端点 | HCI event IN81/MPS16，ACL IN82/OUT02/MPS64 |
| 控制器能力 | Classic/SSP 可用，ACL310字节/10包 |
| Bluetooth / Wi-Fi iAP2 | 前一版两次认证均收到手机接受；新版本已恢复可发现服务 |
| AP 媒体服务 | `192.168.4.1:7000`，IPv4 listener 就绪，Bonjour 注册成功 |
| 运行资源 | 新版等待连接时内部 SRAM 约36KiB；完整音频会话峰值待测 |
| 画面、触摸 | 前一版已建立无线画面和操作；新音频版日志也已建立 H.264 媒体，用户确认音乐播放 |
| AAC / Opus | 两种 AAC 采样率及四种 Opus 收发采样率通过板上合成音频自检 |
| 音乐 | 用户确认 P4X 播放成功、音质正常；日志为 AAC48kHz 立体声，认证/格式错误和 sink drops 均为0 |
| 导航、Siri、重连 | 已见 Opus24kHz speechRecognition 的 SETUP 和 PCM；实际识别/回复、插播恢复仍待验收 |
| 同 AP 的 Body HTTP/Siri | 用户确认前一版可用；新音频同时运行时仍需实测 |

VID/PID、地址及版本只表示实际读到的控制器数据，不证明芯片真伪。

| 用户采购的设备 | 商品链接 | 适配状态 |
| --- | --- | --- |
| CSR8510 | <https://www.vck.com.cn/?list_6/67.html> | 实物 USB/HCI/Host、无线画面及音乐播放通过；1.1.0 已提交 |
| Broadcom BCM20702 | <https://www.vck.com.cn/?list_6/65.html> | 保留 TODO，未做实物交叉测试；不猜测厂商补丁/固件 |

## 已实现的链路

USB adapter 复用 probe 客户端，USB owner 处理控制/event/ACL 端点；独立 RX worker
重新组装 H4 包并交给 Bluedroid，避免蓝牙协议回调阻塞 USB owner。发送立即复制，
队列有界、带 generation，旧会话的排队包不进入新会话。拔插释放等待 DMA 回调，
不取消共享 EP0，不复位其他 USB 设备。HCI preflight 的失败不循环重启整机。

实机最初触发了 IDF5.5.3 的多描述符 interrupt 短包断言：原驱动提交272字节请求，
控制器 event MPS16。现改为每次一个 MPS，独立组装完整事件；修正后实机稳定，
大于 MPS 的事件有回归测试。没有修改已安装 SDK。

Classic 使用 Host-only Bluedroid，自定义 USB HCI driver；C6 不承担 Classic Bluetooth。
关闭 Espressif controller 专用 vendor command 配置。配对用正常 SSP 六位数字比较，
手机和 P4X 分别确认，未自动接受；bond 由 SDK 存在 NVS。蓝牙名称为 `CoreP4X CarPlay`。
安全 SDP builder 在 BTU 线程建立真实 listener 对应的 iAP2/CarPlay record，
未调用 SDK 存在128位 RAW 编码缺陷的路径；不使用猜测的 Apple manufacturer EIR。
设备 Class 沿固定 LIVI 源码的 `20 04 20` car-audio class，未广告未实现的 HFP/A2DP profile。

无线 identification 使用实际控制器 BD_ADDR、Bluetooth group17 和 WirelessCarPlay group24，
不沿用 USB group16/NCM 接口。保留认证证书、challenge、真实 link ACK 和手机接受状态检查。
实现 `0x5702/0x5703` AP 凭据、`0x4e0d/0x4e0e` 通知、严格解析的 `0x4300` availability
及 wireless group1 的 `0x4301`。SSID、密码、channel 来自已生效的 AP 配置，不写入日志。
WPA2 凭据 security 与可选 StartSession security 分别处理，后者默认省略。

媒体网络可显式选择 NCM IPv6 或 AP 原生 IPv4/IPv6；RTSP、screen、event、timing、audio
按实际地址族创建、绑定和比较 socket。旧服务关闭后才换接口。默认 NCM 行为保持。
无线 receiver Bonjour、`/info` 与 `0x4301` 复用同一 receiver identity、公钥和实际端口。
蓝牙地址可在所有服务停止、生命周期锁保护下更新并重建 `/info`，覆盖先有线后无线及更换蓝牙棒。

AirPlay type130 接收使用已验证 Pair-Verify 派生的独立方向密钥、认证分帧和有界 APTransportPackage。
SETUP 匹配 `clientTypeUUID=E9459FD0-BCAD-4C45-820F-1E72447EF2F2`，
HKDF 使用请求 `seed`（数值十进制或原样有限长度字符串），与 streamConnectionID 分开。
缺失/不支持类型的 seed 拒绝；返回 type130、streamID1、实际 dataPort。
接收 `comm` 交给 iAP2，上行走加密 event `iAPSendMessage`，共用已附着 event 的序号/nonce。
Generic DataStream `cmnd` 编码只保留为未启用 API，不作为实际 iAP 上行。

同一个固件保留有线模式并由有线会话优先；切换先排空旧协议任务、监听和媒体资源，
不承诺无缝。当前硬件只运行所选 USB Host（`usb port a/c` 保存后重启），
不能据此承诺 USB-A 蓝牙棒与独立 Type-C 有线手机两个 Host 同时工作。

## Wi-Fi、Body 与限制

AP 沿用 `Carplay-Core-P4X` / `12345678`，HTTP80，8080兼容，
`http://stackchan.local/api/stackchan/mode` 和五个签名快捷指令保留。
无线 owner 在开放服务前 reserve radio，暂停已保存 STA 的连接/重试，使 AP channel 稳定，
并避免 Bonjour 从 STA 发布到其他网络；会话释放后恢复 STA。保留配置，不启用 NAT。
2.4GHz Wi-Fi iAP2 认证完成后释放 Bluetooth Host 内存并暂停蓝牙无线活动，失联时恢复等待连接的服务；新音频版本的释放/恢复流程仍需实际会话验证。

安装的 C6 ESP-Hosted 没有 vendor-IE RPC，Apple/Interworking AP IE **没有安装**，
对应 API 显式返回不支持。因此自动加入 AP、CarPlay 显示与手机接受情况必须实测，
不能用热点能连或 Bonjour 可见代替验收。Apple 公开说明推荐5GHz，也描述2.4GHz共存要求，
并非“2.4GHz绝对不可用”。

无线音频使用固定版本 `esp_audio_codec 2.6.2`：音乐为普通 type102 UDP 的 raw AAC-LC，
48kHz 立体声、每声道1024采样；type100/101 语音/导航为16/24/48kHz单声道 Opus。
接收按照 Opus ToC 处理实际包时长，麦克风上行编码20ms；所有采样率和播放速度保持原样。
Core 无线增加独立的 AAC 音乐播放通道，Siri/通话和导航不会替换音乐的播放 token；导航压低音量也覆盖音乐通道。
该通道回归在修复前复现失败，修复后 default/CoreWireless 两种配置均通过 ASan/UBSan。
RTP 经 ChaCha20-Poly1305 认证后才解码，带 nonce 重放窗口；媒体连接 ID 的退休历史有界保存，
拒绝已退休 ID 再次启用。type103 TCP 增强缓冲模式没有实现或广告。

无线能力只在 AP 接口且板上编解码自检通过后开放，CoreP4X 有线和 Sila 的 `/info` 资源保持原字节。
AAC 自检最初因要求重置后 PCM 逐字节相同而拒绝启动；实际解码采样数、格式和1kHz音调都正确。
现改为重置前后各完整播放合成测试序列并验证非静音音调、采样数和格式，不要求有损解码逐字节相同。
USB控制器消失时 SDK 某些 Host lifecycle 的 future 等待无强制取消；可能需设备重启恢复，
未通过冒险释放资源或复位共享 USB 总线伪装为热插拔已完整支持。

Body 的角度/速度、反馈与 STOP 保留，USB-A/Type-C/蓝牙棒不再作为禁止电机的条件。
本轮未从调试端发送电机动作。用户随后装回并控制 Body，日志已有舵机反馈；不重复执行电机演示。

## 验证与后续

通过：完整 CoreP4X 构建、`scripts/test_host.sh`、`scripts/test_crypto.sh`，
HCI 分片/长度、无线 TLV 黄金向量/异常输入、原生 IPv4/IPv6 UDP、
type130 认证/篡改/重放/分片及真实 TCP 生命周期测试、event 与 HID/ACK 共用 cipher 的语义测试。
两个独立审查问题已修复：Wi-Fi 控制任务本地失败时重建会话；先有线初始化导致的蓝牙身份不一致。
整体 gate 仍为 `needs-human`，不等于这些测试证明手机已可用。

当前音频构建、自检和刷写日志归档：
`artifacts/corep4x-wireless/20261209/compressed-audio`。
实机下一步：重连已配对设备 → 音乐是否出现 CarPlay 输出并从 P4X 出声 →
导航混音 → Siri 麦克风/回复 → 音乐恢复 → 同 AP Body HTTP → 断线重连和有线回归。

协议来源：[Apple WWDC722 无线音频要求](https://developer.apple.com/videos/play/wwdc2016/722/)、
[Apple WWDC717](https://developer.apple.com/videos/play/wwdc2017/717/)、
[IDF Host-only HCI API](https://github.com/espressif/esp-idf/blob/v5.5.3/components/bt/host/bluedroid/api/include/api/esp_bluedroid_hci.h)、
[PlayPort 固定版本](https://github.com/youcci/playport/tree/9a0882dd0ffe48e467b59d58b12d81391df55ade)、
[LIVI 固定版本](https://github.com/f-io/LIVI/tree/6f08c8c82634d3ec661b164df91d191c984267bf)。

Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI)。许可和确切代码来源见
[THIRD_PARTY_NOTICES](../THIRD_PARTY_NOTICES.md) 与组件 `NOTICE.md`。


2026-12-09 认证入口修正版日志：`/tmp/corep4x-wireless-auth-{build,host,flash,live}.log`；
此前手机配对/身份通过而本机缺 provider 的日志为 `/tmp/corep4x-wireless-iphone-live.log`。
归档位于 `artifacts/corep4x-wireless/20261209/auth-provider-fix`。本次没有清除配对记录。


## CarPlay Ultra 名称与多屏说明

用户报告 iPhone 连接显示为 CarPlay Ultra。当前源码的设备名称为 CoreP4X CarPlay，
所有 CoreP4X `/info` 模板都只声明一个 display；不能凭手机显示的名称判断已实现 Ultra。
具体名称触发条件未确定，未为此改动设备能力或配对缓存。

现有接收端有 type110/111 两个视频接收 slot 的基础，但 media bridge 通过 `selected`
选择一路，共享解码与显示输出，尚未完成双屏同时渲染。实现副屏需要声明独立显示用途和尺寸，
确认手机实际协商并发送对应内容，分别维护流、解码状态和输出；不能只给 `displays` 增加一项。
当前 H.264 是软件解码，应先验证低负载主屏/仪表副屏，再评估双视频的 CPU 和内存。

完整 Ultra 还包含 iPhone Remote UI、车端 Local UI、Overlay UI 和 Punch-through UI 的合成，
以及车况数据、控制接口和车型专属资源包；多屏视频接收只是其中一部分。
依据 [Apple WWDC24 架构说明](https://developer.apple.com/videos/play/wwdc2024/10111/)；
产品范围见 [Apple CarPlay Ultra 发布说明](https://www.apple.com/newsroom/2025/05/carplay-ultra-the-next-generation-of-carplay-begins-rolling-out-today/)。
