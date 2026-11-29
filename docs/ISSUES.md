# 问题清单（piano / SM8750P 跑银河麒麟 V10 GFB）

按"能不能自己修"分成四类。每条都写清**现象 / 根因 / 证据 / 状态 / 建议**，接手的人照着查即可。

状态标记：✅ 已解决（在仓库里）｜⚠️ 部分解决｜❌ 未解决

---

## 📌 2026-11-29 实机状态更新

真机（`7.4.0-rc2-piano9`，clang 18.1.8 本地编译，Image 38 MB）实测结果：

| 项 | 状态 | 说明 |
|---|---|---|
| **CPU 显示 Unknown** | ✅ **已修复** | `cpuinfo.c` 的 `Hardware` 行生效，`/proc/cpuinfo` 输出 `Xiaomi Pad 8 Pro (SM8750)` |
| **蓝牙不能用** | ✅ **已修复** | ①固件必须放 `/lib/firmware/qca/`（本机 `/lib/firmware` 和 `/usr/lib/firmware` 是**两个目录**，不是符号链接）②`BT_HCIUART_QCA=y` 补丁。实测 `hci0 UP RUNNING`、8 秒扫到 58 条记录 |
| **背光挂起后变 0** | ✅ 代码已修 | `ktz8866.c` 加 `.resume` 回调（先 `power_up` 再写亮度）。挂起测试未做 |
| **swr2 被禁用** | ✅ **已修复** | 通过 `vendor_boot` 的 DTB 改 `status=okay`，`qcom-soundwire` 成功绑定；DMIC 引脚已复用 |
| **麦克风 EIO** | ❌ **仍未解决** | 见下面 A5 的更新 |
| **DTB 交付通道** | ✅ **已解决** | **DTB 在 `vendor_boot`**，不在 boot/dtbo/内建。详见 [DTB-DELIVERY.md](DTB-DELIVERY.md) |

**两个反直觉的坑（都已实测）**：

- `max-speed` **不能**从 3.2 Mbaud 改成 1 Mbaud —— 固件 NVM 里写死 3.2M，改了在固件下载阶段就超时（`QCA Failed to send TLV segment (-110)`）。蓝牙"每 28 分钟断一次"**不是波特率问题**。
- `qcom,dout-ports` **不能**从 0 改成 1 —— 改了 `qcom-soundwire` probe 直接失败（`-75`）。保持 0，那条 `mismatch with controller (1)` 日志无害。

### A5 麦克风 EIO —— 2026-11-29 排查到什么程度

已经确认**都正常**的部分：

```
✅ swr2 驱动绑定 qcom-soundwire（改 vendor_boot DTB 之前是 disabled）
✅ DMIC 引脚复用：dmic1~dmic4 的 clk/data 全部指向 7660000.codec
   （/sys/kernel/debug/pinctrl/7760000.pinctrl/pinmux-pins）
✅ 三个驱动全部 probe：tx_macro / va_macro / qcom-soundwire
✅ ALSA 控件：VA DEC0 MUX=VA_DMIC，VA DMIC MUX0=DMIC0，MultiMedia3 Mixer=on
✅ 声卡与 PCM：card0 = XiaomiPad8Pro，00-02 = MultiMedia3 Capture
✅ DTB 里 va-dai-link 完整：cpu=<phandle 0x6e>，codec=<va_macro 0>，platform=<q6apm 0x1cc>
```

仍然失败：

```
arecord -D hw:0,2 -f S16_LE -r 48000 -c 2 -d 2 /tmp/m.wav
→ pcm_read:2153: 读取错误：输入/输出错误 (EIO)
→ 录音文件只有 44 字节（WAV 头）
→ **内核零日志**（说明失败在 ADSP 固件内部，不在内核驱动）
```

`dmesg` 里唯一相关的一条：

```
va_macro 7660000.codec: supply vdd-micb not found, using dummy regulator
```

但这条**不是致命**的：驱动用的是 `SND_SOC_DAPM_REGULATOR_SUPPLY("vdd-micb", 0, 0)`，
绑到 dummy regulator 只是空操作，DAPM 不会因此失败。

**下一步建议的排查顺序**：

1. **对比 Android 的 ADSP 拓扑**。Android 侧 `/vendor/etc/` 或 ADSP 固件目录里应该有
   AudioReach 的 `.json`/`.bin` 拓扑，确认 VA capture 用哪个 port / module id。
2. **核对 `q6apm` 的 LPASS dai 索引**。现在 `va-dai-link` 的 cpu dai 是 `<0x6e>`
   （VA_CODEC_DMA_TX_0）。查 `drivers/soundwire/qcom.c` 和
   `sound/soc/qcom/q6apm-lpass-dais.c` 里 port id 的定义，确认 0x6e 与这颗 ADSP 固件
   的端口表对得上。
3. **补真实的 `vdd-micb` 稳压器**。本机可用的 1.8 V LDO 有：
   `vreg_l6b_1p8` / `vreg_l10b_1p8` / `vreg_l11b_1p8` / `vreg_l15b_1p8` / `vreg_l3f_1p8`。
   主线上其它板子（x1-dell-thena、x1e80100-honor 等）用的是 `vreg_l1b_1p8` ——
   **本机没有 l1b**，所以需要确认到底哪一路供 MICBIAS（**不要瞎试，可能给别的器件上电**）。
4. **开 ADSP 侧日志**。内核 `dynamic_debug` 目录不存在（`/sys/kernel/debug/dynamic_debug`
   未挂载），先 `mount -t debugfs none /sys/kernel/debug` 再试 `module q6apm +p`。

---

## A. 内核 / 硬件

### A1 ✅ 开机约 31 秒后黑屏（系统其实还活着）

- **现象**：能进系统、SSH 能连，但屏幕在 31 秒左右熄灭；`dmesg` 无 panic。
- **根因**：`CONFIG_QRTR=m` 但编译产物里没有 `qrtr.ko`。`qmi_handle_init()` 要
  `sock_create_kern(AF_QIPCRTR)`，协议族不存在 → `qcom_q6v5_pas` 永久 `-EPROBE_DEFER`
  → ADSP/CDSP 起不来 → `pmic_glink` 绑不上 → PMIC 的 `pen-boost` 电源轨没注册
  → 面板节点的 supply 解析失败 → regulator core 在 ~31 s 关掉 VSP/VSN。
- **证据**：`/sys/kernel/debug/devices_deferred` 里 `q6v5_pas`；`modules.dep` 查不到 `qrtr.ko`。
- **修复**：`kernel/configs/kylin.config` 里 `QRTR` / `QRTR_SMD` / `QCOM_Q6V5_PAS` /
  `QCOM_SYSMON` / `RPMSG_QCOM_GLINK_SMEM` / `QCOM_Q6V5_ADSP` 全部 `=y`。
  **注意**：`QCOM_Q6V5_PAS` 的每个依赖都必须是 `=y`，否则 tristate 无法内建。

### A2 ✅ `hciconfig hci0 up` 报 `Operation not supported (95)`

四层坑，缺一不可：

| # | 根因 | 修复 |
|---|---|---|
| 1 | `BT_HCIUART_QCA` 是 **bool**，却 `depends on BT_HCIUART`（tristate）。`BT_HCIUART=m` 时 bool 被压成 `n` | `0010`：删掉那条 tristate 依赖，只留 `BT_HCIUART_SERDEV`（它自己已 `depends on SERIAL_DEV_BUS && BT_HCIUART`） |
| 2 | 只改 `.config` 不重建 `include/config/auto.conf`，Makefile 里 `$(CONFIG_BT_HCIUART_QCA)` 展开为空 → `hci_qca.o` 根本不编译 | `make syncconfig`，并**全量重编** |
| 3 | `hci_ldisc.o` 是旧产物，里面 `qca_init()` 被 `#ifdef` 包着 → `hci_uart.ko` 里没有 QCA 协议 | 同上，必须重编 `hci_ldisc/serdev/qca` |
| 4 | `btqca.c` 设 `HCI_QUIRK_USE_BDADDR_PROPERTY`，但本板 DT 没有 `local-bd-address` → `hci_core` 判定地址无效 → 设备标 `HCI_UNCONFIGURED` → 拒绝 `up` | `0011`：删掉那两行 |

- **额外**：`CONFIG_BT_HCIUART` 必须是 **`=m`**。`=y` 时驱动在开机 0.5 秒就 probe，
  那时 rootfs 还没挂载，读不到 `/lib/firmware/qca/gngbtfw20.mbn`。
- **额外**：`/dev/ttyMSM0` 是 `qcom,geni-debug-uart`（调试串口），**不是蓝牙口**。
  真正的蓝牙走 serdev 自动绑定（`/sys/bus/serial/devices/serial0-0`），**不需要 btattach**。

### A3 ⚠️ 蓝牙每 ~28 分钟断一次

- **现象**：`dmesg` 周期性出现 `Bluetooth: hci0: Frame reassembly failed (-84)`，
  随后 `QCA setup on UART is completed`（重新下载固件），期间 ~1.3 秒不可用。
  实测 3 小时 15 分内出现 7 次。
- **根因**：`serial@898000` 的 UART 跑在 **3.2 Mbaud**（DT `max-speed = <3200000>`）。
  这是该芯片的最高档，时钟容错极低，累积误差导致 H4 帧解析出错 → `-84 (EILSEQ)`。
- **修复**：`0013` 把 `max-speed` 降到 `1000000`。
  **但 `hci_qca.c::qca_get_baudrate_value()` 里没有 `case 1500000`**，会 fallback 到 115200
  （A2DP 不够），所以只能用 1000000。
- **状态**：补丁在，**但 DTB 交付问题（A5）导致真机上仍跑 3.2 M**。

### A4 ❌ 麦克风 `arecord` 返回 EIO

- **现象**：`arecord -D hw:0,2 -f S16_LE -r 48000 -c 2 -d 2` → `pcm_read: 输入/输出错误`。
  1 声道 / 4 声道报"频道计数不可用"，只有 2 声道能设参数但读就 EIO。
- **根因（三层）**：
  1. 上游 `sm8750.dtsi` 里 `swr2: soundwire@7630000` 默认 **`status = "disabled"`**。
  2. `va_macro` probe 时 `supply vdd-micb not found, using dummy regulator`
     —— 麦克风偏置（MICBIAS）实际没上电。
  3. VA macro 节点缺 DMIC 的 `pinctrl-0`（原厂 DTB 里有 4 组 `cdc_dmicXX_data_active`）。
  → ADSP 枚举不到 DMIC → `MultiMedia3` 的 capture graph 建不起来 → 读 PCM 报 EIO。
- **已排除**：`amixer` 层面怎么调都没用。`VA DEC0 MUX=VA_DMIC`、`VA DMIC MUX0=DMIC0`、
  `MultiMedia3 Mixer=on` 全设对仍 EIO —— 因为缺的是 ADSP 图，不是寄存器路由。
- **建议**：补 `vdd-micb-supply`（参考上游 `glymur-crd.dtsi`：`<&vreg_l1b_e0_1p8>`）
  + DMIC `pinctrl-0` + `qcom,dmic-sample-rate`。
  **注意**：原厂 5.4 用的是 `va_swr_master`（嵌在 va-macro 里），7.4 改成独立 `swr2` 控制器，
  两者不能照抄。本板没有外挂 wcd939x codec（模块列表里没有），所以 `swr2` 是否必须启用**待验证**。

### A5 ❌ DTB 无法交付给内核（最关键的结构性问题）

**ARM64 不支持内建 DTB。** `CONFIG_BUILTIN_DTB` 只在 riscv/mips/loongson 存在；
`drivers/of/Kconfig` 里的 `GENERIC_BUILTIN_DTB` 无 prompt、arm64 不 select。`olddefconfig` 会清掉它。

**这台机器的 DTB 来自 ABL 固件内置：**

| 位置 | `dtb_size` |
|---|---|
| `boot_a`（原厂 Android） | **0** |
| `vendor_boot_b` | **0** |
| `dtbo_b` | 只有 1 个 **64 字节**的空 entry |

**三次实测（都导致开不了机，已回滚）：**

| 尝试 | 结果 |
|---|---|
| 145 KB DTB 塞进 `boot.img` 的 `dtb_size`（`0x6f4`）/ `dtb_addr`（`0x6f8`） | 白屏 |
| 145 KB 完整 DTB 塞进 `dtbo_b` | 开不了机（与内置 DTB 冲突） |
| 317 字节 overlay 塞进 `dtbo_b` | 开不了机 |

**影响**：`0013`（波特率、`swr2`）和麦克风修复都卡在这里。
**建议**：先逆向 ABL 的 dtbo 合并逻辑（可能需要 base+overlay 分离、特定 `dtb_id`、或校验签名）。

### A6 ⚠️ 设置里 CPU 显示 `Unknown`

- **根因**：`ukui-control-center::getCpuInfo()` 只认 `model name`（x86）和 `Hardware`（老 ARM32），
  ARM64 内核两者都不输出。
- **修复**：`0012` 在 `arch/arm64/kernel/cpuinfo.c::c_show()` 里输出
  `Hardware\t: Xiaomi Pad 8 Pro (SM8750)`。
- **状态**：补丁在，**未在真机验证**。

### A7 ✅ GPU 合成 CPU 600%（Mesa 认不出 Adreno 830）

- **根因**：`MSM_PARAM_CHIP_ID` 把 GPU speedbin 或进高 32 位（本机读 0xe8），
  用户态看到 `0xe844050001`，不在 Mesa 设备表里 → KWin 退回 llvmpipe。
- **修复**：workflow 的 "Patch the GPU chip id" 步骤删掉那行移位。
- **另**：`kernel/patches/0001/0002` 修 hw_fence 延迟与 reclaim 阻塞。

### A8 ⚠️ 当前真机运行的 Image 其实没带这些改动

- **证据**（真机 `zcat /proc/config.gz`）：

```
# CONFIG_BT_HCIUART_QCA is not set     ← 补丁没编进去
/proc/device-tree/.../max-speed = 3200000   ← DTS 改动没生效
/proc/device-tree/.../status = disabled     ← swr2 仍关闭
grep -c '^Hardware' /proc/cpuinfo = 0       ← 0012 没编进去
```

- **蓝牙为什么现在能用**：单独重编了 `drivers/bluetooth`（`hci_uart.ko` 60K→168K，含 QCA 协议），
  `insmod` 到运行中的内核里。所以 `/lib/modules/7.4.0-rc2-piano9/.../hci_uart.ko` 是打过补丁的，
  但 Image 不是。
- **结论**：要真正固化，必须用本仓库的配置**整编一次**并刷入。

---

## B. 用户态（麒麟 GFB on piano）

### B1 ✅ `ukui-kwin` 段错误，桌面起不来

- **崩溃栈**：`QString::toInt()` ← `KWin::X11StandalonePlatform::adaptUdevVga()` ← `compositingPossible()`
- **根因**：`adaptUdevVga()` 是 GFB 国防版为**景嘉微/兆芯** GPU 写的适配（内部 `lspci | grep -i VGA`），
  在 Adreno 上找不到 VGA → 空字符串 → `QString::toInt()` 解引用野指针。
- **修复**：patch 二进制 `KWinX11Platform.so`，`0x2b538` 处 `stp x29,x30,[sp,#-320]!` → `ret`（`d65f03c0`）。
- **另**：UKUI 读 **`ukui-kwinrc`**（不是 `kwinrc`），需要 `[Compositing] Enabled=true / Backend=OpenGL`。

### B2 ✅ 面板/侧边栏宽度 0、窗口不可见

- **根因**：`XDG_SESSION_TYPE=tty` 时 `InitializeHomeScreenGeometry()` 的 wayland/x11 两个分支都不进，
  `m_nScreenWidth/Height` 保持未初始化值 0/1 → 窗口高度 `1-46 = -45`。
- **修复**：所有启动脚本 `export XDG_SESSION_TYPE=x11`。
  **手动重启任何 UKUI 组件时也必须带这个变量**，否则复发。

### B3 ✅ 托盘程序（`kylin-nm` 等）带 Mesa 26 必段错误

- **根因**（最隐蔽的一个）：`kylin-nm` 带 **file capability `cap_net_raw+ep`** → 内核置 `AT_SECURE=1`
  → **`LD_LIBRARY_PATH` / `LD_PRELOAD` / `LD_DEBUG` 全部被静默忽略** → 加载系统 Mesa 20 的
  `libGLX_mesa` → SIGSEGV。
- **排查技巧**：`LD_DEBUG=libs` **完全没有输出** = `AT_SECURE` 生效的铁证。
- **修复**：`setcap -r /usr/bin/kylin-nm`；之后所有托盘都能走 `libgallium-26`（GPU）。

### B4 ✅ 音量托盘崩溃（`ukui-volume-control-applet-qt`）

- **根因**：`ukmedia_main_widget.cpp:565`
  `char *p = QString(...).toLatin1().data();` —— `QString().toLatin1()` 返回临时 `QByteArray`，
  `.data()` 拿到内部指针，语句结束即销毁 → 悬空指针 → `strcat()` 写野指针。
- **触发条件**：dconf 里有 `[keybindings/custom*]` 记录。
- **修复**：`dconf reset -f /org/ukui/sound/keybindings/`。

### B5 ✅ 两个音量图标

- **根因**：`pasystray`（临时替代品）还在 `/etc/xdg/autostart/` 自启。
- **修复**：禁用其 autostart + 杀进程。

### B6 ✅ 输入法（fcitx）不自启 / 切一下就崩

- **不自启**：`/etc/xdg/autostart/fcitx.desktop` 存在，但 `ukui-session` 的 autostart 引擎跳过它。
- **崩**：`crash.log` 里 `fcitx: BadWindow (invalid Window parameter)` —— 面板重启导致托盘窗口失效。
- **修复**：写进 `/etc/X11/Xsession.d/` 兜底 + 看护循环；`fcitx-classic-ui.config` 里 `UseTray=False`。

### B7 ❌ 弹窗位置错乱（音量/电池/蓝牙/网络/U盘 全部偏到屏幕中间偏左上）

- **根因（已精确定位）**：`ukui-panel` 的 D-Bus 接口 `GetPrimaryScreenGeometry`
  （`org.ukui.panel` / object `/panel/position`）返回 **逻辑尺寸**：

```
返回: [0, 0, 1600, 1022, 0]
应为: [0, 0, 3200, 2044, 0]
```

- **验证**：消费者算 `x = 0 + 1600 - 420 - 8 = 1172`，实际窗口 `1177`；`y = 1022 - 476 - 8 = 538`，实际 `542`。完全吻合。
- **影响面**：`ukui-volume-control-applet-qt`、`ukui-power-manager-tray`、`ukui-bluetooth`、
  `kylin-nm`、`ukui-flash-disk` 全部受影响。
- **已试无效**：
  - `LD_PRELOAD` hook `QDesktopWidget::screenGeometry(int)` → 被调用 4 次但 D-Bus 仍返回 1600
  - hook `screenGeometry(QWidget*)` → 完全没被调用
  - hook `UKuiPanelInformation::setPanelInformation` → 没被调用（被内联）
  - `QT_SCALE_FACTOR=2` → 双重缩放（弹窗变 4 倍）
- **技术要点**：hook 返回 `QRect`（16 字节）时 **用 `x0`/`x1` 返回，不是 `x8` sret**；搞错会段错误。
- **建议**：反汇编找写 `this+24/28` 的初始化代码，或 patch `UKuiPanelInformation::GetPrimaryScreenGeometry` 的读取处 ×2。

### B8 ❌ 设置面板「声音」页的设备下拉空白

- **根因**：`libaudio.so` 读 `pa_card` 对象，但 4 声道必须用 `module-alsa-sink`（`module-alsa-card`
  在 sm8750 上 probe 全部失败），而 `module-alsa-sink` 不创建 card。
- **已试**：`module-alsa-card` + 自定义 profile / `device-strings=hw:%f,0` / default profile → 全部
  `Failed to find a working profile`。ALSA 控件本身正常（34 个）。
- **已试（部分成功）**：自写 `libfakecard.so`（LD_PRELOAD）伪造 `pa_card_info`，pactl 能看到 card 和
  `analog-output: 扬声器`，但设置面板仍空 —— **`libpulse 13.99` 解析 PA 16.1 结构体错位**，
  音量显示成 `5300%`/`635200%`。升级 libpulse 到 16 才算治本。
- **建议**：要么整体升 libpulse 16，要么放弃这个页面（用 `pavucontrol` 或托盘）。

### B9 ✅ 4 声道必须有自编 PulseAudio 16.1

- **根因**：GFB 自带 PA 13.99.1 报 `alsa-sink.c: Failed to find any supported sample formats`。
- **修复**：源码编 PA 16.1，关键参数 **`tsched=0 mmap=0`**，
  `channels=4 channel_map=front-left,rear-left,front-right,rear-right`。
  真机实测槽位：`0=左上 1=左下 2=右上 3=右下`。
- **注意**：`module-udev-detect` 会因为找不到 sm8750 的 UCM 而失败并把设备搞脏，
  必须 **`-n` 跳过 udev**，手动 `module-alsa-sink`。

### B10 ⚠️ 并发热点（STA + AP）

- **硬件支持**：`iw phy` 报 `#{ managed } <= 1, #{ AP } <= 16, #channels <= 1, STA/AP BI must match`。
- **关键约束**：**`#channels <= 1`** → AP 必须和 STA 同信道，否则 `EBUSY` / `Could not configure driver mode`。
- **三个额外坑**：
  1. 新接口继承主接口 MAC → `Name not unique on network` → 先 `ip link set <ap> address ...` 再 up
  2. `iw 5.4` 语法：用 `type __ap`，不是 `type ap`
  3. NM 会接管把接口重置成 managed → `nmcli device set <if> managed no`
- **状态**：脚本可用（`piano-hotspot`），UI 的热点按钮走 libnm D-Bus，`nmcli` wrapper 拦不住。

### B11 ✅ 桌面黑屏（kwin 没起来）

- **根因**：`96-piano-wm` 里 `sleep 2 && pgrep` 检查太早（那时 kwin 还活），之后 kwin 崩了就没人拉起。
- **修复**：改成看护循环（每 8 秒检查）。

### B12 ✅ 壁纸黑

- **根因**：`peony-qt-desktop` 不带 `-w` 只接管 D-Bus，不建桌面窗口。
- **修复**：`peony-qt-desktop -w -d`。

### B13 ✅ 两个失败的系统单元

- `haveged.service`：`Couldn't initialize HAVEGE rng 9`（arm64 上已知问题）→ mask（内核自带熵源）。
- `kylin-source-update-timer.service`：`/usr/bin/kylin-update-timer: No such file or directory` → mask。

### B14 ✅ 没有交换分区

- 真机 10 GiB 内存、swap 0 B。`zram.ko` 存在但没启用。
- 已手动启用 `/dev/zram0`（zstd，2 GiB）。开机自启需写一个 service（`zram-generator` 未安装）。

### B15 ✅ Clash TUN 缺失设备节点

- `/dev/net/tun` 不存在（内核有 `tun`）→ `mknod /dev/net/tun c 10 200` + udev 规则。

### B16 ✅ 触摸 Y 轴反向

- 需要 `CalibrationMatrix "1 0 0 0 -1 1 0 0 1"`（`/etc/X11/xorg.conf.d/30-piano-touch.conf`）。

---

## C. 构建 / 工具链

| # | 问题 | 说明 |
|---|---|---|
| C1 | **`gcc-10` 编出的 `Image` 51 MB 且无法启动** | 内核 7.4 要求 GCC 11+ / LLVM 17。系统自带 clang 10 / gcc 9.3 直接报错。必须 LLVM 17 |
| C2 | **ARM64 无内建 DTB** | 见 A5 |
| C3 | **bool 配置写成 `=m` 无效** | `BT_HCIUART_SERDEV`、`BT_HCIUART_QCA` 都是 bool；`olddefconfig` 会纠正但 `merge_config` 会先报未知 |
| C4 | **`auto.conf` 不同步** | 只改 Kconfig 不 `make syncconfig`，新对象根本不编 |
| C5 | **GitHub Actions 额度耗尽** | 转为设备本地编译。增量 ~20 秒，全量 ~40 分钟（8 核） |
| C6 | **`linux-sm8750-piano` 仓库已 301 重定向** | 合并进 `yzddmr6/linux-sm8750`；piano 补丁在 `piano/*` 分支 |
| C7 | **`kernel/configs/piano.config` 从来没被读过** | 真正的配置内联在 `kernel.yml` 的 heredoc 里；本仓库已抽成 `kernel/configs/kylin.config` 并由 workflow 直接 `cp` |
| C8 | **手搓 AVB footer 的注意点** | boot.img header v4；kernel 从 **offset 4096** 开始；末尾 512 字节 `vbmeta`（`algo=0`）；最末 64 字节 `AVBf`；footer 里 `orig_image_size` / `vbmeta_offset` 必须按新布局重算 |
| C9 | **`boot.img` 必须 header v4** | v2 会被 ABL 拒绝（直接进 fastboot）；v4 不允许带 ramdisk |
| C10 | **刷错 boot 会回退 A 槽** | 备份 `boot_b`，用 `dd` 恢复；`bootctl` 在本机不可用（`Error getting bootctrl v1.0 module`） |

---

## D. 需要别人接手时优先确认的事

1. **A5（DTB 交付）** 是总闸：麦克风、蓝牙波特率、`swr2` 全卡在这。先解决它，其余才有意义。
2. **A8**：确认要刷的 Image 里到底有没有补丁 —— 用 `/proc/config.gz` 和 `/proc/device-tree` 验证，不要看源码。
3. **B7**：弹窗位置是所有 UKUI 弹窗的共性问题，一处修好全解决（改 `ukui-panel`）。
4. **B8**：声音设置页要么升 libpulse，要么放弃页面。
5. 刷机前一定备份 `boot_b`（已知能启动的 md5 见 README）。
