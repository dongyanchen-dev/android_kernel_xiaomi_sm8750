# 声音面板修复完成报告（2026-11-30）

> 接手前置文档：`docs/HANDOVER-AUDIO-PANEL.md`。
> 那份文档的判断「卡在 HiFi.conf 的 SectionDevice 和控件名对不上」**是错的**，
> 控件名完全对得上。真正的断点有两个，都在文档的「已完成」里被误判成 OK。

---

## 结果

```
card   : alsa_card.0                     (module-alsa-card, profile HiFi)
sink   : alsa_output.0.HiFi__Speaker__sink   s16le 4ch 48000Hz
source : alsa_input.0.HiFi__Mic__source      s16le 2ch 48000Hz
端口   : [Out] Speaker "Speakers" / [In] Mic "Internal microphones"
```

实测：`speaker-test -c4 -D pulse` 出声；`parecord` 录到 RMS 1285 的真实波形；
`systemctl --user restart piano-pa` 后自动恢复；默认 sink/source 已指向新设备。

---

## 两个真正的根因

### 1. 缺 `alsa-ucm.conf` —— UCM 从来就没被加载过

`libasound >= 1.2.6` 通过 `snd_config_hooks_call()` 去 include `ucm2/ucm.conf`，
而 **Debian 的 `libasound2-data` 里带这个片段（`/usr/share/alsa/alsa-ucm.conf`），
麒麟的 1.2.2 包里没有，自编的 1.2.12 也没有**。

没有它 → libasound 退回老 UCM v1 查找 → 找不到 `ucm.conf` →
`hw` 这个 ctl 别名根本没定义 → 所有失败长这样：

```
control.c:1570:(snd_ctl_open_noupdate) Invalid CTL hw:0
parser.c:2843:(uc_mgr_import_master_config) card 'hw:0' is not valid
main.c:1554:(snd_use_case_mgr_open) error: failed to import hw:0 use case configuration -2
```

PA 于是报 `Failed to find a working profile`，UCM 链路压根没启动。

> 之前的 `snd_use_case_mgr_open("hw:0") → 0` 其实是假象：那条路径
> `get_by_card()` 失败后 `get_by_card_name()` 去找 `hw:0/` 这个名字的虚拟配置，
> 当然找不到；`open` 返回 0 只是因为这步「do not handle the error here」。

**修复**：把 Kylin 的 `/usr/share/alsa/alsa.conf` 逐字节复制一份，末尾追加
Debian 那段 hook，存成 `/opt/ucm2/alsa-conf-with-hook.conf`，
由 `ALSA_CONFIG_PATH` 指向它。系统 `alsa.conf` 保持原样（md5 未变）。

```conf
@hooks [
	{ func load
	  files [ { @func concat strings [ { @func datadir } "/alsa-ucm.conf" ] } ]
	  errors false }
]
```
另需 `/usr/share/alsa/alsa-ucm.conf`（内容就是这段）。

### 2. `module-alsa-card` 传了 `name=` → sink 名字非法 → 创建失败

UCM 通了之后 card 有了、profile HiFi 也 active，但 sink/source 还是没起来：

```
D: [pulseaudio] sink.c: Failed to register name alsa_output.<card>.HiFi: Speaker: sink.
E: [pulseaudio] alsa-sink.c: Failed to create sink object
```

原因在 PA 源码（`alsa-sink.c: pa_sink_new_name()` / `module-alsa-card.c`）：
- sink 名 = `"alsa_output." + <name 参数> + "." + "HiFi: Speaker: sink"`
- **只要传了 `name=`，`namereg_fail` 就被置为 `true`**，
  于是脏名字不会被修正，`is_valid_char()` 只接受 `[a-zA-Z0-9._-]`，
  空格和冒号直接判死。

**修复**：`module-alsa-card` **不要传 `name=`**，只留 `device_id=0`。
PA 会把 mapping 名自动净化成 `HiFi__Speaker__sink`。

---

## 改动的文件

| 文件 | 改动 |
|---|---|
| `/usr/local/bin/piano-pa` | 加四个 ALSA 环境变量；`module-alsa-sink` → `module-alsa-card device_id=0 use_ucm=1 tsched=0 mmap=0`（**无 name=**） |
| `/etc/xdg/systemd/user/piano-pa.service` | 加 `ExecStartPost` 设默认 sink/source |
| `/opt/ucm2/alsa-conf-with-hook.conf` | 新建：系统 alsa.conf + UCM hook |
| `/usr/share/alsa/alsa-ucm.conf` | 新建：Debian 的 hook 片段 |
| `/opt/ucm2/conf.d/sm8750/XiaomiPad8Pro.conf` | 精简为 master（`File "/XiaomiPad8Pro/HiFi.conf"`） |
| `/opt/ucm2/XiaomiPad8Pro/HiFi.conf` | 重写：删掉 `PlaybackChannelMap`（该字段解析失败 → `Unexpected char`） |
| `/etc/alsa/conf.d/00-alsa-ucm.conf` | 试过，**不可行**，已删除 |

备份都在 `/root/piano-backup/`：
`alsa.conf.orig`、`piano-pa.orig`、`piano-pa.service.orig`、
`master.conf.orig`、`HiFi.conf.orig`。

---

## 没动的东西（红线）

- `/usr/lib/aarch64-linux-gnu/libasound.so.2` 保持 1.2.2 —— 系统 `aplay/amixer` 仍能用
- `libpulse.so.0` 保持 13.99 —— 面板 `libaudio.so` 直连它，与 PA17 服务器协议 35 兼容
- `/usr/bin/ukui-volume-control-applet-qt` 原版未动
- `/usr/share/alsa/alsa.conf` 未改（md5 `a1eeff1c4e56d437e7ae45c94a9b0ecc`）

---

## 几个踩过的坑（下次别重复）

1. **`/etc/alsa/conf.d/` 挂 hook 行不通** —— Kylin 的 `alsa.conf` 把 `@hooks` 放在
   最前面，那时 `@func datadir` 还没定义；改成绝对路径也不行，hook 在里面不生效。
   只能走 `ALSA_CONFIG_PATH` 指向「带 hook 的 alsa.conf」。
2. **`snd_use_case_mgr_open` 返回 0 不代表加载成功**。要看
   `set(_verb)` 的返回值，成功的标志是 `_devices` 能列出 4 项。
3. **UCM `Value` 里不支持 `PlaybackChannelMap` 多字符串**，会报
   `_toplevel_:52:1:Unexpected char`。
4. **`pkill -f "pa17/bin/pulseaudio"` 会匹配到自己的 ssh 命令行**，一刀把自己砍了。
   用 `systemctl --user restart piano-pa`。
5. 面板的 `libaudio.so` 是 **Qt 直连 libpulse**（`UkmediaVolumeControl::*` 里全是
   `pa_card_info`/`pa_ext_device_manager`），不走 mate-mixer。所以只要 PA 侧
   card/port/sink/source 齐了，面板就有内容。
