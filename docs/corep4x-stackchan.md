# CoreP4X 与 StackChan Body

**2026-12-09 更新：CoreP4X 1.1.0 已实现 CSR8510 + C6 AddOn 无线 CarPlay，用户确认无线音乐播放和音质正常。**
硬件要求、首次配对和烧录说明见 [1.1.0 发布说明](releases/corep4x-v1.1.0.md)。以下保留按日期记录的联调过程，旧条目中的无线 TODO 不代表当前版本状态。

本板型运行同一套有线 CarPlay 接收端，在设备的 OEM 设置入口内增加 StackChan 控制。Sila 仍是默认板型；CoreP4X 的引脚、底座代码、C6 网络依赖和构建配置独立选择。

最新实机基准（2026-12-07）：用户确认同一 Body 在 CoreS3 完整官方固件
`StackChan-UserDemo V1.6.2` 上左右转、抬头均正常。此前自制 P4X/S3 诊断共同失败，
不能作为底座电机或共同供电损坏的证据；此前过早转向拆机/硬件检查的判断不成立。
后续以这个成功版本为基准排查本项目的软件适配与诊断逻辑。P4X 后续时序修正版已成功读到
两轴反馈（ID1=458、ID2=622），动作演示已开放；演示的实际运动效果仍待用户观察。

当前 CoreP4X 默认配置和实机已开启 `STACKCHAN_MOTORS_ENABLED=y`，关闭 `STACKCHAN_MOTOR_TEST_ONLY`。
开机仍保持VM关闭、UART引脚释放且不探测或动作；成功的显式Detect记录仅用于开放控件，
不恢复模式，也不把旧位置用于运动。Idle、Dance、Alert、Center及角度控件已开放。
每次从停止启动动作均重新读取反馈和限位。用户已明确取消 USB 插线对电机的限制：
USB-A、Host Type-C、后方供电/调试及 CarPlay 连接均不再作为拒绝或中止运动的条件。
Night、纯RGB、STOP、音量及有线CarPlay不依赖电机动作。首次没有成功检测记录时仍需Motor test → Detect。

当前版已写入的电气时序修正：启动仅分配UART控制器，TX39/RX12为无上下拉的输入；
离线Detect先确认VM关闭、等待至少250ms，再开VM并保持串口引脚静默1000ms，
之后才连接UART并读取反馈。关VM前再次释放TX/RX；不再在舵机供电启动期间反复发送关扭矩。
这段通信修正已通过P4X双轴离线反馈检测。不能将通信成功或界面解锁等同于所有动作效果已经验收。

## 构建与刷写

```sh
source ~/.espressif/frameworks/esp-idf-v5.5.3/export.sh
./scripts/build.sh --board corep4x --software-auth
idf.py -B build-corep4x -DSDKCONFIG="$PWD/build-corep4x/sdkconfig" -p /dev/cu.usbmodem2143401 flash monitor
```

不嵌入实验认证材料时去掉 `--software-auth`。该构建使用 `build-corep4x/sdkconfig` 和 `config/corep4x.partitions.csv`，不覆盖 Sila 的本地配置。CoreP4X 的新分区布局会替换官方演示程序；不要用 Sila 的 `release.py` 打包或套用 Sila 的分区保留说明。

Sila 仍使用 `./scripts/build.sh`，CoreP4X 的 C6 依赖仅由 `--board corep4x` 引入。需要修改 CoreP4X 配置时，同样指定独立的 SDKCONFIG 和构建目录。

## 硬件映射

| 功能 | CoreP4X / StackChan 配置 |
| --- | --- |
| 内部 I2C | SDA11、SCL9，共用 M5-Bus 内部总线 |
| CoreP4X IO 扩展器 | **0x4F**，按上电默认的 100kHz 访问并回读确认，不能误用底座的 0x6F |
| 显示 | ST7102，480×480 RGB888，2 lane 700Mbps，DPI 24MHz，双帧缓冲；按底座安装方向旋转 180°，触摸与视频同步 |
| 触摸屏 | CST3530 0x58，GPIO1 中断；IOE1 IO8 复位；先按原厂配置镜像 X/Y 到面板原生坐标，再由 LVGL 同步显示旋转 |
| LCD 电源 / 复位 / 背光 | Core IOE1 IO10 / IO11 / IO9；背光 PWM0 50kHz |
| 扬声器 / 麦克风 | ES8311 0x18、ES7210 0x40；MCLK2、BCLK6、WS4、DOUT3、DIN5 |
| SD | SPI2：CS50、MOSI7、MISO8、CLK10；挂载失败不格式化 |
| CarPlay USB | 可重启选择 USB-A 高速或 Type-C 全速主机；当前实机选择 Type-C（microSD 同面，POWER OUT ONLY），已进入 CarPlay Streaming。IOE1 IO2 / IO4 分别供电；后方调试独立 |
| 电源 | M5PM1 0x6E，读取版本和电池电压；RGB 启动时仅确保电源配置 0x06 的 BOOST_EN bit3 开启，为 M5-Bus BUS_5V 供电，不重写充电策略及其他电源位 |
| 底座 IO 扩展器 | **0x6F**，IO1 控制舵机 VM，IO14 控制 12 颗 RGB |
| 舵机 | UART1，1Mbps，TX39 / RX12（M5-Bus 21 / 22），Yaw ID1、Pitch ID2 |
| 顶部触摸 | Si12T 0x68，前 / 中 / 后三分区，不是二维触摸板 |
| C6 AddOn | SDIO CLK43、CMD44、D0/1/2/3=45/46/47/48，RESET42 |

IOE1 的 IO1…IO14 是一开始编号的名称，对应寄存器 bit0…bit13。舵机采用 SCS0009 的大端字序协议，默认原点 yaw=460、pitch=620，可在 menuconfig 中配置；不改舵机 EEPROM 或校准。未确认的位置反馈和轮转模式不允许启动位置巡逻。

## 设备端控制

未连接 iPhone 时可点屏幕上的 `Device settings`；连接后点击 CarPlay 的 `CoreP4X 设置`图标，打开同一个设备页面。

- `Device`：原有音量、屏幕亮度和返回 CarPlay。
- `Body`：独立 Red / Green / Blue 常亮测试、Night 呼吸、STOP 与 RGB 亮度；动作模式、回中和角度控件在电机不可用时禁用。内容可上下滚动。
- `Wi-Fi`：C6 原热点名称/密码、`stackchan.local`、现有 Wi-Fi 连接状态与 DHCP 地址；在网页填写现有 Wi-Fi 名称和密码。
- `Video`：CarPlay 分辨率与界面大小，分别设置；`Save` 保存到下次重启，`Save & restart` 保存并重启，重启前先停止底座运动。

`Video` 提供 320×320、400×400、480×480 三档，当前均请求最高 16fps。后两档是实验档，沿用视频性能检测与下一次启动回退机制；帧率预算修订后，旧版已接受的高分辨率也会重新试跑。物理面板始终为 480×480，低分辨率视频由 PPA 放大到面板；更高分辨率不会自动放大图标。请求的最高帧率不等于实测帧率，静止画面也不会持续发送新帧。

依用户要求，设备的分辨率选项已去掉 fps 字样，避免将请求上限误认为实测帧率。

界面大小提供 Normal、Larger、Largest 三档，通过上报显示尺寸请求 iPhone 调整布局（对应 47×47、38×38、31×31 mm），不改变视频像素、帧率、屏幕比例或 HID 触摸范围。用户反馈这台 iPhone 上没有明显效果，故已去掉 125% / 150% 的倍率标注，明确提示手机可能忽略该请求；不能指定固定 2×2 图标网格。默认保留 Normal。

分辨率与界面大小均在接收端重启后生效，重启前不会修改正在使用的 `/info` 或 HID 范围。仅重新插拔手机不会重载这些启动时缓存的参数。设置存于 CoreP4X 专用 NVS，不影响 Sila；即使手机不接受某档参数，也能从断开手机后的 `Device settings` 进入 `Video` 改回普通档。

启动时始终停止，不自动恢复运动。Night灯效可在返回CarPlay后继续运行；
USB 接入不再中断动作演示，位置反馈、角度/速度限位及 STOP 仍有效。

| 模式 | 行为 |
| --- | --- |
| stop / 停止 | 停止运动、关闭电机供电、熄灭 RGB |
| idle / 张望 | 以进入时实际姿态为中心，水平约±30°、俯仰约±4°随机张望，受设置范围约束 |
| dance / 跳舞 | 围绕进入时姿态水平约±25°、俯仰约±6°摆动，并多色闪烁；未做音乐节拍识别 |
| night / 小夜灯 | 暖色 RGB 呼吸，电机关闭 |
| alert / 预警 | 保持进入时俯仰，红蓝分区闪烁，从当前水平位置开始遍历允许的水平范围 |

默认水平范围 ±128°、俯仰 5–85°；可收窄水平范围至 ±10°。所有入口共用边界校验和速度限制。预警的“全范围”指配置的水平位置范围，不使用连续无限旋转。依用户最新指示，USB 插线不再作为运动限制。

切换动作不自动归位，每次先读取实际位置作为新动作基准；已经在运动时切换也重新读取，
不沿用上一动画的目标。只有主动点Center才回到yaw=0及最接近工厂零点的允许俯仰
（默认5°）；角度滑块仍是用户指定的绝对目标。当前姿态若超出设置范围，目标取最近边界并限速靠近。
如果旧版已把头抬高，相对动作会保留该仰角，需要先主动点一次Center；相对动作并不等于自动平视。

顶部前→中→后滑动切到下一个模式，反向切回上一个，循环顺序为：停止 → 张望 → 跳舞 → 小夜灯 → 预警 → 停止。三个分区有时间顺序和去抖校验，长按中区 1.2 秒停止。无法区分独立的左右手势；屏幕提供模式按钮。

## Siri 快捷指令

CarPlay OEM 图标通过 `requestUI` 打开板端页面；固件没有 Siri 识别文字回调。这里使用 Siri 运行 iPhone 快捷指令，再访问 C6 本地 HTTP 接口。

HTTP 与本地 Body 控件使用相同反馈、角度及 STOP 控制；用户已取消 USB 对电机的门禁。

1. 在 iPhone 连接 `Carplay-Core-P4X`，密码 `12345678`。
2. 用 Safari 打开 `http://stackchan.local/` 或备用地址 `http://192.168.4.1`，首页可直接控制五个场景。
3. 点场景的“添加 Siri 指令”，打开下载的已签名 `.shortcut` 文件，确认添加。
4. 首次运行允许需要的网络访问，然后对 Siri 说“机器人跳舞”等页面列出的中文名称。

也可在首页“连接现有 Wi-Fi”保存 2.4 GHz Wi-Fi，等待显示 DHCP 地址后，
把手机切回同一局域网，继续通过 `http://stackchan.local/` 访问。
原 `Carplay-Core-P4X` 热点保留；没有开启 NAT 或互联网转发。
新下载的快捷指令使用 `.local`，已安装固定 `192.168.4.1` 的旧版需要重新添加替换。
路由器访客隔离或 VPN 拦截局域网时，域名也可能不可达；网页和设备 Wi-Fi 页显示实际 DHCP IP 作为备用。

无需手工填参数。若自行编排，接口是 POST `/api/stackchan/mode`，JSON 只有一个
`mode` 字段，值为 `stop`、`idle`、`dance`、`night` 或 `alert`。

```sh
curl -X POST http://192.168.4.1/api/stackchan/mode \
  -H 'Content-Type: application/json' -d '{"mode":"idle"}'
curl http://192.168.4.1/api/stackchan/status
```

成功请求返回 202 `accepted`；硬件缺失或舵机不可用返回 503，未知模式或不合法 JSON 返回 400。
状态接口返回当前模式、底座/舵机/触摸状态和采样角度。默认 HTTP 80，8080 保留兼容接口。

该热点不提供互联网，Siri 可能需要 iPhone 的蜂窝数据。iPhone 上的快捷指令权限、锁屏运行、无互联网热点与实际 Siri 联动仍须在手机上验证。C6 失败不会阻塞有线 CarPlay 和底座界面；必须安装兼容 ESP-Hosted 的从机固件。

屏幕 Body 与顶部触摸直接控制本地底座，不依赖 Wi-Fi。Wi-Fi 目前仅用于网页及 Siri 快捷指令的 HTTP 访问，不代表无线 CarPlay。用户明确要求未来两者共存：后续无线 CarPlay 网络接入后，HTTP 控制作为该网络上的附加服务，复用同一网络，不要求手机另切控制热点，并一起验证媒体、Siri、HTTP 控制与连接资源。该共存目标留待无线 CarPlay 适配时实现和实测。

## 诊断与验证

USB 串口支持 `sc status`、`sc rgb 255 0 0`、`sc brightness 30`、`sc mode night`、`sc stop`、
`sc detect`、`sc wifi`、`sc net`、`usb port` / `usb port a|c`、`usb diag` 及校准命令。
`sc net` 只读检查 AP 地址/客户端和本机 HTTP80/8080 响应；`usb diag` 只读回读 USB/IOE 状态。
亮度与角度配置仍经公共边界校验，实际运动前仍读取有效反馈。调试命令与界面及 HTTP 使用相同控制层。

`./scripts/test_host.sh` 验证模式、运动边界/速度、灯效、触摸手势、SCS 校验和、各板视频档位回退和 HID 声明。`./scripts/test_ui.sh` 渲染 Sila 1280×452 与 CoreP4X 480×480 的实际 LVGL 页面，检查配对、音量/亮度和底座控制。主机测试不能证明物理声音、亮度或完整手机 CarPlay 会话。

## 已采购的 USB 经典蓝牙设备（后续适配）

用户于 2026-12-06 确认采购，设备尚未到货。芯片型号是供应商声明，待读取实际硬件信息核对。

| 供应商声明的芯片 | 购买页面 | 当前状态 |
| --- | --- | --- |
| Broadcom BCM20702 原厂芯片 | https://www.vck.com.cn/?list_6/65.html | 已采购，待到货 |
| CSR8510 原厂芯片 | https://www.vck.com.cn/?list_6/67.html | 已采购，待到货 |

两款分别记录 VID/PID、USB HCI 接口、HCI/LMP 版本、BR/EDR 能力、固件加载需求、配对和热插拔结果。不得把一种芯片的初始化结果套用于另一种。USB 蓝牙不等于无线 CarPlay：还需要经典蓝牙的 iAP2 / RFCOMM 流程和 Wi-Fi 上的无线 CarPlay 会话。C6 只支持 2.4GHz Wi-Fi 和 BLE，不能代替外置经典蓝牙。蓝牙与无线 CarPlay 依用户最新安排留待后续一起适配，不纳入本次已刷入功能声明。

## 资料与来源

- [CoreP4X 官方资料](https://docs.m5stack.com/en/core/CoreP4X)
- [M5CoreP4X-UserDemo](https://github.com/m5stack/M5CoreP4X-UserDemo)，提交 `2bd4c4435ccb2d9deebe5783bf3b4fb3aed80923`：引脚、时序、ST7102 初始化表、CST3530 协议；`st7102_init.h` 保留原 Apache-2.0 声明，提取实际 480×480 面板命令表，驱动实现为本项目代码。
- [M5IOE1](https://github.com/m5stack/M5IOE1)，提交 `8401119bf171cb8f906fbe22e7490989077bbee8`；[M5PM1](https://github.com/m5stack/M5PM1)，提交 `315d2899c863ae34b59197392b9f4c59490751ef`：寄存器定义和位序核验。
- [StackChan Body 官方资料与原理图](https://docs.m5stack.com/en/base/StackChan_Body)
- [StackChan-BSP](https://github.com/m5stack/StackChan-BSP)，提交 `e2f3b02dbe7f28e26a02adc72bef3aa2c545e4a0`：底座寄存器、舵机位置换算和顶部前中后映射；本项目没有复制其 Arduino 驱动代码。
- [Apple：Siri 运行快捷指令](https://support.apple.com/guide/shortcuts/welcome/ios)
- [Apple：Developing Wireless CarPlay Systems](https://developer.apple.com/videos/play/wwdc2017/717/)
- [BTstack 芯片清单](https://bluekitchen-gmbh.com/btstack/chipsets.html)

## 2026-12-06 冷启动修正

已定位此前黑屏的启动循环：Core IOE1 上电默认使用 100kHz，而首次实现直接按 400kHz 访问，刷写后沿用了原厂状态时正常，断电后寄存器读取失败，音频初始化随之触发 abort，屏幕和 USB Host 尚未启动。现改为每次在 100kHz 下等待并读取 UID、版本与 I2C 配置，关闭该总线设备的 I2C 睡眠、回读配置后再允许启动外设。USB 地址 ACK 不再作为初始化完成的依据。该修正仅影响 CoreP4X。

连接 iPhone 后还出现过 NCM 成功、USBMUX 返回 `ESP_ERR_NO_MEM` 的情况。CoreP4X 现启用 P4 支持的 USB DWC PSRAM DMA，将 USB 传输数据、描述符以及仅供 CPU 使用的 USBMUX 待发送队列放入 PSRAM，并为内部内存保留 64KiB。实机已完成 USBMUX、Lockdown/CarKit TLS、iAP2 认证和 AirPlay 会话，重启后约 10 秒进入 320×320 投屏；采样日志中解码错误与显示提交失败均为 0。Sila 的 USB 内存配置与队列布局保持原样。

触摸原始坐标须先按官方配置镜像 X/Y，才能与 ST7102 原生画面一致，再交由 LVGL 处理安装方向的 180° 旋转。此前遗漏原生坐标补偿，导致画面旋转后点击位置不对应。已补齐，用户已确认触摸恢复。

## 2026-12-06 帧率与音频修正

此前 480 档仅上报最高 6fps，限制过于保守。实机 480×480 变化画面采样中，平均解码约 26.9ms、显示提交约 4.9ms，且没有拒收或解码错误，因此将 400 / 480 档的请求上限提高为 16fps。升级后的 480 档首段约 22 秒变化画面采样为 14.1fps，拒收、解码错误、显示提交失败均为 0；旧 6fps 档相近时长采样为 5.6fps。两轮画面内容不完全一致，这些是实机运行观测，不是同一份码流的解码速度基准。没有声称将解码器本身加速，也没有跳过参考帧来伪造帧率。

新增 C6 HTTP 控制后，原来的 10 个 socket 预算不够：CarPlay 的 RTSP、事件、视频监听/连接与时钟通道占 7 个，HTTP 服务自身占 3 个，音频还需额外的 UDP 数据与控制端口。此前媒体反复 SETUP 却没有建立播放通道，导致 Emby 无法开始播放、导航和 Siri 无声。CoreP4X 改为 `CONFIG_LWIP_MAX_SOCKETS=24`，Sila 保留 10；同时补齐音频 socket / bind / 任务分配失败日志和初始化失败时的麦克风缓冲释放。

修正后已观察到导航 type101 / 8kHz 和媒体 type100 / 48kHz 的加密 PCM 数据进入播放队列，采样中鉴权错误、格式错误、丢包、播放缓冲欠载均为 0。用户随后确认“声音恢复，滑动更流畅”。本轮没有单独验收 Siri 麦克风的完整交互。

## 2026-12-07 RGB 专项测试

按用户“当前不能测试电机，只能测试 RGB”的约束，关闭开机舵机探测及 UART，VM 保持关闭，屏幕动作按钮与角度控件禁用。RGB 增加不依赖电机的 Red / Green / Blue 常亮入口；Night 继续提供暖色呼吸，STOP 熄灯。亮度仍使用同一份配置，并修正了初次加载保存亮度时的滑块标题。

根据官方 Touch 板原理图，12 颗 WS2812C_4020 使用 BUS_5V，区别于底座舵机 VM。现显式确保 CoreP4X 的 PM1 BOOST_EN 开启并回读；本次日志是 `1f->1f`，说明测试前该位已经开启，不能据此认定供电未开启是此前现象的根因。

串口分别执行三色常亮、Night 与 STOP 均返回成功，状态错误码为 0、电机不可用；第二轮每色停留 10 秒，最后保留 30% 亮度的 Night。用户确认三色常亮正常，但呼吸有台阶和绿色闪现。

原呼吸算法先生成 RGB888，再降亮度，最后截成 RGB565；低亮度时红/蓝可能被截掉，只剩绿色。现先按实际 RGB565 红色级数确定亮度，再推导暖色色相，避免绿色单独出现；取消每三次循环才更新 LED 的限制。第一轮修正后，用户确认“更顺了，没有绿闪”，并希望继续细化。

进一步将亮度小数步长交错分摊至 12 颗灯，左右平均亮度差控制在一个量化级以内，呼吸谷底略抬高；Night 循环间隔由 20ms 改为 10ms（实际刷新还受 I2C 事务耗时影响）。主机测试覆盖 30% 亮度下至少 80 个组合亮度级、逐步变化上限、无纯绿闪和左右平衡。底层 RGB565 仍有限制，不能宣称每颗灯获得独立 8bit 硬件调光。

细化版已写入，实机两次状态读取均为 Night / 30% / error=0 / servos=0，CarPlay 也重新进入 Streaming；灯光保持呼吸，供用户继续观察。用户已反馈“还行吧，先这样吧”，本轮保留该灯效，不再继续调整。

预警按用户要求采用左右各六颗独立分区、一侧蓝一侧红、固定配色交替亮灭，不再让整条灯统一变色或交换两侧颜色。程序暂按前六颗蓝、后六颗红；与实物左右的对应关系尚未专项验收，当前不启用预警电机动作。


## 2026-12-07 离线电机测试版

用户反馈 USB-A 线限制俯仰、底座 Type-C 线限制水平转动，并授权先写入测试固件。本版在 `Settings → Body → Motor test` 提供本地离线入口：

1. 拔掉 iPhone USB-A 和底座调试 Type-C，确认电池能继续给 CoreP4X 屏幕供电，再打开测试页。若拔线后熄屏，先解决供电，不做电机测试。
2. `Cables unplugged: detect` 临时开启 VM，启动期间重复发送关扭矩指令，分别读取 ID1、ID2 的位置及 EEPROM 角度上下限，随后关闭 VM。不会回中、使能扭矩或写 EEPROM。任一反馈不合法时，点动按钮保持禁用。
3. 两轴均有效后，Yaw/Pitch 的正负按钮每次仅改变一个舵机约 2°（6 raw，实际 1.875°），单次耗时约 400ms。每次重新读取两轴反馈及限位；先在扭矩关闭时写入并回读当前目标，确认后才使能选中轴并下发小步目标。另一轴保持无扭矩。点动期间读取反馈，完成或异常后关扭矩并关闭 VM。
4. 点动目标限制在最近一次检测位置的 ±5°（16 raw）以内，并取 EEPROM 限位与 StackChan 0..1000 范围的交集；不把当前位置钳到预设角度。STOP、返回、离开设置或断开 CarPlay 关闭测试页时取消未完成操作，重新检测后才能点动。

固件使用 USB Serial/JTAG 的主机 SOF 连接状态以及 USB Host 已枚举设备数拦截仍连接电脑或 iPhone 的请求，执行中约每 20ms 再检查。USB Host 尚未启动时拒绝测试。该检查不能识别纯供电线或尚未枚举的插线，因此屏幕明确要求先拔掉两条 USB 线；不能把软件检测当作机械避线措施。没有自动测试、循环摆头或开机动作。

本轮主机检查覆盖点动原始位置/方向/限位/累计窗口、无效反馈与不自动回中，实际 LVGL 检查覆盖 USB 拦截提示、检测中禁用点动、检测成功后的单轴按钮、STOP 与返回。舵机是否回应和实际动作均须在设备拔线后确认；连接 Mac 期间只核验开机 VM 关闭与诊断入口可用。

写入与启动验证：测试固件已通过 `/dev/cu.usbmodem2143401` 写入，esptool 校验成功。应用 SHA-256 为 `72725d8daff67b95c27e419dd60b95d70b79f04ffe57228e032417e71328fefd`。启动日志实际回读 `Body OUT0=00`，提示 `VM off, no startup probe, test-only=1`；屏幕/触摸正常初始化，串口只执行只读 `sc status`，返回 `body=1, servos=0, touch=1, mode=stop, error=0, motor_test=1, test_only=1, test_state=0, raw=[-1,-1]`，表示尚未检测舵机。没有通过 Mac 触发电机检测或运动。构建、主机测试、Sila/CoreP4X 两种 LVGL 界面检查均通过；日志保存在 `/tmp/sila-corep4x-motor-test-{build,host,ui,flash,live}.log`，界面截图为 `artifacts/corep4x-ui-motor-test.png`。下一步由用户拔掉两条 USB 线后确认电池供电，再在设备屏幕上执行检测和小步测试。


## 2026-12-07 两轴检测失败的后续诊断

用户在离线检测中实际看到 `ID1/ID2 raw=-1, error=264 (ESP_ERR_INVALID_RESPONSE)`，两颗舵机均未读到有效位置，电机运动尚未验收。当前代码此前把零字节超时与损坏回包一并返回 264，单凭该界面不能判定接线、供电还是数据解析问题。重新核对官方 CoreP4X M5-Bus 表和 StackChan Power 原理图：TX39/RX12 分别对应总线 21/22，原厂 BSP 使用 1Mbps、Yaw ID1/Pitch ID2，未发现该映射有误。

本次修正显式初始化 RX12 的 GPIO 输入/上拉，释放 P4 LP/RTC 复用，再连接 HP UART1；TX39 先复位 GPIO 再连接 UART。ESP-IDF 的 UART matrix RX 分支只使能输入及连接矩阵，不显式选择 GPIO 功能，原实现缺少这步完整初始化。启动输出两脚修改前后的 GPIO 配置供核查；这是一项初始化修正，是否解释本次实机失败仍待离线复测。RX FIFO 阈值设为 1，接收超时为 2 个 UART 符号，便于接收短反馈帧。

接收改为在有界 64 字节流中查找匹配 ID、长度和校验和的应答，跳过噪声、其他长度的 ACK 和原样 READ 请求回显。没有字节时返回 263（TIMEOUT），有字节但无有效帧返回 264；有效帧的舵机故障位单独保存并拒绝点动。每次读取最多重试三次，单次 50ms；读取中也检查 STOP 和 USB 重新连接。校验或舵机故障仍不会放开电机动作。

每次离线检测记录 Body INA226 电池电压及分流电压换算电流（0x41，明确不是 CoreP4X 未装电池接口的约 0.1V）、VM GPIO 输出/输入、两轴请求寄存器、收包字节数/前16字节/故障位/重试数、原始位置和错误。VM GPIO 高电平不等于已测得实际舵机电源电压。VM 关闭后才更新公开诊断，并将检测或失败结果写入 `stackchan/last_test` NVS；重连电脑引发复位时仍可通过只读 `sc diag` 取回。恢复诊断不会恢复测试授权或开启 VM。

失败页面显示 `no reply` 与各自错误码，并在有数据时显示 `Body ...mV | RX ... / ... bytes`。如果无法确认关 VM，明确提示关机。新增主机用例覆盖带噪声/ACK/请求回显的数据流、错 ID、坏校验和、分片和带故障位的有效帧；LVGL 检查覆盖失败页与点动禁用。连 Mac 时仍只读启动日志和状态，不发起舵机检测。

新版已写入并校验成功，应用 SHA-256 `3edd068ae917eee03be70e248c396efb3b68b996e267a45a24999898acac8ff8`。启动实测 GPIO12 原来为 `FuncSel: 0 (IOMUX)`，显式初始化后为 `FuncSel: 1 (GPIO)` 并连接 `GPIO Matrix SigIn ID: 13`（UART1 RX）；GPIO39 为 `SigOut ID: 13`（UART1 TX）。这确认了原 RX 引脚确实未处于普通 GPIO 矩阵功能，原 UART matrix RX 路径未显式切换该功能；修正后的路由已核对。电机是否正常应答仍需下一次离线检测。

连接 Mac 期间再次确认 `Body OUT0=00`、`mode=stop`、`motor_test=1/test_only=1/test_state=0`，未执行检测或运动。`sc diag` 返回 `version=0`，明确表示新版尚未产生离线记录；其余零值不代表已经测量。构建、完整主机检查、Sila/CoreP4X LVGL 检查均通过，串口已关闭。日志为 `/tmp/sila-corep4x-motor-link-{build,host,ui,flash,live}.log`；新增失败页渲染为 `artifacts/corep4x-ui-motor-fault.png`。


## 2026-12-07 再次失败后的串口与线路检查

用户再次看到 Motion disabled，随后确认电机此前未在其他固件/主机上测试过，手动转动没有明显阻碍。读取已保存的离线记录 `/tmp/sila-corep4x-motor-link-failed-live.log`：`power_error=0, off_error=0, vm_out=01, vm_in=00`；Body INA226 电池从 4108mV 到 4101mV，分流电流从约 242mA 到 281.25mA；ID1/ID2 读取寄存器 56 各重试三次，均为 **0 字节 / TIMEOUT 263 / raw=-1**。这表示仍没有通信反馈，不是位置限位检查失败。GPIO 输入值不能代替实际 VM 电压测量；电流增加也不能独立证明两个舵机各自供电正常。

在 VM 确认关闭时执行 `sc uartcheck`：由唯一 UART worker 临时把 UART1 RX 接到实际 TX39 的 GPIO 输入路径，发送不含 SCS 帧头的八字节测试图样，然后恢复 TX39/RX12。实际结果 `ESP_OK, sent=8, received=8, match=1, tx_edges=40, baud=1000000, restored=ESP_OK, VM=off`，八字节逐一吻合。此自检不调用 motor_test、不打开 VM、不查询或驱动舵机，也不自动在开机时运行。原始日志 `/tmp/sila-corep4x-motor-uart-pad-check.log`。它证明 P4 串口和 TX39 实际引脚回读正常，不能代替对底座舵机的检测。

诊断版增加 PCNT 硬件边沿计数，分别监听 TX39 和 RX12，并记录 UART 帧错误/缓冲溢出。无逐位 GPIO 中断，不增加软件 UART。发送期间 RX12 也可能看到收发转换电路的瞬态/回显，自检中就记录到 18 个 RX12 边沿，因此 RX 有跳变不能直接等同于舵机回包；另记 TX 完成后的 RX 边沿数，并仍以有效 SCS 回包为准。新诊断结构为 version=2，不把旧结构误读成新字段；此前 version=1 实测记录已经保留在本地日志。

本次 Detect 在原位置读取完全失败、两轴 raw 均为负且未取消时，增加只读 PING 搜索：ID1/ID2 分别检查 P4 控制器端的 1000000/500000/250000/128000/115200/76800/57600/38400 波特率；如未找到同速的一对，再在首个观察到的速率或默认 1Mbps 上搜索 ID0..31（跳过已查的 1/2）。搜索改变的是 P4 UART 速率，不修改舵机 ID、波特率、工作模式或 EEPROM。仅收到无故障且校验有效的 PING 才记为发现；回显不能通过校验规则。找到非标准 ID 时仅记录，不猜测它对应哪个轴。

只有 ID1/ID2 在同一速率都应答时，才在该速率发关扭矩指令，并重新读取两轴位置及模式/角度限位；反馈全部有效才允许原来的单轴点动。搜索过程中无目标位置或转动指令，STOP/插回 USB 会取消。正常检测仍先按当前已知速率读取，不总是扫描。搜索次数和发现的 ID/速率、线路计数一同在 VM 关闭后保存，重连 Mac 通过 `sc diag` 读取；首次全搜索需等待数秒。

主机新增 PING 请求/应答固定字节校验及拒绝回显；LVGL 覆盖搜索发现提示，且“VM 关闭未确认”的提示优先级高于发现结果。完整主机测试、Sila/CoreP4X 界面检查、固件构建均通过。电机通信和实际动作仍待下一次离线测试，不能据此宣称已经修复或排除硬件问题。

搜索版应用已写入并校验，SHA-256 `c63cb053f57940ad710665eee7aef21559aa2da0909a92cfd0bcfa0634ed37b3`。再次执行关闭 VM 的 pad 自检，仍为 8/8 字节一致、TX40 个边沿、UART 1Mbps、引脚恢复 ESP_OK；随后只读状态为 `stop/test_only=1/test_state=0/raw=[-1,-1]`。屏幕、触摸和 C6 控制 AP 初始化正常。没有在 Mac 连线时执行 motor_test、搜索或点动。日志 `/tmp/sila-corep4x-motor-search-{build,host,ui,flash,live}.log`，串口已关闭。下一步需用户拔线后完成一次 Detect（完整搜索约数秒），再接回 Mac 读取 version=2 记录；若连续无应答，依据线路计数和搜索结果再定位供电/接触/通信配置，不宣称手动转动正常即可证明电机电气正常。


## 2026-12-07 搜索版离线实测结果

用户完成 Detect 并接回 Mac，读取 `/tmp/sila-corep4x-motor-search-result.log`：version=2，Body 电池 4106→4103mV，电流 242.25→265.5mA；`power_error=0/off_error=0/vm_out=01/vm_in=00`。ID1 的请求 TX39 计数 28 个边沿，ID2 为 30 个边沿；两次在 RX12 均计数 **0 边沿**（TX 后也为 0），收包 0 字节、UART frame/fifo errors 均 0，实际波特率 1Mbps，三次重试 TIMEOUT 263。只读搜索共 46 个 PING、0 个有效应答。此前 P4 UART pad 自检 8/8 正常，因此最新证据将问题集中到 P4 引脚至底座之间的链路/供电，仍不能据此判断某个具体器件损坏。

再次核对原理图：CoreP4X 20261112 版第6页 M5-Bus pin21=G39、pin22=LPG12_IO；Stamp-P4X 20260624 图中 G39 的 VDDPST_5 接 SOC_3.3V，LP GPIO 接 SOC_3.3V；当前 ESP-Hosted 配置未启用内部 SDIO LDO 电源控制。没有发现“GPIO39 因 SDIO 被设置成 1.8V”的证据，不修改电压设置。Core SD 初始化失败/卸载路径也没有关闭 L3B 电源。原始原理图及本地文字/render 位于 `/tmp/sila-corep4x-schematic.{pdf,txt}`、`/tmp/sila-corep4x-schematic-p6.png`、`/tmp/sila-stampp4x-schematic.{pdf,png}`，官方源分别为 `https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1302/CoreP4X_SCH_20261112.pdf`、`https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1308/StampP4X_V1.0_sche_20260624.pdf`。

本轮没有再改固件或进行连线电机测试。已请用户完整关机、断开两条 USB，重新插紧 CoreP4X 与底座 M5-Bus 排针，然后用电池运行一次 Detect 并接回 Mac，排除接触问题。复测结果待回读。若仍无 RX 边沿/应答，需要测实际 VM 供电或兼容主机交叉测试，不能继续把无应答当作界面/动作算法问题，也不盲目改 UART 引脚或电压。


## 2026-12-07 重插复测与 CoreS3 交叉检测准备

重插后读到 `/tmp/sila-corep4x-motor-reseat-result.log`：Body 电池 4095→4090mV、电流 266.5→279.5mA，VM 请求开关回读均成功；ID1/ID2 仍为 TX 28/30 边沿、RX 0 边沿、0 字节、TIMEOUT 263；46 次搜索 0 应答。与上一轮结果相同，未证明电机正常。

为补充 UART 极性/空闲电平及 IOE 的 ADC/PWM 配置核查，源码 `uart_check` 已加入只读寄存器输出，P4 构建通过（`/tmp/sila-corep4x-motor-static-build.log`），但用户随后接入 CoreS3，**该 P4 诊断改动没有写入 P4X**；P4X 实机仍为上文搜索版 `c63cb053...`。后续勿混淆本地 P4 build bin 与实机版本。

用户明确授权给新接入的 CoreS3 刷官方固件或测试程序，再换到同一 Body 做对照。确认新设备为 `/dev/cu.usbmodem2143101`、MAC `48:27:E2:78:F9:04`、ESP32-S3 rev0.2、16MB Flash。原 P4X 同时仍在 `/dev/cu.usbmodem2143401`，MAC `80:F1:B2:DC:59:7D`；本次只向 S3 端口写入。

新增独立工具 `tools/stackchan-cores3-probe/`，PlatformIO/PioArduino 55.03.311、Arduino ESP32 3.3.11、M5Unified/M5GFX 0.3.1。使用 StackChan-BSP 固定提交的未修改 SCSCL/SCS/SCSerial 原厂驱动子集，七个文件已逐一比对源文件，许可证已保留。CoreS3 UART1 TX6/RX7 1Mbps，只有屏幕 `Detect only` 会在 USB 断开时临时打开 VM、广播关扭矩、Ping/ReadPos 两颗舵机后关 VM；没有回中、位置写入、扭矩开启、模式或 EEPROM 写入。结果存 `scs3_probe/last`，串口 `status`/`diag` 只读。

测试程序已写入并校验，最终应用 SHA-256 `01d54abcfc8a91cbae2fe7592ca4e71e9a7c022a67c41122e19cd63309d53e27`。串口启动确认自动识别 CoreS3（board10）、ILI9342C、320x240、UART ready、USB host connected=1、no_startup_probe/no_motion。当前 CoreS3 未装 Body（body=0）且没有离线测试记录（version=0/no_saved_probe=1），这是换装前的预期状态，不能将未测量的零值视为位置。日志 `/tmp/sila-cores3-probe-{deps,build,flash,live}.log`，最后一次构建与上传见 flash 日志；串口已关闭。等待用户关机将 CoreS3 换上同一个 Body、拔 USB 后点击 Detect，再接回 Mac 读取记录。该程序只验证通信，尚未实测舵机转动。


## 2026-12-07 CoreS3 同底座对照结果

用户已将 CoreS3 装到同一 Body、执行离线检测并接回 Mac。读取 `/tmp/sila-cores3-body-result.log`：M5GFX/M5Unified 自动识别 `board_M5StackChan`（board27），显示 320x240、Body=1、UART=1；保存记录 version1、Body 电池 4151mV、VM 关闭回读成功。ID1/ID2 均为 `ping=-1/raw=-1/communication_error=1/servo_fault=0`。原厂驱动中的 error1 为 ERR_NO_REPLY，未收到有效帧头；并不是从回复中读到舵机故障位。重连后的 usb_host=1 为当前串口连接状态，不代表离线检测时带着 USB 执行。

P4X 自研接收器和 CoreS3 原厂 SCSCL 驱动均不能从同一底座读到两颗舵机，且底座 I2C 与电池读数正常，下一步重点转向共同的 VM 电源、七针内部线束及舵机连接。不能仅凭这些结果宣布两颗舵机损坏：两个测试均通过 Body IOE 的 GPIO0 请求 VM，上报的开关回读不是实际 5V VM 电压测量。已核对 M5Unified 对 CoreS3/StackChan 使用 AXP2101 的同一电源初始化、ALDO4 3.3V 及外部输出处理，无已知的测试程序专属引脚冲突。

官方 Adapter 原理图显示两颗舵机 S1/S2 共用 Servo_SIG、VM、GND，由七针 CON4 的 pin5 Servo_SIG、pin6 VM、pin4 GND 接入。优先检查共用内部连接及 S1/S2 插头，再用实测 VM 或完整厂家固件验证区分供电、连接和器件故障。当前仍不做连线电机动作，也没有再修改/重刷固件。需要用户提供断电后的实际接线照片或后续实物测量，避免继续无证据调整软件。


## 2026-12-07 按用户要求重新核对 GitHub 官方主仓库

用户质疑过早转向硬件，并要求查官方 StackChan GitHub。重新从 `https://github.com/m5stack/StackChan` 克隆主仓库，固定当前 HEAD `28b9f0c8bd6acd81cb3c70f1a93c3e373b39d400`，本地 `/tmp/sila-stackchan-official`；另确认 BSP 当前 HEAD 仍为此前的 `e2f3b02dbe7f28e26a02adc72bef3aa2c545e4a0`。

逐项核对结果：

- `firmware/main/hal/hal_servo.cpp:331`：UART1、1Mbps、TX6/RX7、Yaw ID1/Pitch ID2，确认前面的 CoreS3 引脚/速率/ID 不是与源码的差异。
- 主仓库 `hal/drivers/FTServo_Arduino/src/` 七个已使用文件逐字与 BSP 版本相同，之前确实用了官方串口驱动，**但不等于完整官方初始化对照**。
- `hal_io_expander.cpp`：IOE 0x6F，VM pin0 配输出和上拉后打开，先等200ms，再配 RGB pin13 的输出/上拉/推挽、灯数12，再等200ms、清黑、等50ms、再清黑。只有 RGB 明确设置推挽，VM 的 drive 寄存器没有额外配置。随后 HAL 初始化 RTC/IMU，再调用 servo_init 创建 UART。
- `stackchan/motion/servo.cpp:28` 与 `hal_servo.cpp`：先读取当前角度/位置，之后关闭扭矩。此前自制测试在上电等待时每20ms广播关扭矩，且额外强制 VM 推挽、提前创建 UART，这些都没有完整复现官方流程。尚无证据证明哪项是根因，不把差异直接当作已找到的缺陷。

因此，收回将两个自制测试共同失败当作足够硬件诊断依据的做法，暂缓拆机推断。已重做 CoreS3 version2：直接逐字复制主仓库 `hal/drivers/PY32IOExpander_Class` 的原生 IDF 驱动两个文件，用 `i2c_master_get_bus_handle(M5.In_I2C.getPort())` 借用现有主机总线，GPIO 输出操作全由官方类执行。初始化不再自行改 GPIO 寄存器或强制 VM drive，不在等待中发 UART 指令；离线按 Detect 后执行官方 IOE/RGB 供电序列，之后才建 UART，先读位置再关扭矩，最后关 VM。开机 VM 关闭、USB 连接拒绝检测、没有位置目标/扭矩开启/EEPROM 写入这些约束保留。主机显示和 PMU 仍使用 M5Unified，并非刷入完整官方发行固件。

新版另外保存供电前后的 mode/out/in/PU/PD/drive/PWM1/config 快照，以便区分“设置了输出锁存器”与实际反馈；仍不能用回读代替 VM 电压测量。旧 version1 记录不会被误读为新结构。官方两个 IOE 文件已逐字校验，构建成功且无本地编译警告。

写入时发现 USB 换口后 CoreS3 MAC `48:27:E2:78:F9:04` 已出现在 `/dev/cu.usbmodem2143401`，原端口2143101不存在；首次上传未发生写入，按 MAC 重新定位后成功。**串口名不能作为板型身份**，该端口此前属于 P4X。最终 CoreS3 应用 SHA-256 `a3412dc76371a855ad742d86bd53e593142f0aa6f8cf9ff026497eb61b85f3c5`。启动确认 board27/320x240/Body1，UART=0 为按官方顺序延后初始化，并非故障；usb_host=1，未启动检测。官方 IOE 借用 I2C 总线运行正常，旧记录被标为 no_saved_probe。日志 `/tmp/sila-cores3-official-ioe-{build,flash,live}.log`，串口已关闭；等待用户拔 USB、完整关机开机后再做一次 Detect，结果尚未验证。CoreP4X/Sila 实机均未写入此次 S3 修改。

主要来源：
- https://github.com/m5stack/StackChan/blob/28b9f0c8bd6acd81cb3c70f1a93c3e373b39d400/firmware/main/hal/hal_io_expander.cpp
- https://github.com/m5stack/StackChan/blob/28b9f0c8bd6acd81cb3c70f1a93c3e373b39d400/firmware/main/hal/hal_servo.cpp
- https://github.com/m5stack/StackChan/blob/28b9f0c8bd6acd81cb3c70f1a93c3e373b39d400/firmware/main/stackchan/motion/servo.cpp


## 2026-12-07 version2 结果、I2C 对照与完整官方固件

用户完成新版离线 Detect 并接回。`/tmp/sila-cores3-official-ioe-result.log`
记录 version2、Body 电池4145mV、VM关闭回读成功，两轴仍为
`ping=-1/raw=-1/communication_error=1/servo_fault=0`（ERR_NO_REPLY）。
上电前 mode=2001；RGB 初始化后的首个 mode 快照却为 F40C，后续 out=0001、
in=0000、pu=2001、pd=0000、drive=1fff、pwm1=0000、config=0c00。
F40C 恰好等于另读寄存器24/25得到的 LED 数量0C和PWM频率低字节F4，
因此不能把首个 mode 快照直接当作实际方向寄存器改变，也不能据此宣布供电已正常。

为排查回读本身，增加串口 `ioetest`，保持 VM 关闭，不创建舵机 UART。
该命令仅做寄存器地址选择/读取和黑色RGB刷新，不是完全无写入；不会打开电机电源。
原生 IDF combined read、STOP分开并等待2ms、先选24空闲40ms后读03、
黑色RGB刷新后立即读03/等待5ms后读03均为2001。
进一步四轮交替原生与M5Unified接口，互换03和24的首读/次读也均正确；
三轮RGB刷新后M5Unified首读/次读也均为2001，结束时输出锁存器0000。
日志 `/tmp/sila-cores3-ioe-{timing,mixed}-{build,flash,result}.log`。
目前未复现 F40C 的异常，不能认定 repeated-start、读取旧地址或两套接口混用是根因。
主机总线由M5Unified创建，官方IOE通过原生handle访问；这个诊断仍不能替代完整官方固件对照。

官方GitHub主仓库当前没有Release附件。通过 M5Burner 官方API
`https://m5burner-api.m5stack.com/api/firmware` 找到作者M5Stack、名称
`StackChan-UserDemo`，当前列表最新发布版本V1.6.2（2026-11-03）。下载原厂完整镜像：

- 来源：`https://m5burner-cdn.m5stack.com/firmware/5eb96dafe0492d55cb2ac53e714798e0.bin`
- 本地：`artifacts/firmware/stackchan-official-v1.6.2.bin`，旁边JSON记录来源元数据。
- 长度12857054字节，SHA-256 `4b4224e9e6256fe343ec61de5f8269d3245d5ce01f2e178365eb0d3d7c6de4d1`。
- bootloader及ota_0应用的esptool校验和/验证散列均通过；应用描述确认
  project=`stack-chan`、version=`1.6.2`、IDF=`v6.1`，应用芯片ID9=ESP32-S3。
- 合并镜像从0写入；分区表8000，ota_0在20000、ota_1在510000，assets在A00000，
  coredump在E00000，均在16MB内。没有将该镜像用于CoreP4X。

官方自检流程见 `https://docs.m5stack.com/en/StackChan#factory-firmware`。
为防止连线限制运动，烧录使用 `--after no_reset_stub`，不自动运行官方应用；
完成后应先拔掉全部USB线、用电池完整关机再开机，再按界面Start进入官方舵机自检。
不在烧录后打开串口或触发复位，以免带线启动。两轴运动是否正常仍待用户实际观察。

完整官方镜像已成功写入按MAC定位的CoreS3 `/dev/cu.usbmodem2143401`。
esptool实际确认ESP32-S3 rev0.2、MAC `48:27:E2:78:F9:04`，写入83.3秒、
`Hash of data verified`，退出码0，最终明确 `Staying in flasher stub`。
日志 `/tmp/sila-cores3-official-factory-flash.log`；没有在烧录后打开串口或运行应用。
当前屏幕仍可能停留旧画面或黑屏，需先拔线再完整关机开机；这是尚未启动官方应用的状态，
不属于已验证的官方开机结果。CoreP4X实机及Sila没有写入此镜像。


## 2026-12-07 用户确认官方两轴动作正常

用户实际反馈“左右转、抬头正常”。这是同一底座在完整官方固件上的成功对照，
确认两轴可以正常动作。收回此前根据两个自制程序共同失败而优先怀疑共同硬件链路的判断，
不再让用户据此拆机或测电源；先定位自制软件与官方成功实现的差异。

已经核对官方GitHub HEAD的工程版本确为1.6.2，与所刷镜像版本一致。
需特别区分动作观察和串口反馈证据：本项目和自制S3程序遇到ReadPos失败会禁止动作；
官方ScsServo::getCurrentAngle在ReadPos无效时记录warning并回退动画角度，后续自检仍可发送目标。
所以目前用户确认的是两轴动作正常；官方启动日志中的实际ReadPos结果还没有读取，
不假定其一定成功或失败。下一步保留官方固件，只读取官方启动日志后与自制实现对照，
再决定需要修正的初始化、请求/接收或诊断策略。不放开无有效反馈的自制点动作为所谓修复。

本轮检查尚未发现足以解释全部失败的已确认根因，没有修改或重刷固件。
当前Mac枚举没有ESP设备，已请用户在退出官方自检、停稳关机后接回CoreS3底座Type-C；
只读日志，不发起官方自检、不发送电机运动命令，也不替换已成功工作的官方镜像。


## 2026-12-07 读取官方启动日志与 P4X 启动时序修正

用户接回后按MAC确认设备仍是CoreS3 `48:27:E2:78:F9:04`，端口2143401。
115200串口只接收18秒，没有发送命令；开串口实际引起USB_UART_CHIP_RESET，
因此取得完整官方启动日志 `/tmp/sila-cores3-official-factory-startup.log`，随后关闭串口。
镜像保持原厂1.6.2，没有重刷CoreS3或触发自检/运动。

日志确认应用1.6.2、IDF6.1、Body PY32版本41，官方HAL依次完成IOE、RTC、BMI270和Servo初始化；
ID1/ID2分别读取零点设置460、620，随后进入欢迎页。两轴均没有出现官方代码
`ignore invalid current pos` 的位置读取失败回退警告。这支持官方启动时正常完成反馈读取；
原厂未打印成功时的raw值，不能把零点设置460/620冒充实测位置。没有因为“官方也可能忽略错误”
而忽略本次成功对照。

按ESP启动时钟，PY32 begin在1584ms左右成功，UART初始化在2354ms左右；
源码显示VM在begin后开启，因此VM至首次UART约0.77秒，包括RGB等待和BMI270初始化。
此前P4仅等待约400ms且每20ms发送关扭矩；自制S3 version2虽然不再反复发送指令，
却只保留了约450ms的IOE/RGB等待，没有官方后续IMU初始化的约300ms。
P4此前还在VM关闭时持续将TX配置为UART输出。这些是已确认的实现差异，
目前尚不能证明其中哪项解释全部无应答，也不把输入读低等同于实际VM缺电。

本次P4X修改（仅 `components/corep4x_stackchan/corep4x_stackchan.c`）：

- VM关闭前释放TX39/RX12为无上下拉输入；UART控制器保持分配，连接状态独立记录，
  引脚未连接时拒绝发送SCS命令。即使释放引脚失败也继续尝试关闭VM。
- 开机不把UART连接到M5-Bus。离线检测先关闭VM、等待至少250ms，再打开VM静默1000ms，
  每20ms检查取消/USB；检查通过才连接UART，先读取反馈再释放扭矩。
  不再在启动期连续发送指令，不新增位置目标或放宽无效反馈下的点动许可。
- 普通动作启动同样在VM等待后才连接UART；仍保留当前test-only禁用动作模式的设置。
- 按官方HAL，不额外强制VM的drive模式；补齐RGB的上拉及关闭下拉，只有RGB设置推挽。
- `sc uartcheck`结束后恢复为引脚释放状态，不再把未供电的舵机总线留在UART输出状态。

`scripts/build.sh --board corep4x --software-auth` 和完整 `scripts/test_host.sh` 均通过，
本次构建没有编译警告；主机检查覆盖现有协议解析、角度/点动边界、模式/灯效与手势等。
未增加界面变更，未通过这些检查声称硬件时序已经实测。
日志 `/tmp/sila-corep4x-servo-startup-{build,host}.log`，应用SHA-256
`4f471bb0a4fb1d3218f41e5ab00baaceb1971c507b09dbd3d92ec84471c5cae6`。
构建目标ESP32-P4、MOTORS_ENABLED=y、MOTOR_TEST_ONLY=y，尚未写入。

目前连接的是CoreS3，不能向它刷P4X镜像。已请用户完整关机换回CoreP4X并经底座Type-C接Mac；
待按P4X MAC `80:F1:B2:DC:59:7D`确认后写入，连线仅核验VM关闭及引脚释放，不进行电机测试。
CoreS3官方镜像保留，后续以其两轴正常动作及本次启动日志作为对照。


## 2026-12-07 P4X 通信成功与开放 Body 动作演示

按P4X MAC确认后成功写入时序修正版 `4f471bb0...`；esptool验证全部写入数据，
实机为ESP32-P4 rev3.2。只读启动日志确认VM锁存器00、TX39/RX12为无上下拉输入、
OutputEn=0、没有UART输出连接，test-only=1、STOP、Body/顶部触摸均可用。
日志 `/tmp/sila-corep4x-servo-startup-{flash,live}.log`。

用户随后反馈“可以了”，并要求开放Body页其他动作演示。读取保存的离线结果
`/tmp/sila-corep4x-servo-startup-diag.log` 得到：

- ID1 raw=458、ID2 raw=622，两轴error=0、flags=0、attempts=1；没有UART帧错误或溢出。
- 读取角度限位寄存器9各收到10字节有效回复，RX边沿分别36/38，均出现在TX完成后。
- power_error=0、off_error=0，电池4088→4088mV；波特率1Mbps，搜索次数0。

这与此前两轴0字节、raw=-1的结果不同，证明当前修正版在P4X上已恢复双轴通信。
本轮组合修正包含引脚断电释放和静默启动等待等，未做逐项回退实验，不把某一项单独宣称为唯一根因。

按用户要求关闭测试专用限制，CoreP4X默认配置同步设为MOTORS_ENABLED=y、MOTOR_TEST_ONLY=n；
Sila构建不引入此组件或这些默认配置。控件依据本机成功的显式检测记录开放，
但每次启动动作均重新上电等待、连接UART、读取两轴位置和EEPROM限位，确认两轴扭矩关闭，
在无扭矩时写入并回读当前位置目标，再使能扭矩。禁止带USB启动，并在启动等待中每20ms检查USB/取消；
运动循环检查USB，重新插线时停止、释放引脚、关闭VM。没有通过Mac触发演示或发运动目标。

动作从实际反馈位置平滑起步：如果静止俯仰略低于配置的5°下限，先按速度限制进入范围，
不把第一帧直接钳到5°。新增主机回归覆盖范围外实际姿态进入合法目标范围时每帧不跳变；
LVGL检查覆盖Idle/Dance/Alert开放、带USB点击的明确提示，以及Sila原有界面。
所有主机检查、两种板型的LVGL检查与P4X构建通过；全量构建保留OpenH264既有警告，
本次改动的main及corep4x_stackchan代码没有编译警告。界面PNG
`artifacts/corep4x-ui-body-demos-usb.png` 已目视核验按钮和顶部拔线提示。

演示镜像已写入并校验，应用SHA-256
`75af8842aebe71c7c65e603fba14e970e44c33333ed48b0a2b3bae9e0a3390d6`。
更新默认配置后再次构建得到相同散列，未重复刷写。日志
`/tmp/sila-corep4x-body-demos-{build,host,ui,flash,live}.log`，默认配置复核日志
`/tmp/sila-corep4x-body-demos-defaults-build.log`。

最终启动实测：VM OUT0=00、TX/RX浮空、body=1、servos=1、touch=1、mode=stop、
error=0、test_only=0、usb_motion_blocked=1。当前启动的test_state=0/raw=[-1,-1]
表示本次没有运行Detect；控件来自上文成功记录开放，实际运动仍重新读当前位置。
串口只发送sc status，已关闭；CoreS3官方固件保留。
用户接下来可拔掉两条USB后，从Body页选择Idle/Dance/Alert观察动作和灯效，STOP停止。
这些演示的实际运动及左右灯条配色方向尚待用户观察，不把界面检查当作物理动作验收。


## 2026-12-07 相对动作、Center 仍仰头及后方 USB-C 许可

用户反馈多个演示仰头过大。旧Idle会在5–85°全范围取俯仰，Dance约18–72°，
Alert固定45°、Center固定30°；此前仅说“中心约45°”没有完整描述峰值。
先按用户提出的相对动作方式修改并写入：每次切模式都读取实际位置，Idle围绕进入姿态
水平±30°/俯仰±4°，Dance±25°/±6°，Alert保持进入俯仰，从当前水平位置开始全范围巡逻。
Center仅主动点击时执行，改为最近工厂零点的允许角度（默认5°）。
应用SHA-256 `dcb0999cb78d94fa26658fd381c5d13c0bb39e3bcb39f4fa1d6d6fad49706ecb`，
构建、完整主机和Sila/P4X界面检查通过，已写入并校验；只读启动确认STOP/VMoff。
日志 `/tmp/sila-corep4x-relative-motion-{build,host,ui,flash,live}.log`。

用户随后明确“点Center后也仰头”，所以相对动作本身不能代替核对平视位置。
另一个明确更正是：**底座后方Type-C供电及连接电脑不妨碍任何电机运动，必须允许一直连接**。
此前所有要求拔掉后方Type-C、依USB Serial/JTAG连接状态拒绝动作的规则现被用户更正，
不再应用于后续版本。iPhone USB-A限制仍保留，USB-A主机未就绪时仍拒绝启动。
旧版Center在接Mac时会被原USB门禁拦截，因此下一步须先确认解除门禁后Center确实执行；
不能仅凭“仍仰头”直接宣称编译默认pitch_zero=620一定错误。

当前准备中的修正另提供P4自己的软件中心校准，不写舵机EEPROM：

- `sc status`包含实际保存的pitch_min/max、pitch_zero、pitch_direction、calibration_released。
- `sc detect`通过原worker读取位置并关闭VM，允许后方Type-C连接。
- `sc cal release`经过原静默供电流程，发送关闭扭矩并分别读取两轴reg40确认均为0；
  仅成功时保留VM供电及串口，允许操作者摆正头部，不发送目标位置。
- `sc cal read`在保持释放状态时重新读取实际位置，便于先核对平视raw，再决定校准值及方向。
- `sc cal capture 1`或`sc cal capture -1`读取已由用户摆平的俯仰位置，验证映射及全配置范围
  均在舵机EEPROM限位内，关闭VM后将中心和方向作为单一版本化blob写入P4 NVS
  `stackchan/pitch_cal`。只有成功提交后才更新运行值；正反方向都可准确映射到Center。
- 释放校准期间拒绝运动模式、手动目标及点动，并暂停顶部触摸切模式，避免摆正时误触启动。
  离开校准后等触摸完全释放才重新接受手势。STOP或非运动模式取消释放并关VM；
  USB-A重新接入同样停止，后方Type-C不触发这些门禁。

测试覆盖原始中心636→软件零点620、中心332→316、反向中心900→916，以及越界拒绝；
并保留相对动作边界、首次不跳变和Center控件检查。
目前尚未读取这台P4真正平视时的raw，不能把这些测试样例作为实测校准值。
已请用户接回后方Type-C、拔iPhone USB-A；后方Type-C此后可以一直连接。
读取及手动校准将使用持久串口脚本 `/tmp/sila-stackchan-live.py`，避免释放后重开串口导致复位。
该脚本只转发显式输入的命令，退出时发送STOP并关闭串口；当前尚未启动这个会话。

待写入最终应用SHA-256为
`201da25f65f2dbe6d01fa913376fe4f2b8148286be5ae148b84f398bff6d6094`。
最终构建无警告，主机检查和两种板型LVGL检查通过；日志
`/tmp/sila-corep4x-center-cal-{final-build,host,ui}.log`。
当前Mac没有枚举到P4，**这份Type-C放行/校准版尚未写入**；P4实机最后写入的仍为上文
相对动作版 `dcb0999c...`，其中后方Type-C仍会拦截运动，切勿混淆源码与实机。
下一步接回后按MAC核对并写入，再用持久串口读SC_STATUS确认USB-A门禁为0及实际pitch限位；
先让Center真实执行并读取实际反馈，由用户确认是否平视。如果已平视，则无需写入新中心。
若仍仰头，再关闭扭矩、读取用户摆平的实际raw及方向，完成P4软件中心校准并复测。


## 2026-12-07 实机读取发现最小俯仰被保存为 81°

用户接回后，按MAC确认P4并写入Type-C放行/校准版 `201da25f...`，全部数据校验通过。
持久串口实际读到的设置为：**pitch_min=81、pitch_max=85、pitch_zero=620、direction=1**，
brightness=37、servos=1、USB-A门禁=0、STOP。这解释了为什么Center也仰头：
Center的最近允许角度实际变成81°，相对动作的目标也都会被限制在81–85°。
不能再把这台设备当成默认5–85°来分析，也暂时没有证据需要改平视零点。

为只修正这个设置、保留其他用户设置，在串口增加`sc pitchmin <degrees>`，
通过既有limits读改写及校验路径更新单一字段。构建通过无警告；仅新增这个可逆配置入口，
原有运动/协议/UI逻辑及上一轮通过的检查未再修改。最终应用SHA-256
`5cd98b300acb29c468d9d98a99456d73e4449d7f7cafc9dbe4a59b96cc4fe2e0`，
已向P4写入且校验成功，日志 `/tmp/sila-corep4x-pitch-limit-{build,flash}.log`。

执行`sc pitchmin 5`成功，重新读取显示min=5/max=85、brightness=37、zero=620、direction=1。
随后重启验证NVS持久化并重新加载界面滑块，避免旧页面还保留81°的控件值。
只修改最小俯仰，没有运行cal capture、没有写入新平视中心或方向，没有改舵机EEPROM。

后方Type-C保持接Mac，确认`usb_motion_blocked=0`后执行`sc pose 0 5`（与当前Center一致），
命令ESP_OK。启动前实际反馈ID1=387、ID2=880，俯仰约81.25°；随后真实位置反馈为yaw=-1°、
pitch=5°、mode=manual、error=0，说明从接近朝天的旧位置实际降到了5°，且后方Type-C连线可正常控制。
用户随后回复“嗯，idle晃来晃去了”，确认此次姿态修正后Idle动作可用。
未进入扭矩释放校准、未修改平视零点。持久串口session3658已因用户拔线退出并关闭，
不再有任务拥有的活动串口进程。原始日志仍在`/tmp/sila-corep4x-center-cal-live.log`。

## 2026-12-07 侧面 Type-C Host 与指定热点

用户要求启用侧面 Type-C Host，并指定热点 `Carplay-Core-P4X`、密码 `12345678`。
已实现端口选择并写入实机，应用 SHA-256
`f7c9e144c02c3da52a859de4baee71099ab72a917525ee77a43a65bdfacdc914`。
构建、主机测试、Sila/CoreP4X 两种 LVGL 界面检查通过，esptool 写入数据校验成功。
新代码无编译警告，OpenH264 仍有既存警告。

当前 ESP-IDF v5.5.3 只支持一个 OTG Host 控制器，因此使用重启切换，不同时打开两路主机。
`usb port` 查询当前端口，`usb port a` / `usb port c` 保存至独立 NVS `corep4x_usb/port` 后重启。
未设置时仍默认 USB-A HS，保留原行为。实机已执行 `usb port c` 并回读 `active=c`；
日志确认 `host=Type-C Full-Speed controller=1`。

Type-C 使用 GPIO24/25 的全速 OTG、IOE1 bit3（官方 PYG4）供电；USB-A 在此模式关闭供电。
通过可逆的 `usb_wrap_ll_phy_select(...,0)` 保持 USB Serial/JTAG 在 GPIO26/27，
与 CoreP4X 出厂映射一致。没有写入 eFuse，后方 Type-C 接 Mac 的调试仍正常。
VBUS 恢复同样使用当前选择端口，不再固定开 USB-A。参考
[M5Stack 接口与出厂 PHY 配置](https://docs.m5stack.com/en/core/CoreP4X) 和
[ESP-IDF 5.5.3 USB Host 限制](https://docs.espressif.com/projects/esp-idf/en/v5.5.3/esp32p4/api-reference/peripherals/usb_host.html)。

Body 的 Host 已枚举设备门禁覆盖当前选中的 USB-A 或侧面 Type-C；界面统一提示先拔 iPhone，
保留“后方 Type-C 供电/接 Mac 允许”的说明。启动保持 STOP，本轮没有执行电机检测/运动。
真实回读 Body/servo/touch 均为1，pitch_min/max=5/85，zero=620，direction=1，brightness=37。

热点采用用户指定的固定凭据，旧随机密码不再用于 AP；不清空 NVS 或 Body 设置。
实机 C6 日志已确认新 SSID，串口核对凭据一致（检查输出不打印密码）。
HTTP 端口和控制接口仍为 `http://192.168.4.1:8080`。

首次切换后约40秒还没有任何 USB 设备枚举，`active=0`，没有 Apple VID 或 CarPlay 会话。
这只说明目前尚未识别到手机，**不能宣布 Type-C CarPlay 已成功**。
已请用户解锁 iPhone 并重新插拔侧面 OTG，等待枚举/握手实测。
日志 `/tmp/sila-corep4x-usbc-{build,host-tests,ui-tests,flash,live,replug}.log`。

### 后续：用户确认侧面 OTG 完全不充电

用户已重新插拔 OTG，仍无反应，并明确 iPhone **完全不充电**。
因此先定位侧面 VBUS 控制/连接信号，不能只归因于 CarPlay 协议，也不能据此判定硬件故障。
已对照 M5Stack [USB-C Host 官方示例](https://docs.m5stack.com/en/arduino/corep4x/usb_c_host)：
PYG4（零基引脚3）推挽输出高、全速控制器选择与本项目一致；仍需真实寄存器回读验证。

新增只读 `usb diag`，输出当前 Host 的 HPRT 连接/使能/电源/线状态、控制器/中断寄存器、帧计数，
以及 Type-C 的实际软件 PHY 映射和 IOE1 mode/out/in/pu/pd/drive。
IOE 输出位仅表示供电开关控制值，**不能当作实际 VBUS 电压测量**。
不写回 HPRT/GINTSTS，不清中断、不改变 USB 控制器状态或电机。

诊断构建通过，应用 SHA-256
`fb22f91ce71735ec6809563823442fb10975710f8343f190722cadb554572d74`，
但 `default_reset` 和 `usb_reset` 两次下载连接均未收到串口数据，**都没有开始写入或擦除**。
因此最后成功写入的镜像仍是 `f7c9e144...`，`usb diag` 尚未部署，当前没有诊断回读结果。
日志 `/tmp/sila-corep4x-usbc-diag-{build,flash,flash-usbreset}.log`。

已请用户保持后方 Type-C 接 Mac，按官方方法长按 CoreP4X 电源键直到绿灯闪烁，
手动进入下载模式；等待回复后继续写入。没有活动串口会话占用端口，没有写 eFuse。

用户回复绿灯已闪后，`--before no_reset` 仍无串口回包；没有写入。
尝试以 P4 MAC 限定内置 JTAG，OpenOCD 在读取 USB 字符串描述符时得到 `LIBUSB_ERROR_PIPE`，
未连接到 CPU，也未写内存/Flash。用户主动拔掉 OTG 后再次尝试串口下载，仍未回包、未写入。
日志 `/tmp/sila-corep4x-usbc-diag-flash-{manual,no-otg}.log`、
`/tmp/sila-corep4x-usbc-jtag-check.log`。

进一步核对官方产品接口图：**microSD 卡槽下方的 Type-C 为 Host；电源键旁的 Type-C 为 Debug/Download**。
此前没有确认用户“侧面 Type-C”具体指哪一个插口，就按 Host 启用，是位置说明不足；
不能以“控制器初始化成功”证明用户插入的物理插口就是 Host。
若实际使用 Debug 插口，可能与 Body 后方调试数据链路争用；这只是待核实假设，
不能宣布已证明冲突。已询问用户具体位置，并请其保持 OTG 拔出、重新插拔后方接 Mac 的线，
先恢复调试 USB 枚举。原图
<https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1302/C157_CoreP4X_main_pictures_01.jpg>。

用户随后描述：**OTG 插的是 CoreP4X 电源键旁的口**。最初据此判断为 Debug/Download，
但用户紧接着报告口旁印字为 **USB-C POWER OUT ONLY**，该印字实际对应 Host。
不能仅根据“电源键旁”就宣布用户插错口；已再次询问印字对应原先插口还是刚换的新插口。
官方的“POWER OUT ONLY”描述供电方向，不表示没有 USB 数据，官方 HID 示例即使用这个口。
调试链路争用仍是待核实方向，没有用总线测量证明，不把它当作已定位根因。
位置指引统一改为“与 microSD 卡槽同一面的 Type-C Host，印字 USB-C POWER OUT ONLY”，
并请用户接回底座到 Mac 的调试线。
此时串口暂时消失，暂停继续刷诊断版，先恢复调试并用已部署的 `f7c9e144...` 测试正确插口。
正确插口日志将记录到 `/tmp/sila-corep4x-correct-host-live.log`。
70 秒等待中没有出现 P4 的任何 USB 设备/串口，因此未采集到新设备日志；监视进程已关闭。

用户最终明确：**OTG 从来没有插入 POWER OUT ONLY 口**。
因此原先连接的是调试口，真正的 Host Type-C 尚未测试；用户提到印字是在核对新目标口，
不是说原先接的就是 Host。已纠正理解，请其将 OTG 插到标有 USB-C POWER OUT ONLY 的口，
保持 iPhone 解锁及 Body 后方接 Mac，再验证。旧日志不能作为该 Host 口失败的证据。

## 2026-12-07 HTTP 默认 80、首页导入 Siri 指令、取消电机 USB 门禁

用户连上热点后打不开 192.168.4.1，也反馈 8080 不通。源码原先只有 8080，
同时此前下载模式/调试断链期间不能以 C6 仍广播热点来证明 P4 HTTP 运行正常。
调试线恢复后 `esptool --before usb_reset read_mac` 已重新成功，MAC 为 P4，随后正常复位。
未把此前 8080 失败唯一归因于端口或 USB 争用。

当前固件已写入并校验成功，应用 SHA-256
`1f7f976cd2c422f251c1469ed800f22db2ffb345072ac604a8039a01b44f2cd1`。
主入口为 **http://192.168.4.1**（80）；8080 保留完整兼容接口，两个 HTTP 实例使用不同控制端口，
限制各自连接数以给 CarPlay 留出 socket。页面为中文手机布局、五个场景、状态/错误反馈、
常驻 STOP，以及各场景的“添加 Siri 指令”下载入口。

五个 `.shortcut` 文件使用 macOS 官方 `shortcuts sign --mode anyone` 签名（AEA1），
内置中文名称“机器人待机 / 跳舞 / 小夜灯 / 预警 / 停止”。每个只 POST 一个 JSON mode 到
`http://192.168.4.1/api/stackchan/mode`，末尾 Nothing 防止 Siri 朗读原始 HTTP 字典。
本地文件导入无需手工填写 HTTP 参数，但 iPhone 仍需打开文件并确认添加；网页不会静默安装。
生成脚本 `scripts/generate_stackchan_shortcuts.py`，源码结构、名称/模式、输入/签名资产 hash 及下载链接
由 `tests/test_stackchan_shortcuts.py` 检查。签名文件随固件嵌入，不需 P4 在线签名或依赖 iCloud 链接。

按用户新指示完整取消 USB 电机门禁：启动、等待、扭矩、目标写入、测试/校准排队、运行循环及手动控制
均不再检查 USB 设备数，也不会因插 USB 停止运动。`motion_usb_blocked` 仅为兼容字段，恒 false。
CoreP4X StackChan 组件不再依赖 USB Host/Serial JTAG。界面移除要求拔 iPhone 的提示；
保留舵机有效反馈、角度/速度限位、测试单步限制、校准状态、取消与 STOP。开机仍 STOP，不自动摆头。
该修改只作用于 CoreP4X Body，不改变 Sila 配对重置所需的 USB 会话清理规则。

验证：主机测试、Sila/CoreP4X LVGL 检查、签名文件合同检查通过；构建新增代码无警告，
OpenH264 有既存警告。Playwright headless 在 390×844 和 320×740 检查无横向溢出，
点击切换/STOP、HTTP 503、断连恢复、常驻 STOP 与五个签名文件响应均通过；
实际点击下载得到 AEA1 文件。浏览器任务会话已关闭并确认列表为空，预览服务已停止。

实机只做读状态/HTTP GET，本轮没有自动执行电机动作。重启后：
- Type-C Host 正确枚举 iPhone `05ac:12a8`，全速 MPS64；NCM interface3/data4/alt1 建立。
- iAP2 认证与识别通过，约9.5秒进入 **SESSION Streaming**。这次真正测试了 Host 口；
  先前误插调试口的结果不能用于否定它。
- IOE 回读 C=1、A=0，PHY swap=1，Host connected/enabled/power 均为1，后方串口同时正常。
- C6 AP 新 SSID 正常，80/8080 启动均 ESP_OK。显式 `sc net` 通过设备内部 TCP GET
  实测 **HTTP80=200、HTTP8080=200**，AP IP192.168.4.1、clients=1。
- 同时 USB active=1、Body/servo/touch=1、mode=stop、error=0、`usb_motion_blocked=0`，
  pitch_min/max=5/85、zero620、direction1、brightness37 保留。

用户随后反馈“好像是 vpn 的问题，ok 了”，已确认 iPhone 可以打开控制页；
VPN 为用户判断的原因，未进一步核验具体分流规则。快捷指令文件导入与 Siri 调用仍待手机端确认，
已请用户用“机器人小夜灯”验证，以免在验收导入流程时触发电机。
日志 `/tmp/sila-corep4x-controls-{build,host-tests,ui-tests,flash,live}.log`。

## 2026-12-07 加入现有 Wi-Fi、mDNS 与音乐爆音排查

按用户选择新增 AP/STA 并行，保留 `Carplay-Core-P4X` / `12345678` 及 `192.168.4.1`。
网页新增现有 Wi-Fi 配网、连接状态/DHCP IP、重试和忘记网络；不启用 NAT。
凭据以一个 NVS blob 保存在 `stackchan_wifi/station`，不进入日志或状态 JSON。
支持 1–32 字节 SSID、开放网络、8–63 ASCII 密码或 64 位十六进制 PSK。
STA 连接由独立低优先级工作任务处理，单次 20 秒、最多四次，不在 HTTP 或事件回调里扫描/等待。
与备用 AP 网段重叠时断开 STA 并保留原热点。连接变更不会主动停止热点。

固定依赖 `espressif/mdns` 1.9.1，默认 AP/STA 接口发布 `stackchan.local` 和 `_http._tcp:80`，
不把 USB NCM 注册到这个服务，也不改原 CarPlay 身份。五个快捷指令已改为 `.local` 地址并重新签名。
提供 `corep4x_network_reserve_radio()` 给未来无线 CarPlay 显式暂停 STA 连接/重试；
无线会话仍未实现，此接口尚未接入无线控制器，不宣称已经实测无线共存。

主机凭据/子网边界测试、快捷指令资产检查及两板型 LVGL 测试通过。
Playwright headless 在 390×844、320×740 检查配网提交、成功/失败状态、重试、忘记、
UTF-8 超长 SSID 拒绝、密码提交后清空、SSID 特殊字符作为文本显示及常驻 STOP；无横向溢出。
这是本地 mock 验证；浏览器已关闭、任务预览进程已停止。
用户实机配置后取得 `192.168.199.142`，Mac 实测网络状态 GET 返回 connected=true/error=0，
系统 mDNS 查询解析出这个地址。并发音乐负载下网页还出现响应超时，正在与音频性能一起复测。

用户反馈微信及 Apple Music 均爆音，单独导航正常；音乐播放时导航也卡顿。
实机首先看到媒体 RTP 大量序号缺口和欠载：约一分钟 accepted=2130/lost=6317。
CoreP4X 将 UDP mailbox 从 6 增至 32、TCP/IP mailbox 从 32 增至 64、socket 上限增至 32，
音频接收优先级 5→9、轮询 5→1ms、每通道最多处理 32 包。第一轮实测仍失败，不能当作已修复。
进一步分段计时得到每包 354 帧（7.375ms）解密耗时 25–46ms；只优化 mbedcrypto 后降至约 10ms，
但播放仍滞后且 sink_drops 增长。随后 CoreP4X 改用整体性能编译，播放优先级提高到 11，
小型接收工作包放入内部 RAM，长期 PCM 队列仍在 PSRAM；加密鉴权没有跳过。
增加实际 1416 字节音乐负载及篡改拒绝测试，主机 crypto 测试通过。最终实机复测待记录。

后续用户曾短时反馈“这次正常了”，随后再次反馈爆音，长播放验收未通过。
运行时间统计版在媒体负载下曾连续接收约两万包，lost=0；仍观察到少量 sink_drops 与视频积压，
没有将音频恢复表述为视频性能也已优化。缓存预取开关做过临时对照，未据此更改默认策略。

用户反馈网页“偶尔能连上”。日志同时显示 C6 SDIO TX `ESP_ERR_INVALID_ARG`（258）。
核对 IDF v5.5.3 `sdmmc_host_check_buffer_alignment`：外部 DMA 缓冲需按实际缓存行对齐；
本构建 L2=128 字节，ESP-Hosted 2.12.9 只请求 64 字节。
新增 CoreP4X 专用 `heap_caps_aligned_alloc` 链接包装，仅对 SPIRAM+DMA 的分配提升到实际缓存对齐并补齐长度；
Hosted 池的 1536 字节步长与 SDIO 512 字节块长本身已符合要求。
没有修改下载依赖的源文件；最终 ELF 反汇编确认 `hosted_malloc_align` 实际调用包装函数。
配套主机测试覆盖对齐、池步长、长度取整与溢出。另关闭 C6 modem sleep，并将 mDNS/STA 工作任务提升到5，
避免被优先级4的视频任务长期拖延。新串口命令 `sc tasks` 只读运行时间；`sc cache on/off` 仅用于临时诊断。

对齐修正版已成功写入并校验，应用 SHA-256
`2edce4c09275489fb84582d923314f20d0bacbe8d4726cee6258480c87d5abbc`，大小 2601328 字节。
本次写入后用户拔掉调试线；等待接回读取最终日志和连续 HTTP 验证。没有把刷写成功当作网络稳定验收。
日志 `/tmp/sila-corep4x-{aligned-build,aligned-flash,runtime-live,audio-perf-live}.log`。

接回后，第一次仅修正分配基址仍有 SDIO 258；进一步发现 AP/STA 共用发送池的块长为1600，
不是 SDIO 自身池的1536。新增 `hosted_mempool_create` 包装，将动态公共池块长取整为1664、
基址对齐128；1536字节池保持原步长。最终 ELF 两个池创建调用均经过包装，没有修改下载依赖源码。
完成这两处修正后，约5分钟观察中未见同类发送错误。
设备经现有 Wi-Fi 连续12次下载完整14740字节首页，全部与源码一致，耗时中位数55.45ms；
8080 状态200，五个签名文件实机下载的长度、AEA1标记、MIME与 SHA-256 全部符合manifest。
报告 `artifacts/corep4x-network-verification.json`。Mac Bonjour在en0解析到192.168.199.142，
Playwright headless 经 `http://stackchan.local/` 打开真机页面，Node HTTP和浏览器fetch各连续六次状态请求均通过。
系统curl双栈解析有过超时，指定IPv4成功；未以此替代用户iPhone端验证，也未关闭用户VPN。
真机浏览器会话已关闭并确认列表为空。

音频继续分段计时：实流解密约6.3ms、入队约0.75ms、尾部统计约0.76ms，
合计仍超过单包7.375ms期限。CoreP4X专用链接片段将SDK现有ChaCha20、Poly1305、ChaChaPoly热代码
从PSRAM映射地址放到内部IRAM（nm验证4ff...），保留全部鉴权。
新增只读诊断 `sc audio bench`：本地构造同样1416字节PCM的有效密文，32包逐一鉴权和明文验证，
不使用手机密钥、不输出到扬声器。实机两次基准平均205/207µs，最大256/262µs。
该基准用于确认计算余量，不等于真实音乐的长播放验收。

当前实机应用 SHA-256：`0a42cb8fbaede748078d996236569a8bef935196e66cf96f96ff1af00ee40574`，
大小2602272字节。用户随后仍描述音乐断续，但采集窗口没有活动音乐通道；
多轮刷写与试听时间未对齐。现固定此固件，不再边试听边刷写，已请求用户重新开始Apple Music并保持两分钟，
同步采集 `/tmp/sila-corep4x-fixed-live.log`。音频长播放问题仍待这轮实流验收，不标记完成。
串口使用DTR/RTS均true打开，已实测接续300秒uptime而不重启；false/false曾触发复位，应避免反复重开。


## 2026-12-07 音乐持续断续：普通 SRAM 与 RTC 任务栈对照

用户确认进度正常但音乐仍断续、爆音。固定9cabb577诊断版的实流再次出现
约6.3ms/包解密、丢包及缓冲欠载；不能用先前0.2ms的独立基准宣告修复。
两个核心单独运行均能复现慢速，缓存预取开关也没有消除它。

进一步发现IDF的 `MALLOC_CAP_INTERNAL` 包含RTC内存；此前仅检查internal=true不足以证明
工作包和任务栈处于普通HP SRAM。实机在相同固件、同样1452字节有效密文、32包完整鉴权和明文验证下，
仅改变测试任务栈位置：

| 核心 | 普通 SRAM 平均/最大 | RTC 栈平均/最大 |
| --- | --- | --- |
| 0 | 231 / 1101 µs | 3490 / 5003 µs |
| 1 | 209 / 329 µs | 6095 / 6604 µs |

四组wire均在普通SRAM，RTC组stack_rtc=1。该对照证实RTC栈能够复现实时路径量级的开销；
没有记录手机密钥或音频内容，也没有降低音频采样率、声道数或绕过鉴权。
对照固件的普通DMA内部内存仅约8.6KB，独立早建控制台与后建任务的分配结果不稳定，
因此之前出现同一函数0.2ms与6ms的悬殊差异。对照日志 `/tmp/sila-corep4x-rtc-compare.log`。

修正版仅调整CoreP4X板级默认：禁用RTC内存作为动态堆；L2从256KiB改128KiB，
释放128KiB普通SRAM并补足去掉RTC堆后的余量；保持128字节缓存行和现有SDIO池对齐包装。
Sila的sdkconfig和默认缓存/堆配置未改。临时fast/slow测试任务及静态测试栈已移除，
保留只读 `sc audio bench0/bench1`、`sc audio memory`，可查看音视频任务的stack_rtc。

应用SHA-256：`7eac6124cc65dba80de8cbd5a4e700ae2659c21ebf846f698de098e4e7ab94db`，大小2603744字节。
已核对P4 MAC并写入校验成功。重启后普通内部空闲约121KB、DMA内部约114KB，
RTC堆为0；pcm_play、h264_recon及video任务stack_rtc均0。
两核鉴权基准237/203µs，视频sub=442/dec=441/rej=0，不再频繁重建解码器。
`stackchan.local`网络状态GET通过，connected/mdns_ready=true、error=0。
主机测试通过，鉴权/篡改测试最近一轮通过；构建仅有既存OpenH264警告。

当前已固定此固件，请用户重新播放音乐约2分钟并触发导航，
同步日志 `/tmp/sila-corep4x-hp-sram-live.log`。这些初步指标不替代真实长播放验收，结果待补。
结构化证据 `artifacts/corep4x-audio-memory-verification.json`。


修正版随后采到真实48kHz双声道媒体流：首包uptime76.688秒，至91.645秒累计2029包，
auth/format错误、sink_drops、lost/reordered均0；平均解密253µs、入队67µs、尾部统计70µs。
播放缓冲约61–67ms，underrun/rejected/rebuffer/reanchor/lock_miss均0，实际packet_rtc/stack_rtc均0。
这是实流证据，但只覆盖约15秒，不能替代两分钟听感验收。
约uptime93.5秒后Mac调试USB消失（serial Errno6），网页两状态接口仍正常响应；
已询问是否拔线并请求接回，固件保持不变，不将此现象直接定为崩溃或重启。


## 2026-12-08 CoreP4X 1.0.0 正式版提交 M5Burner

按用户明确指示，以正式版1.0.0提交，只新建CoreP4X固件条目；无线CarPlay列TODO，
记录CSR8510和Broadcom BCM20702后续适配。未提交Sila固件，也未改变Sila的发布脚本。

M5Burner条目 **CarPlay + StackChan Body · CoreP4X**，设备CoreP4X，
分类Audio & Media / Robotics & Control，固件ID **2130132694686543874**。
已用用户现有Chrome登录态实际上传并在版本页看到 **1.0.0 待审核 / 公开**；
这表示公开申请已提交，不表示M5Stack已审核通过。
审核记录：<https://burner.m5stack.com/developer/firmware/2130132694686543874/versions>。
本任务单独创建的Chrome窗口已关闭并在窗口列表确认消失，原有窗口保留。

新增 `scripts/package_corep4x.py`，只接收CoreP4X/IDF5.5.3正式配置构建，
核对分区、应用版本及仓库已公开身份材料的固定哈希；不读取设备Flash。
将bootloader@0x2000、partition-table@0x8000、app@0x20000合并为从0x0烧录的BIN，
并验证三个段完全一致、NVS/PHY空洞均为FF。**这是CoreP4X全新布局的发布镜像，
不能用于Sila或套用Sila的保留分区刷写方法。** 全镜像会清空覆盖范围内的设置。

完整镜像2734816字节，SHA-256
`5cc961a959eba3a6373429fc5778e4ebe35cebb9a4639619dfb6d747f89d31f9`。
其中应用仍为此前实机已写入的`7eac6124...94db`，本次没有重新编译或刷写设备。
正式版说明见[CoreP4X 1.0.0](releases/corep4x-v1.0.0.md)。

同版本完整对应源码以500个文件的独立ZIP发布，包含CoreP4X改动、实际构建sdkconfig和
OpenH264源码；排除设备日志、回读备份、个人配置、浏览器状态和本地排障日志。
GitHub自动生成的仓库快照不代替该源码附件，发布说明已明确。
正式发布地址：<https://github.com/zhuzhe1983/sila_esp32p4xc5_carplay/releases/tag/corep4x-v1.0.0>，
isDraft=false、isPrerelease=false。镜像及源码的GitHub服务端digest已与本地校验一致。

重新运行两板LVGL测试通过，封面使用当前CoreP4X Body页面的程序渲染截图；
源码ZIP CRC和全部文件SHA-256通过，打包布局和镜像一致性检查通过。
提交回执 `artifacts/corep4x-m5burner-publication-20261208.json`，
发布文件 `artifacts/releases/corep4x/v1.0.0/`。


## 2026-12-09 CoreP4X 1.1.0 无线版提交

用户确认无线音乐播放成功、音质正常后，授权以正式版发布。GitHub main 已推送 CoreP4X/StackChan 及无线源码，
项目简介和 README 写明 CSR8510 + C6 AddOn 要求；对应版本为
[CoreP4X 1.1.0](https://github.com/zhuzhe1983/sila_esp32p4xc5_carplay/releases/tag/corep4x-v1.1.0)。

已在原 M5Burner 固件条目新增 **1.1.0，公开、待审核**；公共简介的无线功能和硬件说明也已保存，状态为 **资料审核中**。
旧版 1.0.0 已发布。新版本和公共资料均等待 M5Stack 审核，不表示当前已公开上架。
说明列出 VCK V-BTD05 / CSR8510 商品链接、USB-A 接线、C6 AddOn、首次配对、Wi-Fi 媒体、同热点 Body HTTP/Siri 控制；BCM20702 仍待适配。

完整镜像 3468880 字节，SHA-256 `bddcb7a05730d500106f71a4eff965a44be2ea9ed39ad636143e5a0eba423275`，从0x0烧录。
应用 SHA-256 `d6f67f1edcd9850a35186a94e8214bc379fcfcc5b8bffec8bf6cc4d0c2a4bab2`；本次更新独立的 CoreP4X 版本号1.1.0，Sila仍为1.0.0。
源码 ZIP 的605个文件哈希、CRC及491个对应Git提交文件均已校验；GitHub 服务端附件 digest 与本地一致。
发布回执见 [1.1.0 提交记录](releases/corep4x-v1.1.0-publication.json)。发布专用 Chrome 窗口和临时 Playwright 会话已关闭。
