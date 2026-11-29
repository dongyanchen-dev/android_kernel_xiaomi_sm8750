# DTB 交付：改 vendor_boot，不是 boot / dtbo / 内建

> 2026-11-29 实机验证。改了 3 次 vendor_boot，每次都正常开机。

## 结论

本机（piano / SM8750）的 **DTB 来源是 `vendor_boot` 分区**。

```
vendor_boot 布局（header v4）：
  [header 4 KB] [vendor_ramdisk] [DTB，page 对齐] [vendor_ramdisk_table] [bootconfig]

本机实测：
  分区        vendor_boot_b
  文件大小    100,663,296 字节（96 MB 分区）
  vendor_ramdisk_size  24,495,958   → 结束于 0x175E000 之前
  DTB 偏移    0x175E000
  DTB 大小    162,406 ~ 162,410 字节

运行时：
  /sys/firmware/fdt = 758,813 字节
  = vendor_boot 的 162 KB DTB  +  dtbo_b 的 706 KB overlay  →  ABL 合并
```

## 为什么不是别的路径

| 尝试 | 结果 | 原因 |
|---|---|---|
| 塞进 `boot.img` 的 `dtb_size` 字段（偏移 0x6f4） | ❌ 灰屏 | ABL 不读 boot.img 里的 DTB。原厂 `boot_a` 的 `dtb_size` 也是 0 |
| 整个 DTB 塞进 `dtbo_b`（145 KB） | ❌ 开不了机 | dtbo 放的是 **overlay**，不是完整 DTB |
| 317 字节 overlay 塞进 `dtbo_b` | ❌ 开不了机 | 目标属性不在 overlay 里，且合并规则不明 |
| **内建 DTB**（`CONFIG_BUILTIN_DTB`） | ❌ 3 次灰屏 | **ARM64 根本不支持**：`BUILTIN_DTB` 只有 riscv/mips；`GENERIC_BUILTIN_DTB` 无 prompt，arm64 不 select。即使强行给 `arch/arm64/Kconfig` 加选项 + 在 `setup.c` 里用 `__dtb_start` + 在 `free_initmem()` 里保留页面，编出来的 Image 刷进去仍然灰屏 |
| **改 `vendor_boot` 里的 DTB** | ✅ **正常开机** | 正确路径 |

## 操作步骤

```bash
# 0) 先备份（最重要）
sudo dd if=/dev/disk/by-partlabel/vendor_boot_b of=/home/kylin/kbuild/vendor_boot_b-stock.img bs=1M

# 1) 导出分区
sudo dd if=/dev/disk/by-partlabel/vendor_boot_b of=/tmp/vb.img bs=1M

# 2) 提取 DTB（偏移 0x175E000）
python3 - <<'PY'
import struct
d = open("/tmp/vb.img", "rb").read()
o = 0x175E000
sz = struct.unpack_from(">I", d, o + 4)[0]   # FDT totalsize 是大端
open("/tmp/vb.dtb", "wb").write(d[o:o+sz])
print("DTB:", sz, "字节")
PY

# 3) 改属性（注意字符串要用 -t s）
fdtput -t s /tmp/vb.dtb /soc@0/soundwire@7630000 status okay
fdtput -t x /tmp/vb.dtb /soc@0/soundwire@7630000 qcom,dout-ports 0

# 4) 写回（新 DTB 必须 ≤ 原大小，不足补 0）
python3 - <<'PY'
import struct, subprocess
d = bytearray(open("/tmp/vb.img", "rb").read())
o = 0x175E000
sz = struct.unpack_from(">I", d, o + 4)[0]
new = open("/tmp/vb.dtb", "rb").read()
assert len(new) <= sz, "新 DTB 变大，需要重排布局"
d[o:o+len(new)] = new
d[o+len(new):o+sz] = b"\x00" * (sz - len(new))
open("/tmp/vb-new.img", "wb").write(bytes(d))
PY

# 5) 刷入
sudo dd if=/tmp/vb-new.img of=/dev/disk/by-partlabel/vendor_boot_b bs=1M
sync

# 6) 重启后验证
sudo od -An -tx1 /proc/device-tree/soc@0/soundwire@7630000/status   # 应为 6f 6b 61 79 ("okay")
```

一键脚本：`scripts/patch-vendor-boot-dtb.sh`

## 已验证生效的改动

| 属性 | 值 | 效果 |
|---|---|---|
| `soundwire@7630000/status` | `disabled` → **`okay`** | `qcom-soundwire` 驱动成功绑定，`swr2` 起来了 |
| `soundwire@7630000/qcom,dout-ports` | **保持 0** | 改成 1 会让 probe 失败（`-75`） |
| `bluetooth/max-speed` | **保持 3,200,000** | 改成 1,000,000 会让固件下载超时（`-110`） |

## 两个反直觉的坑

**1. `max-speed` 不能降**

DTS 里的注释就写着：`/* Baud index 0x11 (3.2 Mbaud) in every stock gngbtnv20 NVM. */`

固件 NVM（`gngbtnv20.bin`）里波特率是写死的 3.2 Mbaud。驱动会发 `QCA_SET_BAUDRATE` 让固件切速，但如果目标值和 NVM 不匹配，**固件下载阶段就超时**：

```
Bluetooth: hci0: command 0xfc00 tx timeout
Bluetooth: hci0: QCA Failed to send TLV segment (-110)
```

→ **保持 3.2 Mbaud**。蓝牙"每 28 分钟断一次"的根因不是速率，是别的问题（见 ISSUES.md）。

**2. `dout-ports` 不能改**

`drivers/soundwire/qcom.c` 的 `qcom_swrm_get_port_config()`：

```c
ret = of_property_read_u32(np, "qcom,dout-ports", &val);
if (!ret) {
    if (val != ctrl->num_dout_ports)
        dev_err(ctrl->dev, "dout-ports (%d) mismatch with controller (%d)", ...);
    ctrl->num_dout_ports = val;   // ← 覆盖硬件报告的值
}
```

硬件报 `1`，DTB 写 `0` → 只是打条 error 日志，然后**用 DTB 的值（0）覆盖**。改成 1 反而让 `probe` 返回 `-75`。

→ **保持 0**，那条 mismatch 日志无害。

## 当前 DTB 改动清单（`scripts/patch-vendor-boot-dtb.sh` 只做这些）

```diff
  soundwire@7630000 {
-     status = "disabled";
+     status = "okay";
      qcom,din-ports = <4>;
      qcom,dout-ports = <0>;      # 不动
  };
```

其他想改的（麦克风相关的 `vdd-micb-supply`、`uart-has-rtscts`）**还没验证**，不要盲加。

## 复位方法

```bash
sudo dd if=/home/kylin/kbuild/vendor_boot_b-stock.img of=/dev/disk/by-partlabel/vendor_boot_b bs=1M
```

或者 fastboot（手机作 USB host）：
```bash
fastboot flash vendor_boot_b vendor_boot_b-stock.img
```
