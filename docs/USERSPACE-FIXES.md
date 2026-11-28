# 用户态修复（麒麟 GFB on piano）

内核修好之后，麒麟那套桌面在这块屏幕上还有一堆坑。以下是逐条修复步骤，脚本都在 `usr/`。
每条都标了**是否已生效**和**重启后是否保持**。

---

## 1. 自启动链（最重要，先做这个）

往 `/etc/X11/Xsession.d/` 放三个文件，顺序即文件名顺序：

| 文件 | 作用 |
|---|---|
| `10-piano-gpu`（需自建） | `LD_PRELOAD=libxinitthreads.so`、Mesa 26 的 `LD_LIBRARY_PATH` / `LIBGL_DRIVERS_PATH` |
| `usr/xsession.d/96-piano-wm` | **kwin 看护循环**（每 8 秒检查，崩了自动拉起） |
| `usr/xsession.d/97-piano-tray` | 6 个托盘 + `peony-qt-desktop -w -d` + fcitx 看护 |

```bash
sudo cp usr/xsession.d/96-piano-wm usr/xsession.d/97-piano-tray /etc/X11/Xsession.d/
sudo chmod +x /etc/X11/Xsession.d/96-piano-wm /etc/X11/Xsession.d/97-piano-tray
```

**必须注意的两点**：

1. **`export XDG_SESSION_TYPE=x11`** —— 少了它，`ukui-sidebar` / `ukui-panel` / `peony`
   的 `QScreen` 读到 `0×1`，窗口高度算成负数，完全不可见。
2. **不要全局 `unset LD_LIBRARY_PATH LD_PRELOAD`** —— 曾经这么写，把后面 `ukui-session`
   启动的 `ukui-panel` 的 GPU 环境清掉了，导致面板尺寸错乱。只在启动特定程序时 `env -u`。

---

## 2. KWin 段错误（`adaptUdevVga`）

```
崩溃栈：
  QString::toInt()
  KWin::X11StandalonePlatform::adaptUdevVga()      ← GFB 国防版定制函数
  KWin::X11StandalonePlatform::compositingPossible()
  KWin::X11Compositor::start()
```

该函数为景嘉微/兆芯 GPU 写的（内部 `lspci | grep -i VGA | grep -i Jingjia`），
Adreno 上 `lspci` 无 VGA 设备 → 空字符串 → 野指针。它是 `void` 函数，直接 `ret` 即可：

```bash
SO=/usr/lib/aarch64-linux-gnu/qt5/plugins/org.ukui.kwin.platforms/KWinX11Platform.so
sudo cp $SO $SO.bak
python3 - <<'PY'
f = open('/usr/lib/aarch64-linux-gnu/qt5/plugins/org.ukui.kwin.platforms/KWinX11Platform.so','r+b')
f.seek(0x2b538); f.write(bytes.fromhex('d65f03c0')); f.close()   # ret
PY
```

**另外必须写 `ukui-kwinrc`（不是 `kwinrc`）**，否则合成器默认关：

```ini
[Compositing]
Enabled=true
Backend=OpenGL
```

---

## 3. 托盘段错误（`AT_SECURE` 陷阱）★ 最隐蔽

```
kylin-nm 带 file capability cap_net_raw+ep
  → 内核置 AT_SECURE=1
  → LD_LIBRARY_PATH / LD_PRELOAD / LD_DEBUG 全部被静默忽略
  → 加载系统 Mesa 20 的 libGLX_mesa（而不是 /opt 里的 Mesa 26）
  → SIGSEGV
```

**排查铁证**：`LD_DEBUG=libs` **完全没有输出** = `AT_SECURE` 生效。

```bash
sudo setcap -r /usr/bin/kylin-nm          # 移除能力后立刻能用 GPU
getcap /usr/bin/* 2>/dev/null | grep -v '=$'   # 顺便检查还有哪些程序带能力
```

移除后 6 个托盘全部走 `libgallium-26.2.6`（GPU），CPU 占用从明显可见降到 0。

---

## 4. 音量托盘崩溃（悬空指针）

`ukmedia_main_widget.cpp:565` 的 `QString(...).toLatin1().data()` 是悬空指针，
只有 dconf 里有 `[keybindings/custom*]` 时才执行到：

```bash
dconf reset -f /org/ukui/sound/keybindings/
```

---

## 5. 两个音量图标

```bash
sudo mv /etc/xdg/autostart/pasystray.desktop /etc/xdg/autostart/pasystray.desktop.disabled
pkill -9 pasystray
```

---

## 6. 输入法不自启 / 崩溃

- **不自启**：`ukui-session` 的 autostart 引擎跳过 `/etc/xdg/autostart/fcitx.desktop`
  → 写进 `97-piano-tray`（含看护循环）。
- **崩**：`crash.log` 里 `fcitx: BadWindow (invalid Window parameter)` —— 面板重启让托盘窗口失效
  → `~/.config/fcitx/conf/fcitx-classic-ui.config` 里 `UseTray=False`。

---

## 7. 弹窗位置错乱（未解决）

`ukui-panel` 的 D-Bus `GetPrimaryScreenGeometry`（`org.ukui.panel` / `/panel/position`）
返回**逻辑尺寸** `[0,0,1600,1022,0]`，而物理屏幕是 `3200×2136`。
所有用它的弹窗（音量/电池/蓝牙/网络/U盘）都按逻辑坐标算位置 → 偏到中间偏左上。

验证：

```bash
gdbus call --session --dest org.ukui.panel --object-path /panel/position \
  --method org.ukui.panel.GetPrimaryScreenGeometry
# 期望 3200，实际 1600
```

已试无效：hook `QDesktopWidget::screenGeometry(int)`（被调用但 D-Bus 仍返回 1600）、
hook `screenGeometry(QWidget*)`（未被调用）、hook `setPanelInformation`（被内联）、
`QT_SCALE_FACTOR=2`（双重缩放）。

**技术坑**：hook 返回 `QRect`（16 字节）要用 `x0`/`x1` 返回，用 `x8` sret 约定会段错误。

---

## 8. 声音设置页设备下拉空白（未解决）

`libaudio.so` 读 `pa_card`，但 4 声道必须用 `module-alsa-sink`（`module-alsa-card` 在这颗
SoC 上 probe 全失败），它不创建 card。

- `usr/audio/fakecard.c`：LD_PRELOAD 伪造 `pa_card_info` + `pa_sink_info` + `pa_source_info`，
  `pactl` 能看到 card 和 `analog-output: 扬声器`，**但设置面板仍空**。
- 根因是 **`libpulse 13.99` 解析 PA 16.1 结构体错位**（音量显示成 `5300%` / `635200%`）。
- 只升级 `libpulse.so.0` 不够：`libpulsecommon-13.99.so` 会和 16.1 冲突 → 协议错误。
  要整体升 libpulse 16（连同 `libpulsecommon-16.1.so`）。

---

## 9. 4 声道音频（PulseAudio 16.1）

GFB 自带 PA 13.99.1 报 `alsa-sink.c: Failed to find any supported sample formats`。

必须源码编 PA 16.1，且：

```sh
# module-udev-detect 会因为找不到 sm8750 的 UCM 而失败并把设备搞脏 → 用 -n 跳过
pulseaudio -n --daemonize=no --exit-idle-time=-1
# 然后手动加载：
load-module module-alsa-sink device=hw:0,0 channels=4 \
  channel_map=front-left,rear-left,front-right,rear-right \
  tsched=0 mmap=0 format=S16LE rate=48000
load-module module-device-restore      # 音量/静音持久化
```

---

## 10. 并发热点（STA + AP）

`usr/hotspot/piano-hotspot`。核心约束来自 `iw phy`：**`#channels <= 1`** —— AP 必须和 STA 同信道。

```
坑 1  新接口继承主接口 MAC → "Name not unique on network"
      解决：ip link set ap0 address 02:11:22:33:44:66
坑 2  iw 5.4 用 `type __ap`，不是 `type ap`
坑 3  NM 会接管并重置为 managed → nmcli device set ap0 managed no
```

`usr/wrappers/nmcli` 拦截 `nmcli device wifi hotspot ...` 转到 `piano-hotspot`，
但 **UI 的热点按钮走 libnm 的 D-Bus `addAndActivateConnection`，拦不到**（见 ISSUES B10）。

---

## 11. 桌面黑屏 / 壁纸黑

- **黑屏（有鼠标无内容）**：kwin 没起来 → 看护循环（`96-piano-wm`）。
- **壁纸黑但 Dock 正常**：`peony-qt-desktop` 缺 `-w` → 只接管 D-Bus 不建桌面窗口。

---

## 12. 系统小毛病

```bash
sudo systemctl mask haveged.service                  # arm64 上 HAVEGE rng 初始化失败
sudo systemctl mask kylin-source-update-timer.service  # /usr/bin/kylin-update-timer 不存在
sudo mknod /dev/net/tun c 10 200 && sudo chmod 666 /dev/net/tun   # Clash TUN
```

**swap**：真机 10 GiB 内存、swap 0 B，`zram.ko` 存在但没启用：

```bash
sudo modprobe zram num_devices=1
echo zstd | sudo tee /sys/block/zram0/comp_algorithm
echo 2G   | sudo tee /sys/block/zram0/disksize
sudo mkswap /dev/zram0 && sudo swapon /dev/zram0
```

（开机自启需自写 service，`zram-generator` 未安装。）

---

## 13. 触摸 Y 轴反向

```ini
# /etc/X11/xorg.conf.d/30-piano-touch.conf
Section "InputClass"
    Identifier "piano-touchscreen"
    MatchIsTouchscreen "on"
    Driver "libinput"
    Option "CalibrationMatrix" "1 0 0 0 -1 1 0 0 1"
EndSection
```

---

## 14. 一键重启桌面

`usr/99-restart-desktop.sh` —— 按正确顺序重启 kwin → settings-daemon → panel → 托盘 → fcitx，
全部带 `XDG_SESSION_TYPE=x11`。桌面错乱时先跑它，比注销快。
