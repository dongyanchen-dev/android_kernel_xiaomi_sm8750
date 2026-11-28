# 补丁清单

两个来源：GPU 补丁来自上游（哈希锁定），`001x` 是本项目在麒麟 GFB 真机上验证过的板级修复。

| 文件 | 作用 | 应用方式 |
|---|---|---|
| `0001-msm-signal-completed-hw-fences.patch` | hw_fence 在中断里直接 signal，不再等 `retire_submits()` 逐个回收（对应 dmesg 的 `delay in fenced register write`） | `tools/apply-gpu-reclaim-fixes.py`（带哈希校验） |
| `0002-msm-block-active-reclaim-only-in-kswapd.patch` | 只有 kswapd 才允许为活动 BO 阻塞；直接回收不再等满 10 jiffies | 同上 |
| `0010-bt-hciuart-qca-allow-modular-uart.patch` | `BT_HCIUART_QCA` 去掉 `depends on BT_HCIUART`（tristate，`=m` 时会把 bool 压成 `n`），只保留 `depends on BT_HCIUART_SERDEV` | `patch -p1` |
| `0011-btqca-do-not-force-bdaddr-property.patch` | 不再设 `HCI_QUIRK_USE_BDADDR_PROPERTY`。本板 DT 没有 `local-bd-address`，设了会让设备被判 `HCI_UNCONFIGURED`，`hciconfig up` 报 `95` | `patch -p1` |
| `0012-arm64-cpuinfo-export-hardware-line.patch` | `/proc/cpuinfo` 增加 `Hardware : Xiaomi Pad 8 Pro (SM8750)`。ARM64 既没有 `model name` 也没有 `Hardware`，UKUI 设置里的 CPU 页会显示 `Unknown` | `patch -p1` |
| `0013-dts-piano-max-speed-and-swr2.patch` | 蓝牙 UART `max-speed` 3.2 Mbaud → 1 Mbaud；启用 `&swr2` | `patch -p1`（**需 DTB 生效才有效果**） |

## 注意事项

- `0010` 生效的前提是 **`make syncconfig`**（或全量重编）。只改 Kconfig 不重建 `auto.conf` 时，
  `hci_qca.o` 根本不会被编译，`hci_uart.ko` 里没有 QCA 协议，`btattach -P qca` 会报
  `Protocol not supported`。
- `CONFIG_BT_HCIUART` 必须是 **`=m`**：`=y` 时驱动在开机 0.5 秒就 probe，那时 rootfs 还没挂载，
  读不到 `/lib/firmware/qca/gngbtfw20.mbn`。
- `0011` 的副作用：`btqca.c` 里 `bda` 仍被 `sizeof(*bda)` 使用，不会产生 unused 警告。
- `0013` 改的是 DTS。**这台机器的 DTB 由 ABL 内置，改 DTS 不会自动生效**，
  详见仓库 README 的“DTB 在这台机器上不能生效”一节。

## 校验

```bash
cd <kernel-tree>
for p in <repo>/kernel/patches/001*.patch; do patch -p1 --dry-run -i "$p"; done
```

`gpu-reclaim-fixes.json` 记录了 `0001`/`0002` 的来源提交与 SHA-256，供 `apply-gpu-reclaim-fixes.py` 校验。
