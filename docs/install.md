# 安装与刷机

## 前提条件

- 已解锁 Bootloader 的 **Cat S22 Flip**（已验证 V30 固件 `LTE_S02113.11_N_S22Flip_0.030.03`）。
- 电脑端安装 `adb` / `fastboot`（Android Platform Tools）。
- 确认分区容量：`super` 为 2.5 GiB（`2684354560` B），`boot`、`recovery` 为 64 MiB，`cache` 为 256 MiB。

> [!WARNING]
> **切勿刷写 `aboot` 分区。** 如果当前处于原厂 `aboot` fastboot（`fastboot getvar product` 返回 `msm8937`），刷入 `boot` 时必须使用拼接了 512 KiB 静默 `lk2nd` 前缀的 `boot-combined.img`。

## 首次安装

进入 bootloader fastboot 后执行（将路径替换为实际产物目录）：

```sh
fastboot flash boot boot-combined.img
fastboot flash recovery recovery.img
fastboot flash vbmeta vbmeta.img
fastboot flash vbmeta_system vbmeta_system.img
fastboot flash super super.img
```

如果此前执行过 `fastboot erase cache`，Recovery 启动时会报 3 条 `/cache` 挂载错误（`FS_STAT_INVALID_MAGIC`）。先创建并刷入一个带 `/recovery` 目录的干净 256 MiB `ext4` `cache` 镜像：

```sh
mkdir -p cache-root/recovery
mke2fs -t ext4 -b 4096 -d cache-root cache-clean-ext4.img 256M
fastboot flash cache cache-clean-ext4.img
```

首次从其他 ROM / 旧签名切换过来时，需清空用户数据；若只是保留现有数据升级，请跳过此步：

```sh
fastboot format:f2fs userdata
fastboot reboot
```

## 原地升级（保留数据）

- **仅更新用户空间 / HAL / 附屏守护进程**：

  ```sh
  fastboot flash super super.img
  fastboot reboot
  ```

- **更新内核 / DTB**：需同步更新 `boot-combined.img` 以及包含匹配 `vermagic` 模块（71 个 `.ko`）的 `super.img`，避免模块加载失败：

  ```sh
  fastboot flash boot boot-combined.img
  fastboot flash super super.img
  fastboot reboot
  ```

- 升级时**不要使用 `fastboot -w`**，以免擦除干净的 `ext4` `cache` 分区和用户数据。

## 在 `lk2nd` fastboot 下刷入子 `boot.img`

如果设备处于 `lk2nd` 自己的 fastboot 菜单（`fastboot getvar product` 返回 `lk2nd-msm8952`），它会自动把 `boot` 分区拆分为 `lk2nd`（`wrp0p56`）和子 `boot`（`wrp0p50`），此时可以直接刷入不含 `lk2nd` 前缀的标准 `boot.img`：

```sh
fastboot flash boot boot.img
```

详见 [Magisk 使用说明](magisk-boot.md)。
