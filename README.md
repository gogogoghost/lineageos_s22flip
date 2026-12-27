# Cat S22 Flip 的 LineageOS

这是 **Cat S22 Flip**（`s22flip`，QM215 / `msm8937`，约 1.8 GB RAM）的 **LineageOS 24.0 / ARM64** 移植，基于主线 **Linux 7.3.11** 内核、Android Go 精简策略和 `lk2nd` 二阶段引导，目标构建为 `user` / `release-keys`、**SELinux Enforcing**。

## 实机状态

| 功能 | 实机状态 |
| --- | --- |
| 启动与存储 | `aboot` → 静默 `lk2nd` → Linux 7.3.11 → Android 24.0；`system`/`vendor`/`product` 为 EROFS，`/data` 为加密 F2FS（`dm-default-key`），`cache` 为干净 `ext4` |
| 主屏与背光 | 480×640 GC9503V DSI 面板，PMIC PWM 背光；开机保留原厂 CAT 启动图，关机无残留 Logo |
| 外置附屏 | 已验证：128×128 SPI 副屏（`cat-s22flip-cover.ko` + `s22flip-coverd`），`pwm-gpio` + `pwm-leds`（2 kHz、`20..110` 随主屏亮度缩放）、`wakelock` 组 + 10s 安全超时续期 + `CLOCK_BOOTTIME` 稳定亮屏 `6s`、无闪烁/无开盖瞬亮；支持合盖深睡下插拔充电（`pm8916_lbc` `usb_vbus` 唤醒中断）自动亮屏 `6s` |
| GPU 与图形 | Adreno 306（Mesa Freedreno / `fd3`）OpenGL ES 硬件加速，关闭 16-bit RGB_565 任务快照以避免花屏 |
| 视频硬解/硬编 | Venus V4L2 硬件编解码（H.264 / VP8 / HEVC 解码，H.264 编码） |
| 摄像头 | GC5035（后置 5MP）与 GC02M2（前置 2MP），经 CAMSS + 自定义 Camera HAL 预览与拍照 |
| 音频与通话 | AW88194 功放、QDSP6 / `q6voice` 语音通路与自定义 AIDL Radio HAL（通话、短信、移动数据 `wwan0`） |
| 无线与传感器 | 已验证：WCN3620 Wi-Fi / 蓝牙（`ActiveModeWarden` 修复开机 `CMD_STA_START_FAILURE` 竞态，重启后自动重连；修复 `wcn36xx` `tx_compl_ind` `len=16` 100 ms 队列锁死与 `l9` 电源 `regulator-allow-set-load;`、禁用 WCN3620 PS/beacon filter 及 `config_wifiSaeUpgradeEnabled` 以兼容 WPA2/WPA3 混合热点，干净 2.4 GHz 信道实测 0% 丢包 / 8 ms 级延迟）、STK8BA50 加速度计与 STK3310 光距传感器（已关闭无用自动旋转持续轮询以省 CPU） |
| 浏览器与 WebView | 已验证：修复 `libcutils/ashmem-dev.cpp` 在 `isolated_app` 沙箱下无法 `readlink("/proc/self/fd/...")` 导致 WebView 黑屏及 `ashmem` 刷屏的问题，Jelly 正常渲染 Google 等网页 |
| 键盘与翻盖 | 实体九宫格矩阵键盘、`SW_LID` 翻盖霍尔开关 |
| 安全与性能 | SELinux Enforcing、本地私钥签名（`release-keys`）、已精简内置冗余应用与启用 LZ4 ZRAM；已修复 `SystemSuspend` 唤醒无效 fd 日志噪音与 `Codec2` 启动竞态 `CHECK` 崩溃 |
| USB / ADB | 已验证：`user` / `release-keys` / SELinux Enforcing 下有线 `adb`（`18d1:4ee7`）与 MTP（`18d1:4ee1`）正常枚举，`vendor.usb-gadget-hal` 正常接管 `ci_hdrc.0`，USB 设置不再崩溃 |

### 已知待办

- Wi-Fi 联网检测地址（`NetworkStack`）与默认 NTP 服务器仍沿用 AOSP 默认值（`connectivitycheck.gstatic.com` / `time.android.com`）。
- 深度休眠下打开翻盖偶发体感延迟亮屏（日志显示从内核上报 `SW_LID=0` 到主屏点亮约 `0.48s`），后续如需进一步优化可排查内核 `dpm_resume()` 耗时。
- 2.4 GHz 拥塞信道或部分 Wi-Fi 6 路由器（启用 TWT / AX 模式）下 WCN3620 可能出现丢包与高延迟，建议将路由器 2.4 GHz 固定在 1/6/11 空闲信道、20 MHz 频宽并仅启用 WPA2-PSK / 802.11b/g/n。

## 安装

使用 `fastboot` 刷入镜像（详见[安装指南](docs/install.md)）：

- 完整或升级系统时，**保留 `/data` 与已格式化的 `ext4` `cache` 分区**（不要直接 `fastboot -w`）。
- 原厂 `aboot` fastboot（`product: msm8937`）刷入 `boot` 时**必须使用带静默 `lk2nd` 前缀的 `boot-combined.img`**，切勿覆盖 `aboot`。

关于 Magisk 与 Recovery 读写 `boot` 的注意事项，参见 [Magisk 使用说明](docs/magisk-boot.md)。

## 从源码构建

同步锁定清单、应用补丁、构建内核与模块、本地私钥签名及打包 `boot-combined.img` 详见[构建指南](docs/build.md)。引导链与启动画面交接见[两阶段启动链](docs/boot-chain.md)，上游基线与致谢见[源码和第三方组件](docs/sources.md)。
