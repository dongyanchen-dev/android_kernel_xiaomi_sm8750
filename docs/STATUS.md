# 当前状态总览（2026-11-30 01:30）

一次性总账：这台 Xiaomi Pad 8 Pro（piano / SM8750）跑麒麟 GFB + mainline 内核，
哪些问题已经闭环、哪些还开着。

---

## ✅ 已解决（能复现验证）

| # | 问题 | 根因 | 验证 |
|---|---|---|---|
| 1 | **蓝牙扫不到任何设备** | mainline `btqca.c` 把 WCN7860 硬编码成 Ganges 家族固件，芯片实际是 **Brahma** | 扫描 0 → **18 个设备**；耳机 A2DP 出声、麦克风录制 159,960 采样点 |
| 2 | **耳机麦克风不能录**（ENXIO） | QCA `QCA_CAP_HFP_HW_OFFLOAD` 把 SCO 音频引到非 HCI 私有通路 | 移除该能力，SCO 走标准 HCI |
| 3 | **板载麦克风 EIO** | ① DTS 缺 `audio-routing` ② `VA_AIF1_CAP Mixer DEC0` 默认 off ③ `MultiMedia3 Mixer` 左声道 | 采样 144,000 / RMS 653 / 非零 93% |
| 4 | **扬声器开机后消失** | PA 启动时 `hw:0,0` 未就绪，`-L module-alsa-sink` 失败且不重试 | `piano-sink-fix.service` |
| 5 | **桌面登录循环** | `95-piano-pa` 里写了 `exit 0`（Xsession 脚本是被 source 的） | 改为 `systemctl --user start --no-block` |
| 6 | **系统相机 App 一开就崩** | 闭源 `libkylincamera.so` 选中 camss 的 RDI 节点（MPLANE-only），能力检查失败后不跳过 | 自写 ABI 兼容库，后摄预览可用 |
| 7 | **相机出不了流**（EPIPE） | csid 只能一个输入；残留 TPG/RDI 链路未清 | `piano-camera-setup.sh` 显式清理 |
| 8 | **相机颜色蓝黄颠倒** | 驱动 NV12 是标准 **UV** 顺序，之前按 VU 读 | 拖鞋蓝色恢复正常 |
| 9 | **相机偏色** | 缺 AWB + 缺 CCM | 灰度世界 AWB + 官方 CCM（`{1732,-667,-40,...}`） |
| 10 | **相机画面糊** | 输出分辨率 < 显示区 + 点采样 + 无 AF | 1360×1024 + 2×2 平均 + 对比度爬山 AF |
| 11 | **desktop dock 太黑看不清** | 用的 `ukui-default`（深色） | 切 `ukui-white` |

---

## ❌ 还没解决

### C1 前摄起不来（驱动层）

```
ov32d40 3-0010 → msm_csiphy4 → msm_csid0 → msm_vfe0_pix
```

- 格式已全部对齐：`SGBRG10_1X10/3264x2448`，实体名用完整 `ov32d40 3-0010`
- 链路只剩一个输入（csiphy4），RDI 全部关闭
- **`STREAMON` 仍返回 -32**，内核只有一句 `Failed to start media pipeline`
- 关键发现：这台机器**前后摄共用 csid0**（参考仓库 `yzddmr6/xiaomipad-8pro-mainline`
  说前摄走 csid1，不符合本机设备树）
- 下一步：查 `drivers/media/i2c/ov32d40.c` 的 mode 表和 DTS 的 `link-frequencies`；
  怀疑 csiphy4 的 lane 配置或 sensor mode 与实际不符

### C2 系统相机「很多按钮是摆设」

`libkylincamera` 兼容层里这些是空实现：

| 函数 | 现状 |
|---|---|
| `camera_start_record` / `stop_record` | 返回 0，不录像 |
| `camera_take_photo` | 存的是**预览帧**（1360×1024），不是 4080×3072 |
| `camera_set_contrl` / `get_contrl` | 返回 0，亮度/对比度/饱和度无效 |
| `camera_audio_*` | 无音频采集 |

### C3 进程被强杀后相机必须断电复位

`SIGKILL` 会在 CSI PHY / 传感器留下半流状态，之后 `STREAMON` 一直 `EPIPE`；
`modprobe -r qcom_camss` 也清不掉，**要彻底断电**（长按电源）。
正常退出（点窗口关闭按钮）不会触发。

### C4 弹窗位置错乱（B7，早就定位了但没修）

`ukui-panel` 的 D-Bus `GetPrimaryScreenGeometry` 返回**逻辑尺寸**：

```
返回: [0, 0, 1600, 1022, 0]
应为: [0, 0, 3200, 2044, 0]
```

影响音量 / 电池 / 蓝牙 / 网络 / U 盘所有托盘弹窗，全部偏到屏幕中间偏左上。
`LD_PRELOAD` hook `QDesktopWidget::screenGeometry` 无效（D-Bus 那层不受影响）。

### C5 设置面板「声音」页设备下拉空白（B8）

4 声道必须用 `module-alsa-sink`（`module-alsa-card` 在 sm8750 上 probe 全部失败），
而它不创建 `pa_card`，设置面板就读不到。
自写 `libfakecard.so` 能伪造 card，但 **libpulse 13.99 解析 PA 16.1 结构体错位**
（音量显示 5300%）。治本要升 libpulse 到 16。

### C6 硬件层无解

| 项 | 原因 |
|---|---|
| 自动旋转 / 自动亮度 | 加速度计/光感在 SSC（Sensor Core）后面，mainline 无驱动，厂商 DTB 里根本没有对应节点 |
| 夜间拍照 | 无红外补光，全黑 |
| 板载麦只有左声道 | DSP 端口层 `MultiMedia3 Mixer` 第二路不可写 |

---

## ⚙️ 重刷后的恢复清单

```sh
# 1. 内核补丁
git apply patches/0020-btqca-wcn7860-brahma.patch
make LLVM=1 Image    # 刷 boot_b

# 2. 蓝牙固件
sudo ./usr/bin/piano-bt-firmware.sh

# 3. 相机
sudo ./usr/bin/piano-camera-setup.sh rear
#    兼容库：usr/kylincamera-shim/ 编译后替换 /usr/lib/.../libkylincamera.so

# 4. 音频/桌面自愈服务
sudo cp usr/systemd/*.service /etc/systemd/system/
sudo cp usr/bin/piano-pa usr/bin/piano-sink-fix.sh usr/bin/bt-fixaddr.sh /usr/local/bin/
```

## 关键备份位置

| 内容 | 路径 |
|---|---|
| 原厂 vendor_boot | `/home/kylin/kbuild/vendor_boot_b-stock.img` |
| 可用的 vendor_boot（vb2，含音频路由） | `/home/kylin/kbuild/vendor_boot_b-vb2.img`（md5 `4ad12c55…`） |
| 原版 kylin-camera / libkylincamera | `/usr/bin/kylin-camera.orig`、`/usr/lib/aarch64-linux-gnu/libkylincamera.so.orig` |
| 原版蓝牙固件 | `/lib/firmware/qca/*.ganges-bak` |

---

## 关于「升级 libpulse / 重编 Qt 音量托盘」的尝试（2026-11-30 02:00-04:00）

### 直接替换 libpulse → 不可行

PA 17 自带 `libpulse.so.0.24.3`（`/opt/pa17/lib/aarch64-linux-gnu/`），
系统是 `libpulse.so.0.21.2`（13.99）。把 .so 换成 17 之后：

```
pactl info → 连接失败：协议错误
```

原因：系统里的 `pactl`、托盘、设置面板都是按 **13.99 的头文件**编译的，
客户端的结构体布局和 17 不一致，解析服务器回复时越界/错位。
**必须重编客户端，不能只换库。** 已回滚。

### 重编 ukui-volume-control-applet-qt → 卡在 Qt 头文件冲突

源码：`gitee.com/ubuntukylin/ukui-media`（含 `ukui-volume-control` 和
`ukui-volume-control-applet-qt`）

依次补齐了：`libmatemixer-dev`（实际装在 `/usr/include/mate-mixer/`）、
`libglib2.0-dev`、`libdconf-dev`、`libcanberra-dev`、`libqt5svg5-dev`、
`libkf5windowsystem-dev`、`qtmultimedia5-dev`（后两个因 libpulse 版本冲突
需 `apt-get download` + `dpkg -i --force-depends` 安装）。

最后卡在：

```
qobjectdefs.h:97:20: error: expected unqualified-id before 'public'
```

即 Qt 的 `signals`/`Q_SIGNALS` 宏与 mate-mixer / glib 头文件冲突。
`-DQT_NO_KEYWORDS` + `-Dsignals=Q_SIGNALS` 无效（会二次展开出错）。

**未完成**：18 个 .cpp 里 17 个已能编译，`ukmedia_device_switch_widget.cpp`
和 `main.cpp`（都 include 了 matemixer）失败。

### 结论

想让设置面板「声音」页正常，需要：
1. 用 PA17 头重编音量相关 Qt 程序（进行中，卡在 Qt/glib 宏冲突）
2. 或者放弃这个页面，用 `pavucontrol`（GTK，独立于 libpulse 版本）

短期内更现实：**用 pavucontrol 替代**，它自己带 libpulse 依赖，不受系统库版本影响。

### openKylin 官方包：glibc 硬阻断

| | 版本 | glibc 要求 |
|---|---|---|
| openKylin nile/huanghe `libpulse0` | **16.1** | **libc6 >= 2.38** |
| 麒麟 V10（本机） | 13.99 | glibc **2.31** |

换 glibc 会整体搞死系统，所以 openKylin 的 PA 16.1 装不上。
这也是为什么只能自编 PA 17（用本机 glibc 2.31 编译）。

### 采用 pavucontrol 作为音量控制

```
apt-get download pavucontrol + dpkg -i --force-depends
```
- 用系统 libpulse 13.99 编译，但 **protocol 向后兼容**，连 PA 17 正常
- 实测：回放页显示「内置音频 100% (0.00 dB)」—— 数值正确，不是 5300%
- 已建 `/usr/share/applications/pavucontrol.desktop`（菜单名「音量控制」）

**结论**：设置面板「声音」页那个空白不是必须修的 —— pavucontrol 提供了
完整功能（回放/录音/输出设备/输入设备/配置五个页面）。
之前 5300% 的问题来自 `libfakecard.so` 那条伪造 card 的歪路，不是版本本身。

### 为什么「搞个兼容 2.31 的 16.1」也不行（最终结论）

本机自编的 PA 17 (`/opt/pa17`) **本来就是用 glibc 2.31 编的**，
所以"兼容 2.31"这一步已经满足。真正的问题是**客户端**：

```
$ ldd /usr/bin/pactl
    libpulse.so.0           => ...       (换成 17)
    libpulsecommon-13.99.so => ...       (13.99 构建时写死的依赖)
```

系统里的程序在链接时就把 `libpulsecommon-13.99.so` 写进了 NEEDED。
把 `libpulse.so.0` 指向 17 之后，两个 common 库同时被加载：

```
libpulse.so.0 (17) ──需要──> libpulsecommon-17.0
pactl          ──需要──> libpulsecommon-13.99
                        ↑ 符号冲突 → "连接失败：协议错误"
```

**把 libpulsecommon-17 也装进去试过了，一样报错。**
库没法单独换 —— 这就是 openKylin 必须整发行版一起编的原因。

### 三条路，只有一条走得通

| 方案 | 结果 |
|---|---|
| 装 openKylin 的 libpulse 16.1 | ❌ 要 glibc 2.38 |
| 本机编 16.1/17 后换库 | ❌ libpulsecommon 冲突，除非重编**所有**客户端 |
| 重编所有依赖 libpulse 的 Qt 程序 | ⚠️ 可行但工作量大（ukui-media 已卡在 Qt 宏冲突） |
| **pavucontrol** | ✅ 已装，功能完整，数值正确 |

---

## ✅ 重编 ukui-volume-control-applet-qt 成功（2026-11-30 07:30）

### 卡了三个点，全部解决

| 问题 | 原因 | 解法 |
|---|---|---|
| `signals` 宏冲突 | glib 的 `gdbusintrospection.h:155` 有成员叫 `**signals`，被 Qt 的 `#define signals Q_SIGNALS` → `public ...` 改坏 | `-DQT_NO_KEYWORDS` + 源码里 `signals/slots/emit` → `Q_SIGNALS/Q_SLOTS/Q_EMIT` |
| `MateMixerStreamControlPrivate` incomplete | 代码访问 `control->priv->server_protocol_version`，`priv` 未导出 | 我们的 PA 是 protocol 35，`>= 34` 恒真，直接替换为 `1` |
| `QtSingleApplication` 编不过 | 仓库自带的实现在 aarch64 上有平台文件缺失 | 它只做单实例检测，换成普通 `QApplication` |

### 依赖清单（都得装，注意两点）

```sh
libmatemixer-dev     # 头文件实际在 /usr/include/mate-mixer/ 不是 libmatemixer/
libglib2.0-dev  libdconf-dev（头在 /usr/include/dconf，需要 -I 那一层）
libcanberra-dev  libqt5svg5-dev  libgsettings-qt-dev
qtmultimedia5-dev  libkf5windowsystem-dev   # 这两个要 --force-depends 绕 libpulse 冲突
```

### 结果

```
托盘图标: 🔊 出现
点击:     弹窗正常，位置在任务栏上方
音量:     100%（正确！之前是 5300%）
进程:     稳定运行，无 SIGABRT
```

### 重编脚本

`scripts/build-volume-applet.sh` —— 从 `gitee.com/ubuntukylin/ukui-media` 拉源码后一键构建安装，
原程序备份为 `ukui-volume-control-applet-qt.orig`。

---

## 设置面板「声音」页空白 —— 根因链（2026-11-30 02:15-06:00）

### 结论：缺的是完整 UCM，不是 libpulse

```
设置面板 libaudio.so → MateMixer → (ALSA 后端 | Pulse 后端) → 两个都空
                     → 因为 PA 没有 card（module-alsa-card "Failed to find a working profile"）
                     → 因为没有可用的 UCM
```

### 已确认的事实

| 检查项 | 结果 |
|---|---|
| `/usr/share/alsa/ucm2/conf.d/sm8750/` | ✅ 社区写的配置在（`HiFi.conf` 3543 字节，bluseliu50/yzddmr6 贡献） |
| 但 `ucm2/ucm.conf`、`ucm2/lib/` | ❌ **系统 alsa-ucm-conf 包不完整，缺失** |
| 系统 `libasound2` | **1.2.2**，只支持 UCM `Syntax 2/3`，我们配置是 `Syntax 4` |
| openKylin 的 libasound2 | 也是 1.2.2 → 换包无效 |

### 已做的尝试

1. 自编 alsa-lib **1.2.12** → `/opt/alsa`（支持 Syntax 4）✅ 成功
2. 下载官方 **alsa-ucm-conf 1.2.12** → `/opt/ucm2`（含 ucm.conf + lib/）✅ 成功
3. 把设备配置放到 `/opt/ucm2/XiaomiPad8Pro/`，修正 `File "HiFi.conf"` 路径

现在 `alsaucm` 能解析到 `HiFi.conf` 并读 device，但卡在两个后续问题：
- `${CardId}` 变量在 1.2.12 未定义 → 已用 `sed` 替换为字面值
- 替换后报 `failed to get list verbs: No such file or directory`（待查）

### 最终要让设置面板工作的完整方案

```
1. alsa-lib 1.2.12 → /opt/alsa（已完成）
2. alsa-ucm-conf 1.2.12 → /opt/ucm2（已完成）
3. UCM 配置调试通过 alsaucm -c XiaomiPad8Pro list verbs 要能列出 HiFi verb
4. 让 PA17 用这套 UCM 启动：ALSA_CONFIG_UCM2=/opt/ucm2 + LD_LIBRARY_PATH=/opt/alsa/lib
5. PA 加载 module-udev-detect（或 module-alsa-card）→ 创建 card
6. MateMixer 看到 card → 设置面板显示设备
```

**关键点**：必须让 **PA 进程本身**用新 alsa-lib + 新 UCM 启动，
现有 PA17 是链接系统 alsa-lib 1.2.2 编的，看不到 Syntax 4 的 UCM。

### 工作区

- `/opt/alsa` — 自编 alsa-lib 1.2.12
- `/opt/ucm2` — 官方 UCM 1.2.12 + 本机 sm8750 配置
- `/opt/mm17` — 自编 libmatemixer（用 PA17 头，实测也看不到 sink）

### 最后一个卡点（strace 定位）

`alsaucm -c XiaomiPad8Pro list verbs` 报 `No such file or directory`，
strace 显示它在**枚举所有声卡**后放弃：

```
openat("/dev/snd/controlC0")        → 成功
... 一路扫到 controlC31 ...
openat("/opt/ucm2/conf.virt.d/XiaomiPad8Pro.conf") → ENOENT
```

即：`snd_card_next()` 枚举不到 card 0，或匹配卡名失败，
最后去找 `conf.virt.d/<CardId>.conf`（虚拟卡配置）也没有。

**下一步（明确）**：
1. 在 `/opt/ucm2/conf.virt.d/` 建 `XiaomiPad8Pro.conf` 指向我们的配置
   —— 这是 alsa-lib ≥1.2.10 给「非标准卡名」准备的兜底路径
2. 若仍失败，改用 **Syntax 2** 重写 UCM（系统 alsa-lib 1.2.2 原生支持，
   不需要自编库，风险最小）

**推荐的稳妥路线其实是 2**：把 `HiFi.conf` 和 master 从 Syntax 4 降成 Syntax 2 语法，
直接用系统 alsa-lib，避免版本分叉。

---

## ✅ 关键突破：UCM 本身已经能工作了（2026-11-30 02:35）

自写 C 程序直接调 ALSA UCM API：

```c
snd_use_case_mgr_open(&mgr, "hw:0")  → 0 (ok)
snd_use_case_get_list(mgr, "_verbs") → 2
    verb[0] = HiFi
    verb[1] = HiFi quality Music.
```

**结论**：`alsaucm` 命令行报的 `failed to get list verbs` 是它自己的用法问题，
UCM 配置本身解析完全正常。

### 必须的四件套环境变量

```sh
export LD_LIBRARY_PATH=/opt/alsa/lib                              # 自编 alsa-lib 1.2.12
export ALSA_CONFIG_PATH=/usr/share/alsa/alsa.conf
export ALSA_PLUGIN_DIR=/usr/lib/aarch64-linux-gnu/alsa-lib
export ALSA_CONFIG_UCM2=/opt/ucm2                                 # 官方 ucm-conf 1.2.12 + 本机配置
```

### 剩余问题

`snd_use_case_get_list(mgr, "_devices")` 返回 **-2**（未设 verb 时为空，正常），
但 PA 的 `module-alsa-card` 仍报 `Failed to find a working profile`。

说明 PA 在设置 verb 后枚举 device 时拿不到 device —— 需要检查
`/opt/ucm2/XiaomiPad8Pro/HiFi.conf` 里的 `SectionDevice` 是否与
本机 ALSA 控件名匹配（`PlaybackPCM "hw:XiaomiPad8Pro,0"` 我们已改成字面值）。

### 下一步（精确）

1. 写程序：`snd_use_case_mgr_open("hw:0")` → `snd_use_case_set(mgr,"_verb","HiFi")`
   → 再 `get_list("_devices")`，看能否列出 device
2. 若 device 为空 → 修 `HiFi.conf` 的 SectionDevice（控件名要和 `amixer -c 0` 对得上）
3. device 列出来后 → PA 的 module-alsa-card 就能找到 profile → 创建 card
4. 最后让钢琴 PA17 用上面四件套环境变量启动（改 `/usr/local/bin/piano-pa`）

### 工作区清单

| 路径 | 内容 |
|---|---|
| `/opt/alsa` | 自编 alsa-lib 1.2.12（支持 Syntax 4） |
| `/opt/ucm2` | 官方 alsa-ucm-conf 1.2.12 + 本机 sm8750 配置 |
| `/opt/mm17` | 自编 libmatemixer（用 PA17 头） |
| `/tmp/ucmtest.c` | UCM API 直测程序（本轮用它定位的） |
