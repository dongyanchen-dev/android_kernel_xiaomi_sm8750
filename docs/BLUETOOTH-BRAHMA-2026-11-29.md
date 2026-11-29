# 蓝牙修复：WCN7860 用 BRAHMA 固件（2026-11-29）

## 结论

这块平板的蓝牙芯片是 **WCN7860**，属于 Qualcomm **Brahma 家族**
（安卓侧用 `brhbtfw20.*` / `brhbtnv10.*`）。

mainline 的 `drivers/bluetooth/btqca.c` 把 `QCA_WCN7860` 硬编码成
**Ganges 家族**的 `gngbtfw/gngbtnv`，固件与芯片不匹配，导致：

| 症状 | 表现 |
|---|---|
| 轻度 | 能连上但断断续续、音频破音 |
| 中度 | 配对成功但连接失败（`br-connection-page-timeout`） |
| 重度 | Inquiry 返回 Success 但 **0 个响应**，LE 扫描 `Command Disallowed` |

## 修复

### 1. 内核补丁

`patches/0020-btqca-wcn7860-brahma.patch`：

```c
 case QCA_WCN7860:
+    /* WCN7860 是 Brahma 家族，用 brh* 固件（vendor 也这么用） */
     config.type = ELF_TYPE_PATCH;
     snprintf(config.fwname, sizeof(config.fwname),
-             "qca/gngbtfw%02x.mbn", rom_ver);
+             "qca/brhbtfw%02x.mbn", rom_ver);
     break;
```

以及 NVM：

```c
 case QCA_WCN7860:
     qca_get_nvm_name_by_board(config.fwname, sizeof(config.fwname),
-            "gngbtnv", soc_type, ver, rom_ver, boardid);
+            "brhbtnv", soc_type, ver, rom_ver, boardid);
     break;
```

`CONFIG_BT_HCIUART_QCA=y`（内建），所以要重编 Image 刷 boot_b。

### 2. 固件文件

`/lib/firmware/qca/` 需要：

| 文件 | 来源 | 大小 |
|---|---|---|
| `brhbtfw20.mbn` | 安卓 `/vendor/bt_firmware/image/brhbtfw20.mbn` | 237,216 |
| `brhbtnv20.bin` | 安卓 `/vendor/bt_firmware/image/` 的 NVM | 13,399 |

仓库里放在 `firmware/`，用 `usr/bin/piano-bt-firmware.sh` 部署。

## 验证结果

```
QCA Downloading qca/brhbtfw20.mbn
QCA Downloading qca/brhbtnv20.bin
QCA FW build version: BTFW.BRAHMA.2.0.0-00306-PATCHZ-1.108003.22_DEF
NVM_LABEL:            BTFW.BRAHMA.2.0.0-00306-PATCHZ-1.108003.7.120925.4_DEF
BD Address:           78:55:00:01:5A:AD

扫描: 18 / 0 / 4 个设备（修复前恒为 0）
耳机 A2DP: bluez_sink 正常，paplay 出声
耳机麦克风: 159,960 采样点 / 峰值 2343 / RMS 237
```

## 重刷后如何恢复

```sh
# 1. 打内核补丁（或直接用带补丁的 Image）
cd linux-sm8750-* && git apply /path/to/patches/0020-btqca-wcn7860-brahma.patch

# 2. 重编 Image 并刷 boot_b
make LLVM=1 -j$(nproc) Image
python3 _repo/pack-boot-internal-dtb.py
sudo dd if=boot-builtin-dtb.img of=/dev/disk/by-partlabel/boot_b bs=1M

# 3. 部署固件
sudo ./usr/bin/piano-bt-firmware.sh

# 4. 重启
```

## 重要教训

- **不要在没搞清持久化行为前反复换固件组合**。NVM 会写进芯片的持久区，
  换成不匹配的族系后，光回滚文件不一定能恢复。
- 安卓侧固件正常 = 硬件没问题，是 Linux 驱动映射错了族系。
- 判断固件是否真的生效：`dmesg | grep "QCA FW build"`，
  **固件版本和 NVM_LABEL 两行都要看**，只匹配一半不算成功。

## 安卓侧相关文件的存放位置（备查）

```
/vendor/bt_firmware/image/brhbtfw20.mbn     237,216   固件（Linux 用这个）
/vendor/bt_firmware/image/brhbtfw20.tlv     224,076   Android BT 栈用的 TLV 格式
/vendor/bt_firmware/image/brhbtnv10.b02..   ~11.6K × 37   NVM 分片
/vendor/etc/audio/sku_sun/mixer_paths_sun_mtp.xml  音频路由（麦克风配置）
/odm/lib64/camera/com.qti.tuned.*.bin              相机调校（私有格式）
```
