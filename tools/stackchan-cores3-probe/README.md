# CoreS3 / StackChan Body 交叉检测

独立于 CarPlay 的只读诊断程序，用同一个 Body 对比 CoreP4X 与 CoreS3。
舵机解析和 IO 扩展器均使用 M5Stack 原厂驱动，以减少共用自研代码造成的误判。

## 行为

- 开机检测 Body IOE 0x6F 并请求 VM 关闭，不进行舵机探测。
- 屏幕 `Detect only` 只有 USB Serial/JTAG 未连接电脑时才允许检测。
  仍须先拔掉全部 USB 线，使用电池；该状态不能识别纯供电线。
- UART1 TX6 / RX7、1Mbps，ID1 / ID2，调用原厂 `ReadPos`、`Ping`。
- version2 直接采用官方主仓库 PY32IOExpander 驱动，通过当前 M5Unified 的原生
  I2C master handle 访问；不自行实现 GPIO 寄存器修改，不强制 VM 驱动模式。
- 检测按官方 `hal_io_expander.cpp` 顺序：VM 上电后等 200ms，配置 RGB，
  再等 200ms，清黑、等 50ms、再次清黑，然后才初始化 UART。
  启动等待期间保持 UART 静默，先读取位置再单独关闭两轴扭矩，最后关闭 VM。
  没有目标位置、扭矩开启、回中、模式切换、舵机 ID/波特率或 EEPROM 写入。
- NVS `scs3_probe/last` 保存最后一次结果；连回电脑复位后也能读取。
- version2 另保存上电前后 GPIO mode/out/in/pull-up/pull-down/drive/PWM/config
  寄存器快照；这些回读不能代替实际 VM 电压测量。
- 串口 `status` 或 `diag` 只读上次结果；不提供串口启动检测命令。
- 串口 `ioetest` 用于 VM 关闭时对照原生 IDF 与 M5Unified 的寄存器读取，
  包含 repeated-start、STOP 分开的读取、空闲等待和黑色 RGB 刷新；不启用 VM 或 UART。
  它会清黑灯条，因此不属于完全无写入的测试。

## 构建与写入

```sh
pio run -d tools/stackchan-cores3-probe
pio run -d tools/stackchan-cores3-probe -t upload --upload-port /dev/cu.usbmodemXXXX
```

PlatformIO/PioArduino 55.03.311，Arduino ESP32 3.3.11，M5Unified/M5GFX 0.3.1。
示例中的 XXXX 必须替换为按 MAC 找到的实际端口。USB 换口或换头后串口名会变化，
同一个串口名也可能先后属于 P4X 和 S3；必须核对芯片与 MAC，不可将该 S3 镜像写入 P4X。
本次 CoreS3 为 ESP32-S3 rev0.2 / 16MB Flash，MAC `48:27:E2:78:F9:04`。
CoreP4X 为另一个设备 `80:F1:B2:DC:59:7D`，本次不写入它。

## 使用

关机并拔 USB 后，将 CoreS3 安装到待测 Body；电池开机后点 `Detect only`。
屏幕显示 ID1/ID2 的 raw 与原厂驱动通信错误码，结束时提示 VM 关闭。
`BOTH REPLY` 仅证明读到了位置，不等于已测试电机转动或负载。
完成后连接 Mac，用 115200 串口发送 `status` 读取记录。
若未装 Body，显示 `Body: not attached` 属于预期状态。

## 原厂驱动来源

`lib/StackChanServo/src/{INST.h,SCS.cpp,SCS.h,SCSCL.cpp,SCSCL.h,SCSerial.cpp,SCSerial.h}`
逐字复制自 [M5Stack/StackChan-BSP](https://github.com/m5stack/StackChan-BSP)
提交 `e2f3b02dbe7f28e26a02adc72bef3aa2c545e4a0` 的
`src/drivers/FTServo_Arduino/src/` 子集，未修改；上游 MIT 许可证保留在同目录 `LICENSE`。

这七个文件也与 [m5stack/StackChan](https://github.com/m5stack/StackChan) 主仓库提交
`28b9f0c8bd6acd81cb3c70f1a93c3e373b39d400` 的 `firmware/main/hal/drivers/FTServo_Arduino/src/`
逐字相同。`lib/OfficialBodyIOE/src/` 的两个文件逐字复制自该主仓库提交的
`firmware/main/hal/drivers/PY32IOExpander_Class/`，上游 MIT 许可证一并保留。

这仍是诊断程序，未替换为完整官方发行固件。显示与主机 PMU 使用 M5Unified；
为防止连线时启动电机，官方开机自动上电动作被延后至离线按 `Detect only`，检测结束增加 VM 关闭。
之前 version1 只使用原厂 UART 层、VM 控制仍为本地实现且在供电启动期间反复发关扭矩；
那一版的失败不能单独用来确认硬件故障。

## 当前实机状态与回读限制（2026-12-07）

version2 离线记录仍为两轴 `ping=-1/raw=-1/ERR_NO_REPLY`。上电后首个
GPIO mode 快照曾读到 `0xF40C`，恰好与 LED 数量及 PWM 频率寄存器的两字节相同，
不能把这个孤立快照视为 GPIO 配置确实改变。VM 关闭时的原生/混合接口、连续读取、
空闲后首读以及 RGB 刷新后首读均未重现；读时序或接口混用是待验证假设，未确认根因。

为做独立对照，CoreS3 后续改写为 M5Burner 中 M5Stack 发布的完整
`StackChan-UserDemo V1.6.2`，而非此诊断程序；具体来源、散列和烧录状态见
`docs/corep4x-stackchan.md`。不能继续把该设备的屏幕或串口行为当作本程序。
用户随后确认官方自检左右转、抬头正常。因此本程序的无应答结果不能作为
底座电机/供电损坏的依据；应先定位诊断实现与官方成功版本的差异。
