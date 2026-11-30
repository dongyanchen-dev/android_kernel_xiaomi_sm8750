# 接手指令：小米平板 8 Pro（piano）麒麟 V10 —— 修复设置面板「声音」页空白

> **✅ 已于 2026-11-30 修复完成。**
> 本文档下方的「卡在哪 / 下一步」判断有误（控件名其实全都对得上）。
> 真实根因与最终配置见 **[`SOUND-PANEL-FIX.md`](SOUND-PANEL-FIX.md)**：
> ① 缺 `alsa-ucm.conf`（UCM 从未加载）；② `module-alsa-card` 传了 `name=` 导致 sink 名非法。
> 下面内容保留作为历史记录。

## 你的任务（一句话）

让**系统自带设置面板 → 声音**页面能正常显示输出/输入设备（现在全是空白 + 音量 0%）。
音频功能本身是好的，只是设置面板读不到设备。

---

## 设备与环境

| 项 | 值 |
|---|---|
| 设备 | 小米平板 8 Pro，代号 **piano**，SoC **SM8750** |
| 系统 | 银河麒麟 V10 (JICAI)，glibc **2.31** |
| 内核 | 7.4.0-rc2-piano9（自编 mainline，已刷入 boot_b） |
| SSH | `kylin@<IP>`，密码 `woaini1234`（IP 每次重启都变，需扫网段） |
| 扫 IP | `seq 1 254 \| xargs -P 14 -I{} sh -c 'nc -z -w1 192.168.8.{} 22 2>/dev/null && echo 192.168.8.{}'`，再 `ssh ... hostname` 找 `kylin-piano` |

---

## 已确认的根因链（不用重新查）

```
设置面板 libaudio.so
  └→ MateMixer
       ├→ ALSA 后端：空
       └→ Pulse 后端：空
            因为 PA 没有 card
            因为 module-alsa-card "Failed to find a working profile"
            因为没有可用的 UCM
```

---

## 已经做完的（全部验证过）

### 1. 补全 alsa-ucm-conf（系统包不完整）

系统 `/usr/share/alsa/ucm2/` **缺 `ucm.conf` 和 `lib/`**。
已下载官方 alsa-ucm-conf 1.2.12 → **`/opt/ucm2`**

### 2. 自编 alsa-lib 1.2.12

系统 `libasound2` 是 **1.2.2**，只支持 UCM `Syntax 2/3`；
本机配置是 `Syntax 4`。openKylin 的也是 1.2.2。
已自编 1.2.12 → **`/opt/alsa`**

### 3. 本机 UCM 配置已就位

原配置在 `/usr/share/alsa/ucm2/Qualcomm/sm8750/Xiaomi-Pad-8-Pro/`
（`HiFi.conf` 3543 字节，社区 bluseliu50 / yzddmr6 写的，质量很高）

已复制并修正到：
```
/opt/ucm2/XiaomiPad8Pro/XiaomiPad8Pro.conf   ← master，File "/XiaomiPad8Pro/HiFi.conf"
/opt/ucm2/XiaomiPad8Pro/HiFi.conf
/opt/ucm2/conf.virt.d/XiaomiPad8Pro.conf
/opt/ucm2/conf.d/sm8750/XiaomiPad8Pro.conf
/opt/ucm2/conf.d/sm8750/Xiaomi-Pad-8-Pro.conf
```

把 `${CardId}` 已替换成字面值 `XiaomiPad8Pro`。

### 4. ✅ UCM 已经能加载了（关键突破）

自写 C 程序已验证：

```c
snd_use_case_mgr_open(&mgr, "hw:0")   → 0 (ok)
snd_use_case_get_list(mgr, "_verbs")  → 2
    verb[0] = HiFi
    verb[1] = HiFi quality Music.
```

**注意**：`alsaucm` 命令行报的 `failed to get list verbs` 是它自己的用法问题，
**不是配置问题，别被它误导**。用 C API 直接测才准。

### 5. libmatemixer 也重编过（`/opt/mm17`），但实测仍看不到 sink —— 不是 libpulse 版本问题

### 6. 音量托盘已重编过并成功（`scripts/build-volume-applet.sh`），
但用户要求**恢复原版**，现已恢复。**不要动它**。

---

## 卡在哪（从这里开始）

PA 的 `module-alsa-card` 仍然失败：

```
E: [pulseaudio] module-alsa-card.c: Failed to find a working profile.
```

同时：`snd_use_case_get_list(mgr, "_devices")` 返回 **-2**（空）。

**判断**：UCM 的 verb 能列出，但该 verb 下没有可用的 device。
最可能是 `HiFi.conf` 里的 `SectionDevice` 和本机 ALSA 实际控件名对不上。

---

## 下一步（精确步骤）

### 步骤 1：设好 verb 再列 device

写个 C 程序（模板见 `/tmp/ucmtest.c`，在平板上）：

```c
snd_use_case_mgr_open(&mgr, "hw:0");
snd_use_case_set(mgr, "_verb", "HiFi");          // 先设 verb
snd_use_case_get_list(mgr, "_devices", &devs);   // 再看能列出什么
```

编译运行环境（**四件套必带**）：

```sh
export LD_LIBRARY_PATH=/opt/alsa/lib
export ALSA_CONFIG_PATH=/usr/share/alsa/alsa.conf
export ALSA_PLUGIN_DIR=/usr/lib/aarch64-linux-gnu/alsa-lib
export ALSA_CONFIG_UCM2=/opt/ucm2

gcc -O2 -o ucmtest ucmtest.c -I/opt/alsa/include -L/opt/alsa/lib -lasound
./ucmtest hw:0
```

### 步骤 2：对照实际控件名

```sh
amixer -c 0 scontrols      # 列出所有控件
```

和 `/opt/ucm2/XiaomiPad8Pro/HiFi.conf` 里 `SectionDevice` / `EnableSequence` /
`cset` 用的名字逐一比对，把不一致的改掉。

**已知参考**（这台机器的实际配置，别搞错）：
- 扬声器：4 声道 TDM，`hw:0,0`，`SECONDARY_TDM_RX_0`
- 板载麦：`hw:0,2`，VA macro，主麦是 **DMIC2**（不是 DMIC0！）
- 需要开启：`VA_AIF1_CAP Mixer DEC0`、`VA DEC0 MUX=VA_DMIC`、
  `MultiMedia3 Mixer VA_CODEC_DMA_TX_0` 两个声道都 on

### 步骤 3：让 PA 用这套 UCM 启动

修改 `/usr/local/bin/piano-pa`（当前是手写 `-L module-alsa-sink`），
在前面加四件套环境变量，并把 `module-alsa-sink` 换成：

```
-L "module-udev-detect"
或
-L "module-alsa-card device_id=0 name=alsa_card.piano"
```

成功后 PA 会创建 **card**，MateMixer 就能看到，设置面板就有内容了。

### 步骤 4：验证

```sh
pactl list short cards           # 应该出现 alsa_card.piano
```

然后打开 设置 → 声音，看输出/输入设备下拉框有没有内容。

---

## 重要警告（别踩）

1. **不要动系统库**。`/usr/lib/aarch64-linux-gnu/libasound.so.2` 和
   `libpulse.so.0` 必须保持原版。所有自编产物放 `/opt`。
   换 libpulse 到 17 会导致 `pactl: 连接失败：协议错误`（已试过，已回滚）。

2. **PA 是自编 17.0**，在 `/opt/pa17`，由 systemd 用户服务 `piano-pa.service` 管理。
   它是刻意跳过 `module-udev-detect` 的（因为当时没有 UCM）。

3. **音量托盘别动**。用户明确要求用原版。

4. **4 声道必须用 4 声道流**（两个功放对只认一个 4ch TDM 流），
   `module-alsa-sink` 当年就是为这个加的。

5. 所有结论和历史尝试都在仓库
   **`github.com/dongyanchen-dev/android_kernel_xiaomi_sm8750`** 的
   `docs/STATUS.md`（私库，需要 GITHUB_TOKEN，环境里已设置）。

---

## 相关文件速查

| 路径 | 说明 |
|---|---|
| `/opt/alsa` | 自编 alsa-lib 1.2.12 |
| `/opt/ucm2` | 官方 ucm-conf 1.2.12 + 本机配置 |
| `/opt/mm17` | 自编 libmatemixer（可能没用，仅供参考） |
| `/opt/pa17` | 自编 PulseAudio 17.0 |
| `/usr/local/bin/piano-pa` | PA 启动脚本（要改的就是它） |
| `/tmp/ucmtest.c` | UCM API 直测程序 |
| `docs/STATUS.md` | 完整历史与根因记录 |

---

## 建议的第一条命令

```sh
# 扫 IP 找到平板
seq 1 254 | xargs -P 14 -I{} sh -c 'nc -z -w1 192.168.8.{} 22 2>/dev/null && echo 192.168.8.{}'
# 然后 ssh 上去，确认 UCM 仍能加载：
sshpass -p 'woaini1234' ssh kylin@<IP> \
  'export LD_LIBRARY_PATH=/opt/alsa/lib ALSA_CONFIG_PATH=/usr/share/alsa/alsa.conf \
   ALSA_PLUGIN_DIR=/usr/lib/aarch64-linux-gnu/alsa-lib ALSA_CONFIG_UCM2=/opt/ucm2; \
   /tmp/ucmtest hw:0'
```

预期输出 `verbs = 2 / HiFi`。看到这个就说明起点是好的，直接进步骤 1。
