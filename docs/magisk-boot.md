# Magisk 与 `boot` 分区注意事项

> [!CAUTION]
> **不要在正常 Android 系统或 Recovery 下直接用 Magisk「直接安装」写入 `/dev/block/by-name/boot`（`mmcblk0p51`）。**

## 原因

Cat S22 Flip 的 `boot` 分区（`mmcblk0p51`，64 MiB）在 Linux、Android 和 Recovery 视角下是一个**合并分区**：

- `0 .. 512 KiB`：`lk2nd` 第二阶段引导镜像。
- `512 KiB .. 64 MiB`：标准 ARM64 Android 子 `boot.img`。

只有在 `lk2nd` 自己的 fastboot 菜单（`fastboot getvar product` 为 `lk2nd-msm8952`）中，`lk2nd` 才会把 `boot` 拆分为 `wrp0p56`（`lk2nd`）和 `wrp0p50`（子 `boot`）。

因此，如果直接让 Magisk 或 Recovery 读取/写入 `mmcblk0p51`，Magisk 会读到开头的 `lk2nd` 头，修补后写回会破坏或覆盖 `lk2nd` 导致无法启动。

## 正确操作方式

1. 导出**不含 `lk2nd` 前缀的纯净子 `boot.img`**（例如构建产物中的 `boot.img`，或从 `mmcblk0p51` 跳过前 `512 KiB` 导出）：

   ```sh
   dd if=/dev/block/mmcblk0p51 of=/data/local/tmp/sub-boot.img bs=512K skip=1
   ```

2. 在 Magisk App 中选择「安装 → 选择并修补一个文件」，选中 `sub-boot.img`，得到 `magisk_patched.img`。
3. **刷回方式二选一**：
   - **推荐（`lk2nd` fastboot）**：进入 `lk2nd` fastboot 菜单，确认 `fastboot getvar product` 为 `lk2nd-msm8952` 后直接刷入：

     ```sh
     fastboot flash boot magisk_patched.img
     ```

   - **原厂 `aboot` fastboot**：先用完全相同的 `512 KiB` 静默 `lk2nd` 前缀重新拼接为 `boot-patched-combined.img`，再刷入 `boot`：

     ```sh
     { cat lk2nd-v2-20.0-silent.img; head -c $((524288 - $(stat -c%s lk2nd-v2-20.0-silent.img))) /dev/zero; cat magisk_patched.img; } > boot-patched-combined.img
     fastboot flash boot boot-patched-combined.img
     ```

操作前请务必备份当前可启动的 `boot-combined.img` 与 `sub-boot.img`。
