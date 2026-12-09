# Sila 移植来源与验收范围

本工作区基于 sky18Dragon/CarPlay-Tab5 提交 `82b7f5882f449429d0248d8648cd60edc7b5d7f6`。下文保留上游历史来源与验证记录；其中 Tab5 或已连接手机的历史验证不表示本次 Sila 板已经完成手机端到端验收。本板当前状态以根目录 README 和本次运行日志为准。

`components/esp_lcd_axs15260` 来自 Ergou-/esp32-p4-c5-aibox 的 mipi_lcd 分支提交 `4dc245529e592cb3bb1ff64cea3841a7e1f0503e`，按源文件声明的 Apache-2.0 保留，修改说明见组件 PROVENANCE.md。Apache-2.0 及 OpenH264 BSD-2-Clause 文本也随二进制包保留在 licenses/。

# Third-party source

`main/usbmux.cpp`, `main/usbmux.h`, `main/lockdown_reply.h`, `main/mux_channels.cpp`, `main/mux_channels.h`,
`main/lockdown_client.cpp`, `main/lockdown_client.h`, and `main/lockdown_xml.h` are adapted from
[xmz28/Carplay-S3](https://github.com/xmz28/Carplay-S3/tree/79a9f169f275b283f2909c5a326ed03c716c0d02),
commit 79a9f169f275b283f2909c5a326ed03c716c0d02. Source files specify GPL-3.0-or-later;
license text is retained at `licenses/Carplay-S3-GPL-3.0.txt`.

Tab5 modifications: accept 64/512-byte bulk endpoints, expose a C ABI and periodic
status, rename the client label, add single-phone pairing persistence in the existing
NVS namespace `tab5_pair` without erase/migration, and retain TLS through the CarKit/iAP2 session. Multi-stream transport is included
for the pairing worker. CarKit/iAP2 progression uses an explicit auth provider. XML helper routines are extracted for host tests.
No external authentication identities or release firmware are imported. The pairing
build has been flashed with explicit user authorization; pairing, TLS QueryType and
reboot identity reuse have been verified on the connected phone.

The resulting firmware includes GPL-covered code; redistribution must comply with
applicable GPL source/license obligations. This notice does not relicense third-party
BSP/SDK libraries, whose own notices remain in their packages.


## iAP2 link diagnostic

`main/vendor/iap2_core.c` and `.h`, `main/iap2_client.h`, and
`tests/iap2_core_test.c` are copied from the same pinned Carplay-S3 commit.
The core retains the DiPlay contributors and ESP32 CarPlay Web Relay contributors
copyright notices and GPL-3.0-or-later terms. Upstream provenance is retained in
`main/vendor/UPSTREAM.md`. `main/iap2_client.cpp` now adapts the upstream authentication, identification and
media-session control flow through a provider API; no real credentials are included. The CarKit StartService block is adapted from the
upstream Lockdown client, with validation of the optional SSL flag.

## 离线协议核心（2026-11-06）

`main/core/ntb16.h`、`main/core/airplay_rtsp_codec.c/h` 和
`tests/test_ntb16.cpp` 移植自同一固定 Carplay-S3 提交
`79a9f169f275b283f2909c5a326ed03c716c0d02`，按 GPL-3.0-or-later 保留，
详见 `main/core/UPSTREAM.md`。

## OpenH264 与合成视频测试（2026-11-06）

Cisco OpenH264 v2.6.0（commit `652bdb7719f30b52b08e506645a7322ff1b2cc6f`）
按 BSD-2-Clause 使用；许可证在 `components/openh264_sw/LICENSE`。
下载工具、组件 CMake 适配和 `tests/assets/high_fixture.bin`、`high_ltr.bin`、
`high_ltr_crc.h` 源于上述固定 Carplay-S3 提交，保留其 GPL-3.0-or-later
项目来源。测试素材是合成码流，不含用户媒体。参考值来自上游 FFmpeg 校验；
本项目另外执行 OpenH264 解码逐帧比较，不把参考值本身当作通过证据。

## NCM 与 AirPlay 协议组件（开发集成中）

`main/ncm_host.cpp/h`、`components/airplay_*`（control、timing、screen、
media_bridge、session、pairing、rtsp）、`components/net_port`、`time_port`、
`media_bridge` 和 `auth_port` 来源于同一固定 Carplay-S3 提交
`79a9f169f275b283f2909c5a326ed03c716c0d02`，保留 GPL-3.0-or-later 声明。
本节所述协议移植本身不含认证凭据；后续附带的实验认证材料见下方软件认证 provider 说明。auth_port 未注册 provider 时明确返回不支持。
本地 NCM 改用 CDC Union 关联，并支持高速端点，修正分配失败回收和数据端点停止。
协议组件复制和编译不等于服务已启动；运行路径及验证状态以执行记录为准。

## AirPlay 本地身份及 Ed25519

`airplay_identity_port`、`airplay_pairing_store`、`airplay_software_provider`
源于前述固定 Carplay-S3 提交。模板 plist 不含认证私钥。
`components/ed25519` 保留 Orson Peters 的 zlib 风格许可证
（`components/ed25519/LICENSE`），原始版权及来源文件保留。
本地改动将 AirPlay 接收器身份与控制器记录分别放入现有 NVS 的
`tab5_ap_id`、`tab5_ap_pair` 命名空间，与 Lockdown `tab5_pair` 分离。

`tests/test_airplay_bplist.c` 与 `tests/test_airplay_screen_codec.c` 亦移植自固定
Carplay-S3 提交，用于对本项目所编译的协议源码运行主机边界测试。
`configure_tab5_info.py` 是本地新增的能力模板规范化与检查脚本。

完整 `main/iap2_client.cpp` 控制流程和 `main/core/iap2_params.h`、
`tests/test_iap2_params.cpp` 来自同一固定上游提交；本地改为 Tab5 身份、
显式 NCM 接口配置、通用认证 provider 和本地服务生命周期，不复制认证凭据。

## 可选 iAP2 软件认证 provider

components/auth_software_provider 源于上述固定 Carplay-S3 提交 src/vendor/auth_software_provider.c/h，保留 GPL-3.0-or-later。本地增加可选构建、签名互斥锁、敏感临时缓冲清零和实际 raw 签名验证自检。实验身份材料现随项目保存在 `secrets/mfi/`，源自 DiPlay v0.2.21 APK 的 `assets/offline-mfi`；DER 证书由 PKCS#7 容器提取。材料不作为 GPL 源码再许可，本项目未独立确认更早来源或分发授权范围。来源、文件校验和构建边界见 [软件认证接入](docs/软件认证接入.md)。

`components/openh264_sw/cabac_decoder_esp.cpp` and `cabac_bin_inline.h` are modified copies of OpenH264 v2.6.0 `cabac_decoder.cpp` (BSD-2-Clause), changed to use 32-bit arithmetic.

## CoreP4X ST7102 初始化表

CoreP4X 的 `stackchan.local` 使用 Espressif `espressif/mdns` 1.9.1（Apache-2.0），
通过 IDF Component Manager 下载，固定版本及校验和记录于 `dependencies.lock`；
原始许可证保留在依赖包 `managed_components/espressif__mdns/LICENSE`。

`components/sila_board/st7102_init.h` 提取自 [M5CoreP4X-UserDemo](https://github.com/m5stack/M5CoreP4X-UserDemo) 提交 `2bd4c4435ccb2d9deebe5783bf3b4fb3aed80923` 的 `esp_lcd_st7102/include/esp_lcd_st7102.h`，原文件署名 Espressif Systems (Shanghai) CO LTD，声明 Apache-2.0，已保留。来源与本地实现范围见 [CoreP4X 说明](docs/corep4x-stackchan.md)。

## CoreS3 底座交叉检测驱动

`tools/stackchan-cores3-probe/lib/StackChanServo/src/` 的 SCSCL/SCS/SCSerial 与 INST.h
逐字复制自 [StackChan-BSP](https://github.com/m5stack/StackChan-BSP) 提交
`e2f3b02dbe7f28e26a02adc72bef3aa2c545e4a0`；未修改，保留上游 MIT 许可证及文件署名。
该独立诊断工具还使用 PlatformIO 下载的 M5Unified/M5GFX 0.3.1，依赖源码与许可证位于
工具构建目录 `.pio/libdeps/cores3/`，不纳入 CarPlay 或 Sila 固件。

`tools/stackchan-cores3-probe/lib/OfficialBodyIOE/src/` 的两个文件逐字复制自
[m5stack/StackChan](https://github.com/m5stack/StackChan) 主仓库提交
`28b9f0c8bd6acd81cb3c70f1a93c3e373b39d400` 的
`firmware/main/hal/drivers/PY32IOExpander_Class/`；该目录内保留 MIT 许可证及源文件署名。

## CoreP4X wireless CarPlay protocol work

Based on LIVI by Lasse Heitgres (https://github.com/f-io/LIVI).
The wireless SDP/EIR, iAP2 message structures and authenticated DataStream framing
reference LIVI commit `6f08c8c82634d3ec661b164df91d191c984267bf` (GPL-3.0-or-later;
retain its GPL section 7(b) attribution), PlayPort commit
`9a0882dd0ffe48e467b59d58b12d81391df55ade`, and DiPlay commit
`bf1238ee49dde1f23dd0b8ced1f46893107095f8` (GPL-3.0).
See `components/airplay_iap2_stream/NOTICE.md` for exact source files and notices.
These references do not grant rights to authentication credentials, Apple UI assets
or vendor firmware; none of those are imported by this wireless implementation.
