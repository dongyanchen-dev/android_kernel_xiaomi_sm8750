# 参考来源（全部实测过，附版本/提交）

做这套东西时翻过的所有上游。按"贡献了什么"归类，避免接手的人再翻一遍。

---

## 一、内核来源

| 来源 | 版本 / 提交 | 贡献 | 用了吗 |
|---|---|---|---|
| **Linux mainline**（kernel.org） | `7.4-rc4` 是当时最新；稳定线 `7.3.6` / `7.2.15` | 内核主体 | 间接（见下） |
| **yzddmr6/linux-sm8750** `main` | `51d28211803b`（2026-11-26），`7.4.0-rc2` | **SM8750 平台移植**：DTS、时钟、电源、显示、GPU、WiFi(`ath12k`)、蓝牙(`hci_uart_qca`)、充电栈、piano 板级 DTS | ✅ 主基线 |
| 同上 `sm8750/v7.4-dev` | `b5100d5f2e0b`（11-23），`7.4.0-rc2` | 同上，稍旧 | 备用 |
| 同上 `piano/dev` | `7f8d6bedde47`（11-10），**`7.2.15` 稳定版** | piano 集成补丁集 | 参考 |
| **yzddmr6/xiaomipad-8pro-mainline** | v1.6.3（2026-11-27），59 star | **piano 的 Ubuntu 集成方案**：boot 三件套打包、DTB 生成、GPU 补丁、根文件系统构建；`piano-ubuntu-v1.6.x-boot.zip` 里的 `piano-boot.dtb` 是 11-18 首次成功启动用的那份 | ✅ 参考 + 补丁来源 |
| **dongyanchen-dev/piano-kali** `kylin` | `5f5e033` | 我们自己的内核 CI（QRTR 修复、`kali.config`、GPU 补丁、原厂 DTB 转储） | ✅ 已迁入本仓库 |
| `linux-sm8750-piano`（旧 patch 源） | — | **已 301 重定向合并进 `linux-sm8750`**；piano 补丁现在在 `piano/*` 分支 | ❌ 不用了 |

> CI 里 `PIANO_SRC=https://github.com/yzddmr6/linux-sm8750-piano.git` 是**过时引用**，
> 该仓库已不存在（301 → `linux-sm8750`）。接手时若走 CI 需要改这一行。

### 关于 7.4-rc4

- kernel.org 当时 mainline = **`7.4-rc4`**，stable = `7.3.6`。
- 但 `yzddmr6/linux-sm8750` 所有分支都基于 **`7.4.0-rc2`**，没有 rc4。
- 想用 rc4 只有一条路：把 `linux-sm8750` 的 SM8750 补丁**rebase 到 rc4**（CI 原本有个
  `PIANO_SRC` 补丁源仓库干这事，现在那个仓库没了，只能手工 `git merge v7.4-rc4`）。
- **建议**：先用 rc2 把功能跑通（已可启动），再评估 rc4 的收益。rc2→rc4 是 rc 之间的
  bugfix，对功能没有增量价值，但 merge 冲突成本很高（Qualcomm DTS/driver 大改）。

---

## 二、系统基线（用户态）

| 来源 | 版本 | 贡献 | 用了吗 |
|---|---|---|---|
| **银河麒麟 V10 GFB**（本机 rootfs） | kernel `5.4.18-77.66.jc-generic` | 目标用户态：glibc 2.31 / Qt 5.12 / UKUI 3.1 / systemd 245 | ✅ 兼容目标 |
| 同上 ISO | `Kylin-Desktop-V10-GFB-Release-JICAI_03-2207-Build14-arm64.iso`（4.1 GB） | `casper/filesystem.squashfs` + `filesystem.manifest`（1927 个包）；**已比对过：本机包集不缺任何包（缺 0）** | 参考 |
| **openKylin**（gitee） | `linux-7.0-next` / `linux-6.12-next` / `linux-6.6-next` / `linux-6.1-next` / `linux-hwe-5.15` / `linux-zhaoxin-5.15` | **桌面取向的 arm64 defconfig**（1960 行），用作"现代桌面 ARM64 内核"参考 | ✅ `kernel/configs/baseline/openkylin-7.0-next.defconfig` |
| HougeLangley/phytium-kernel-archlinux | 2022-10；飞腾 D2000 的 Arch 内核（5.x） | 桌面 ARM64 的 PKGBUILD 与 `phytium-config`（234 KB） | 参考（版本太老，未直接采用） |

> **重要**：麒麟 5.4 的 `/boot/config` 是给**飞腾/鲲鹏服务器**编的，含大量
> `SENSORS_*` / `CRYPTO_DEV_*` / `PATA_*` / `SCSI_*` 服务器硬件项 —— **不能当桌面基线抄**。
> 只从它借"老用户态仍依赖、7.4 默认关掉"的接口（见 `piano-desktop-gfb.config`）。

---

## 三、我们用到的三份基线配置

都在 `kernel/configs/baseline/`：

| 文件 | 是什么 | 行数 |
|---|---|---|
| `kylin-gfb-5.4.18.config` | 麒麟 GFB 出厂内核配置（真机 `/boot/config-5.4.18-77.66.jc-generic`） | 10463 |
| `openkylin-7.0-next.defconfig` | openKylin 7.0 桌面 arm64 defconfig | 1960 |
| `../running-7.4.0-rc2-piano9.config` | **真机正在跑的内核**的 `/proc/config.gz` | 10040 |

配置叠加顺序：

```
defconfig
  → arch/arm64/configs/sm8750-{netfilter,peripherals,waydroid,snap,virt}.config
  → arch/arm64/configs/piano-{diagnostic,desktop-diag,persistent,release}.config
  → kernel/configs/kylin.config              （QRTR 黑屏修复、充电栈、背光内建）
  → kernel/configs/piano-desktop-gfb.config  （桌面 + GFB 5.4 兼容层）
  → make olddefconfig
```

---

## 四、有用的社区资料

| 主题 | 位置 |
|---|---|
| 原厂 DTB / DTBO 转储 | `kernel/dtb-inputs/stock-base.dtb`（1.3 MB，来自 `boot_b`）、`piano-stock-overlay.dtb`（706 KB，来自 `dtbo_b`） |
| 原厂 DTBO 里的音频真值 | `va_swr_master` 下 `qcom,swr-num-dev=<5>`、`wcd939x-tx-slave { reg = <0x0e 0x1170223> }`、4 组 `cdc_dmicXX_data_active` |
| 设备事实 | `reference/piano-device.json`（早期整理）+ `docs/DEVICE-FACTS.md` |
| GPU 补丁来源 | `kernel/patches/gpu-reclaim-fixes.json`（提交 + SHA-256） |

---

## 五、踩过的"假来源"

| 看起来像 | 实际 |
|---|---|
| `linux-sm8750-piano` 仓库 | 已合并进 `linux-sm8750`，301 重定向 |
| `kernel/configs/piano.config` | 从未被任何工作流读取（本仓库已换成 `kylin.config` 并由 workflow 直接 `cp`） |
| `kernel/dts/sm8750-piano.dts` | 早期整理稿，**与实机 DTS 不同步**，不参与构建（已移到 `reference/`） |
| `kernel/source.json`（注释里提到） | **文件不存在** |
| `AGENTS.md` / `CONTRIBUTING.md`（旧仓库） | 写的是 sheng（Pad 6S Pro）+ Kali，与本设备无关 |
| openKylin `ukui-kwin` 的 QML 版源码 | GFB 用的是 UKUI 3.1 的 C++ Widget 版，源码在 `github.com/ukui/*` 的 `v3.1.1` 标签 |
