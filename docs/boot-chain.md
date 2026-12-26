# 两阶段启动链与分区布局

Cat S22 Flip 原厂固件采用 32 位内核（Linux 4.9），无法直接引导标准 ARM64 Android `boot.img`。本移植采用 **原厂 `aboot` → 静默 `lk2nd` → 主线 ARM64 Linux 7.3.11 → LineageOS 24.0** 的两阶段启动链。

```text
原厂 aboot (32-bit, 未改动)
  └─> 静默 lk2nd-v2-20.0 (boot 分区 0..512 KiB, 跳过正常启动文本/Logo)
        └─> Header v0 ARM64 boot.img (boot 分区 512 KiB..~13 MiB, Image.gz-dtb)
              └─> Linux 7.3.11 (quiet loglevel=0 console=null)
                    └─> LineageOS 24.0 (user / release-keys / SELinux Enforcing)
```

> [!IMPORTANT]
> `lk2nd-v2-20.0` **要求子 `boot.img` 使用 Android Boot Header v0**（`Image.gz-dtb`、`--base 0x80000000`、`--kernel_offset 0x00200000`、`--ramdisk_offset 0x03600000`、`--tags_offset 0x00000100`、`--pagesize 2048`，约 `13 MiB`）。`m bootimage` 默认生成的 `64 MiB` Header v2 镜像会被 `lk2nd` 拒绝并退回 `lk2nd-msm8952` fastboot；[scripts/build.sh](../scripts/build.sh) 已自动重打包为 Header v0。

## 静默 `lk2nd` 补丁

使用 [scripts/patch-lk2nd-silent.py](../scripts/patch-lk2nd-silent.py) 对官方 `lk2nd-v2-20.0.img`（`514,048` B）执行单指令补丁：

- 将 `display_default_image_on_screen()` 入口（文件偏移 `0x2a2bc`，VA `0x8f62a2bc`）的 `cc309fe5` 替换为 ARM `bx lr`（`1eff2fe1`）。
- 重算 Android Boot Header v2 的 SHA-1 `id` 字段。
- 正常引导路径不再绘制任何 `lk2nd` 字符或画面，按音量键进入 `lk2nd` fastboot 菜单时 `display_fastboot_menu()` 仍完整保留。

## 首屏 Logo 交接与关机清屏

内核侧通过以下最小改动维持稳定无闪烁的过渡体验：

1. `msm_mdss.c` 在触发 `GCC_MDSS_BCR` 复位前调用 `msm_mdss_blank_boot_backlight()` 并等待 `20ms`，避免复位瞬间屏幕残留画面变暗/撕裂。
2. `pwm_bl.c` 在 `cat,s22flip` 上跳过 `probe` 阶段多余的背光更新；`panel-cat-s22flip.c` 在首次 `enable` 时增加 `35ms` 延时。
3. `msm_fbdev.c` 与 `msm_kms.c` 从启动保留内存 `0x90001000` 复制原厂 CAT Logo 到 `fb0`；`msm_atomic.c` 在用户空间首帧提交时清零 `fb0`，确保**关机时不会再显示原厂 CAT Logo**。

内核命令行保留 `quiet loglevel=0 console=null vt.global_cursor_default=0`，并关闭 `CONFIG_LOGO` 与 `CONFIG_FRAMEBUFFER_CONSOLE`（保留 `CONFIG_DRM_FBDEV_EMULATION=y` 以供外置附屏 `/dev/graphics/fb1` 使用）。

## 分区视角差异

| 视角 | 分区 | 说明 |
| --- | --- | --- |
| Linux / Android / Recovery | `mmcblk0p51` (`64 MiB`) | 合并后的完整 `boot`：`0..512 KiB` 为 `lk2nd`，`512 KiB..64 MiB` 为子 `boot.img` |
| Linux / Android / Recovery | `mmcblk0p52` (`64 MiB`) | 独立的 `recovery` 分区 |
| `lk2nd` fastboot (`wrp0`) | `wrp0p56` (`512 KiB`) | `lk2nd` 自身 |
| `lk2nd` fastboot (`wrp0`) | `wrp0p50` (`63 MiB`) | 独立的子 `boot.img` |

向原厂 `aboot` fastboot 刷写 `boot` 时，必须在标准 `boot.img` 前拼接填充至 `524,288` B（512 KiB）的 `lk2nd` 镜像，即 `boot-combined.img`。
