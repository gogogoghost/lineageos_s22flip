# 源码和第三方组件

| 组件 | 来源与基线 |
| --- | --- |
| Android 平台 | [LineageOS 24.0](https://github.com/LineageOS/android)，manifest 提交 `8f999e214b9134cad51f34ff78ac62cb9c1db8a1`（锁定清单见 `manifests/lineage-24.0-s22flip.xml`） |
| 主线公共仓 | `LineageOS/android_device_mainline_common`、`android_hardware_mainline_common`、`android_external_mesa` 等（见 `manifests/local-mainline.xml`） |
| Linux 内核 | Linux stable `v7.3.11`（`5e357b17c0c27529e0b1b9f1cf9abac3050b4d6f`） |
| `dm-default-key` 移植 | Android Common Kernel `android-mainline-7.3`（`d9ee36f9bbc0b49f04f192bd19e10a0651503732`） |
| 引导程序 | `lk2nd`（`lk2nd-v2-20.0.img`），经 `scripts/patch-lk2nd-silent.py` 屏蔽正常启动画面 |
| 硬件参数参考 | Cat S22 Flip 原厂 V30 固件（`LTE_S02113.11_N_S22Flip_0.030.03`）设备树与运行实测，以及 crisazas 的 `cat-s22flip-linux` |
| 文档与仓库结构参考 | [lineageos_wormdingler](https://github.com/gogogoghost/lineageos_wormdingler) |

## 许可证与说明

- 本仓库新增脚本、配置、用户空间工具与文档遵循 [Apache-2.0](../LICENSE)。
- `patches/kernel-cat-s22flip.patch` 对应的内核改动遵循 Linux 内核原许可证（GPL-2.0）。
- 各平台补丁遵循对应上游项目许可证。
- 仓库**不包含**任何签名私钥、编译产物镜像、`.ko` 二进制模块或原厂闭源固件；Modem / WCNSS / ADSP 固件在运行时由 `s22flip-hw-init.sh` 直接从设备只读分区挂载读取。
