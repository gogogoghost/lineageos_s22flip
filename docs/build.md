# 构建和签名

## 主机依赖

已在 Debian 13 x86-64 上验证构建。除了 LineageOS 官方构建依赖外，还需要：

```sh
sudo apt install git-lfs curl openssl device-tree-compiler \
    e2fsprogs f2fs-tools kmod libelf-dev libssl-dev \
    ninja-build python3-packaging python3-mako python3-yaml
```

Mesa 构建依赖也可以单独解压到 `.local/mesa-host`（由 `patches/external-mesa.patch` 中的 `BOARD_MESA3D_HOST_TOOLS_DIR` 读取）。

## 同步源码并应用补丁

在本仓库根目录执行（Android 源码目录建议位于独立目录）：

```sh
source_repo=$(pwd -P)
android_root="$HOME/android/s22flip"
mkdir -p "$android_root"
cd "$android_root"
repo init -u https://github.com/LineageOS/android.git -b lineage-24.0 --git-lfs --no-clone-bundle --depth=1
mkdir -p .repo/local_manifests
cp "$source_repo/manifests/local-mainline.xml" .repo/local_manifests/s22flip.xml
repo sync -c -j4 --fail-fast
```

如需完全复现本次构建的锁定提交，可改用本仓库自带的锁定清单 `manifests/lineage-24.0-s22flip.xml`。

然后拉取 Linux `v7.3.11`（`5e357b17c0c27529e0b1b9f1cf9abac3050b4d6f`）、验证基线提交、应用全部补丁并同步 `device/cat/s22flip/`：

```sh
cd "$source_repo"
./scripts/prepare.sh "$android_root"
```

更新板级文件后重跑 `./scripts/prepare.sh --sync-board-files "$android_root"` 即可同步改动。

## 本地签名密钥（外部目录）

**不要把私钥提交到仓库。** 在仓库外（如 `$HOME/keys/s22flip/`）创建发布密钥（RSA 2048：`releasekey`、`platform`、`shared`、`media`、`sdk_sandbox`、`cts_uicc_2021`、`networkstack`、`nfc`；RSA 4096：`bluetooth`、`avb_recovery_rsa4096.pem`；AVB 系统密钥：`avb_system_rsa2048.pem`），然后在 `$android_root/vendor/lineage-priv/keys/` 中放置符号链接、`keys.mk` 和 `board.mk`：

```make
# vendor/lineage-priv/keys/board.mk
BOARD_AVB_VBMETA_SYSTEM_KEY_PATH := vendor/lineage-priv/keys/avb_system_rsa2048.pem
BOARD_AVB_RECOVERY_KEY_PATH := vendor/lineage-priv/keys/avb_recovery_rsa4096.pem
S22FLIP_LOCAL_DEBUG_CMDLINE := audit=0
```

如需临时调试，可在 `S22FLIP_LOCAL_DEBUG_CMDLINE` 中按需加入调试参数；正式 `user` 封板保持 `audit=0`。

如需自动打包扬声器功放 `AW88194` 的校准固件 `aw881xx_acf.bin`（**不要提交到仓库**），请在构建前将其放到 `$android_root/.local/fw/aw881xx_acf.bin`；`device.mk` 检测到该文件后会自动打入 `/vendor/firmware/aw881xx_acf.bin`，确保清空 `/data` 后外放仍正常工作。

## 生成静默 `lk2nd` 并构建镜像

```sh
# 可选：对官方 lk2nd-v2-20.0.img 打静默启动补丁（仅屏蔽正常启动时的 lk2nd 文字/logo）
./scripts/patch-lk2nd-silent.py /path/to/lk2nd-v2-20.0.img /path/to/lk2nd-v2-20.0-silent.img

# 一键构建内核、71 个 .ko 模块、Android user 镜像，并拼接 512 KiB lk2nd 前缀
./scripts/build.sh "$android_root" "$HOME/s22flip-release" user /path/to/lk2nd-v2-20.0-silent.img
```

构建产物保存在 `$HOME/s22flip-release/`，包含 `boot.img`、`boot-combined.img`、`recovery.img`、`vbmeta.img`、`vbmeta_system.img`、`super.img` 和 `SHA256SUMS`。

> [!NOTE]
> 内核与 `.ko` 模块必须在同一条 `LOCALVERSION=` 配置下同时编译，确保 `vermagic` 完全一致（例如 `7.3.11-s22flip`），否则 `s22flip-hw-init.sh` 加载 Wi-Fi / 音频 / 摄像头 / Venus / 附屏模块时会失败。

## 平台补丁说明

全部补丁位于 `patches/`，清单见 `patches/series.tsv`：

| 补丁文件 | 作用 |
| --- | --- |
| `bootable-recovery.patch` | 补充 `<algorithm>` 与 `<vector>` 头文件 |
| `device-mainline-common.patch` | 将 Dalvik heap `2048` 档位阈值由 `1536 MiB` 提到 `1920 MiB`，适配 ~1.8 GB RAM |
| `external-XMP-Toolkit-SDK.patch` | 补充 `vendor_available: true` |
| `external-google-highway.patch` | 补充 `vendor_available: true` |
| `external-skia.patch` | 补充 `vendor_available: true` |
| `external-mesa.patch` | 支持 `BOARD_MESA3D_HOST_TOOLS_DIR`、补充 `<type_traits>`、修正 `msm` 的 `kms_swrast` 回退与 `fd3` 着色器问题 |
| `external-minigbm-upstream.patch` | 适配 `gbm_mesa` 缓冲分配与导入 |
| `external-v4l2_codec2.patch` | 适配 Venus V4L2 编码器参数 |
| `frameworks-av.patch` | `Codec2Client::_CreateFromIndex` 中将 `baseStore->getConfigurable()` 失败的 `CHECK` 改为错误日志并返回 `nullptr`，避免启动阶段 `system_server` 竞态崩溃 |
| `frameworks-base.patch` | 修复无通知灯实现时 `NotificationAttentionHelper` 空指针；允许 `UsbService` 在 `sys.usb.configfs > 0` 时初始化 `UsbDeviceManager`（主线内核无 `/sys/class/android_usb`） |
| `hardware-interfaces.patch` | 移除 `libminradio` 默认 ASan/UBSan/Fuzzer 插桩以节省内存与编译开销 |
| `hardware-mainline-common.patch` | 音频 HAL 补 `<sched.h>`；修复 USB Gadget HAL rc 在 `sys.usb.configfs=2` 下直接启动服务（保持位于 `/etc/` 以被 `init` 的 `/apex/*/etc/*rc` 扫描），以及 `GadgetFunction::NONE` 成功回调误返回 `-1` |
| `packages-modules-Wifi.patch` | 在 `ActiveModeWarden` 的 `CMD_STA_START_FAILURE` 分支增加有界重试（最多 6 次、间隔 4 秒），避免开机时 `wcn36xx`/`wlan0` 尚未就绪导致 Wi-Fi 永久退回 `DisabledState`；关闭 `config_wifiSaeUpgradeEnabled`，避免 `wcn36xx`（无 PMF/BIP `AES-CMAC`）连接 WPA2/WPA3 混合热点时被自动升级到 `SAE` 触发 `status_code=31` 拒连 |
| `system-core.patch` | `libcutils/ashmem-dev.cpp` 的 `is_memfd_fd()` 在 `readlink("/proc/self/fd/...")` 被沙箱（如 WebView `isolated_app`）以 `EPERM`/`EACCES` 拦截时回退至 `fcntl(F_GET_SEALS)` 并保留大小封印检查，修复浏览器/WebView 黑屏与 `ashmem` 日志刷屏；仅告警一次缺少 `/dev/ashmem*` |
| `system-hardware-interfaces.patch` | `SystemSuspend` 读取 `mSuspendTimeFd` / `mWakeupReasonsFd` 前增加 `>= 0` 检查，消除唤醒时无意义报错日志 |
| `system-vold.patch` | 补充 `<algorithm>` 头文件 |
| `kernel-cat-s22flip.patch` | 基于 Linux `v7.3.11` 的全部板级改动（52 个修改文件 + 22 个新增文件；含 `pm8916_lbc` `usb_vbus` 唤醒中断、`wcnss_pa: l9` `regulator-allow-set-load;`、`wcn36xx` 禁用 WCN3620 固件/驱动 PS 与 beacon filter、`tx_compl_ind` `len=16` 兼容修复及 WCN3620 `tx_channel_width_set=1` HT20-only AP 丢包修复） |
