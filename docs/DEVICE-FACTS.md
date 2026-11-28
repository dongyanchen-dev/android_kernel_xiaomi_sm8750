# 设备真值（实测，不是推断）

小米平板 8 Pro，代号 `piano`，型号 `25091RP04C`，SoC `SM8750P`（骁龙 8 至尊版）。

标 **[实测]** 的是在真机上验证过的；标 **[原厂 DTB]** 的是从 `dtbo_b` / `boot_b` 转储里读出来的。

---

## 显示

| 项 | 值 |
|---|---|
| 面板 | 双 DSI，单边 1600×2136 → **3200×2136** [实测] |
| 时序 | 120 / 144 / 90 Hz 三套，DSC + video mode [原厂 DTB] |
| 面板型号 | `p81_35_02_0b`（备选 `p81_42_02_0a`）[原厂 DTB] |
| 背光 | 两颗 `ktz8866`，亮度 0–0xfff [实测] |
| 驱动 | `panel-xiaomi-p81.c`（见 `reference/drivers/`） |
| 合成 | KWin + OpenGL 4.6 / freedreno / Mesa 26.2.6 [实测] |
| DPI | Xft.dpi=192，Qt devicePixelRatio=2.0 [实测] |

## 触控

| 项 | 值 |
|---|---|
| 芯片 | Novatek **NT36532E**，SPI（`spi1.0`） |
| 驱动 | `nt36532e-thp`（内建，不可重载） |
| 标定 | 需要 `CalibrationMatrix "1 0 0 0 -1 1 0 0 1"`（**Y 轴反向**）[实测] |
| 已知问题 | 偶发 `THP SPI read failed: -110` / `spi_master: failed to transfer one message`，伴随 `gpi ... CH STOP ret:-5`；不影响指针移动（走另一条路径），但会导致点击丢失 |

## 音频

| 项 | 值 |
|---|---|
| 功放 | 4 × foursemi（`SND_SOC_FS19XX`），单条 **TDM 4 slot** [实测] |
| 槽位 | `0=左上 1=左下 2=右上 3=右下` [实测] |
| 格式 | 只支持 `S16_LE`，48 kHz；`CHANNELS: [2 4]` [实测] |
| 声卡 | `card 0: XiaomiPad8Pro`，PCM `hw:0,0`（播放）/ `hw:0,2`（录音，`MultiMedia3 Capture`）[实测] |
| 麦克风 | 4 × DMIC → Lpass VA Macro（`codec@7660000`）；`swr2`（`soundwire@7630000`）默认 disabled [实测] |
| 麦克风偏置 | `vdd-micb`，DTS 未给 → `using dummy regulator` [实测 dmesg] |
| 原厂 SWR 真值 | `qcom,swr-num-dev=<5>`、`wcd939x-tx-slave { reg=<0x0e 0x1170223> }`、`qcom,is-used-swr-gpio=<1>`、`qcom,va-dmic-clk-div-factor=<16 16 16 16>` [原厂 DTB] |

## 无线

| 项 | 值 |
|---|---|
| 芯片 | Qualcomm **WCN7860**（WiFi + BT 二合一），PCIe0 |
| WiFi 驱动 | `ath12k`（**高通官方**，`drivers/net/wireless/ath/ath12k`） |
| 并发能力 | `#{ managed } <= 1, #{ AP } <= 16, #channels <= 1, STA/AP BI must match` [实测 `iw phy`] |
| 蓝牙驱动 | `hci_uart` + `btqca`（serdev 绑定 `serial0-0`） |
| 蓝牙 UART | `serial@898000`，`max-speed = 3200000`（**这是断连的根因**）[实测] |
| 蓝牙固件 | `qca/gngbtfw20.mbn` + `qca/gngbtnv20.bin`，开机 1.5 秒内下载完成 [实测 dmesg] |
| 蓝牙地址 | `78:55:00:01:5A:AD` [实测] |
| 注意 | `/dev/ttyMSM0` 是 `qcom,geni-debug-uart`（**调试串口，不是蓝牙口**）[实测] |

## 充电 / 电源

| 项 | 值 |
|---|---|
| 电池 | 双电芯 `bq27z561-0` / `bq27z561-1` [实测 `/sys/class/power_supply`] |
| 充电泵 | `sc8541`（实测 8.648 V / 3.318 A ≈ **28.7 W**）[实测] |
| PD 输入 | `xiaomi-mca-usb`（实测 8.603 V / 2.487 A ≈ 21.4 W）[实测] |
| 协议 | PD / PD_PPS / MiPPS [实测 dmesg `MiPPS adapter authenticated`] |
| 电池总功率 | ≈ 8.06 V × 4.46 A ≈ **36 W**（32% 电量爬升期）[实测] |

## USB-C

| 项 | 值 |
|---|---|
| 角色切换 | `usb_role_switch` |
| MUX | `dio4485`（= fsa4480） |
| DP alt-mode | `pmic_glink_altmode` + `DRM_MSM_DP`（控制器绑上了，**未插坞实测**） |
| 已知问题 | OTG host 模式枚举不稳定（`usbc mode 0, expected 1`） |

## 存储 / 其他

| 项 | 值 |
|---|---|
| 存储 | UFS 4.0，MCQ 模式 |
| 磁吸键盘 | `nanosic,803` @ I2C 0x4c，纯 HID |
| 合盖传感器 | `SW_LID`，会触发 logind suspend（需 `HandleLidSwitch=ignore`） |
| 分区 | B 槽：`boot_b`/`init_boot_b`/`vendor_boot_b`；根分区 `linux_rootfs` = `/dev/sda36`（99.46 GiB，ext4 label `kylin-piano`） |
| 槽位切换 | `bootctl` 在本机不可用（`Error getting bootctrl v1.0 module`）；`misc` 分区全零 → 只能靠 ABL 菜单或 fastboot |

## 原厂内核

| 项 | 值 |
|---|---|
| 版本 | `5.4.18-77.66.jc-generic` |
| 配置 | `/boot/config-5.4.18-77.66.jc-generic`（10463 行，已收进 `kernel/configs/baseline/`） |
| 模块里有 | `msm8916` 音频 codec、`brcmsmac` 博通 WiFi |
| 模块里**没有** | `sm8750`、`ath12k`、Adreno 830 → **装不上这台机器** |
| 源码 | 系统里只有 `linux-headers-5.4.18-77.66.jc*`，**没有完整源码** |
