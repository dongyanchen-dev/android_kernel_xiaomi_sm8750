# android_kernel_xiaomi_sm8750

小米平板 8 Pro（`piano` / `25091RP04C` / SM8750P）的内核构建线，**供银河麒麟桌面操作系统 V10 GFB ARM64 使用**。

从 `dongyanchen-dev/piano-kali` 的内核部分单独拉出来：只保留内核补丁、内核配置、原厂设备树真值和打包脚本，不含任何用户态内容。

---

## 这是什么 / 不是什么

**是**：一套能让 mainline Linux 7.4 在 `piano` 上启动、并让麒麟 UKUI 桌面正常工作的**板级适配补丁 + 内核配置**。

**不是**：一个完整的内核源码树。内核源码不随仓库提交，由 CI 或本地按下面的固定 commit 拉取。

> 平板跑 Linux 只能用 mainline + 社区平台移植：麒麟 GFB 自带的 `5.4.18-77.66.jc-generic` 是给飞腾/鲲鹏编译的，
> 模块里只有 `msm8916` / `brcmsmac`，没有 SM8750 的 DTS、没有 Adreno 830、没有 WCN7860，装上直接起不来。

---

## 上游与版本

| 项 | 值 |
|---|---|
| 基线 | `yzddmr6/linux-sm8750` @ `1c21cb9895d69c1c5e83ceae68952fedf522644a`（`sm8750/v7.4-dev`） |
| 板级补丁源 | `yzddmr6/linux-sm8750-piano`（CI 负责 rebase 到新基线） |
| 内核版本串 | `7.4.0-rc2-piano9`（本地编译）/ `7.4.0-rc3-piano9`（CI） |
| 工具链 | **LLVM 17.0.6**（`clang 10`/`gcc 9.3` 编不出来；`gcc-10` 能编但 `Image` 51 MB 且无法启动） |

`-piano9` 来自 `kernel/configs/kylin.config` 的 `CONFIG_LOCALVERSION`，用来和早期的 `-piano8` 划清模块 ABI。

---

## 目录

| 路径 | 说明 |
|---|---|
| `kernel/patches/0001-*` `0002-*` | MSM GPU 补丁（hw_fence 直接 signal、只有 kswapd 才为活动 BO 阻塞） |
| `kernel/patches/0010-*` | `BT_HCIUART_QCA` 只依赖 `BT_HCIUART_SERDEV`（去掉 tristate 依赖） |
| `kernel/patches/0011-*` | `btqca.c` 不再强制 `HCI_QUIRK_USE_BDADDR_PROPERTY` |
| `kernel/patches/0012-*` | `arch/arm64/kernel/cpuinfo.c` 输出 `Hardware` 行 |
| `kernel/patches/0013-*` | DTS：蓝牙 UART 3.2 Mbaud → 1 Mbaud、启用 `&swr2` |
| **`kernel/configs/kylin.config`** | **真正生效的内核配置片段（80 行）**，CI 直接 `cp` 它 |
| `kernel/dtb-inputs/` | 原厂 `boot_b` / `dtbo_b` 的 FDT 转储（设备真值，非代码） |
| `kernel/vendor_boot/` | `vendor_boot` 1.0 payload |
| `tools/prepare-boot-dtb.py` | 生成打包用 DTB |
| `tools/apply-gpu-reclaim-fixes.py` | 应用 `0001`/`0002` |
| `scripts/mk-bootimg.sh` | 拼 boot 三件套 |
| `scripts/fetch-and-build.sh` | **一条命令从零重建**（clone + 打补丁 + 合配置 + 编译） |
| `usr/` | **用户态修复**：Xsession.d 脚本、nmcli/ukui-control-center wrapper、并发热点、fakecard、PA profile |
| `docs/` | 问题清单、参考来源、设备真值、用户态修复手册 |
| **`docs/DTB-DELIVERY.md`** | **DTB 在 vendor_boot 的正确改法（本机唯一可行路径）** |
| `reference/` | 不参与构建的参考材料（早期 DTS、p81 面板驱动、旧配置草稿、设备真值 JSON） |

⚠️ `reference/piano.config.legacy` 是历史草稿，**从未被读取**。真正的配置是 `kernel/configs/kylin.config`。

---

## CI

Actions → **kernel** → Run workflow：

```
kver        v7.4-rc3
piano_ref   1c21cb9895d69c1c5e83ceae68952fedf522644a
fast_only   false
```

流程：拉 piano 补丁源 → rebase 到新基线 → 应用 GPU 修复 → 改 chip id → **应用 0010–0013** → 合配置片段 → 构建 → 20+ 条断言 → 打包 → 发 release。

> `kernel.yml` 有一道闸：DTB manifest 的 `status` 必须以 `OFFLINE_OVERLAY_VERIFIED` 开头，否则构建失败。
> 改 `prepare-boot-dtb.py` 时别动这个前缀。

## 本地编译（设备上，最快）

```bash
git clone https://github.com/yzddmr6/linux-sm8750.git -b sm8750/v7.4-dev
cd linux-sm8750 && git checkout 1c21cb9895d69c1c5e83ceae68952fedf522644a
bash /path/to/scripts/fetch-and-build.sh .          # 打补丁 + 合配置 + 编译
```

或者用打包好的脚本一次做完（会自动拉源码）：

```bash
bash scripts/fetch-and-build.sh /home/kylin/kbuild
```

产物：`arch/arm64/boot/Image`（≈41 MB）、`arch/arm64/boot/dts/qcom/sm8750-xiaomi-piano.dtb`（≈145 KB）。

增量重编：`make LLVM=1 ARCH=arm64 -j$(nproc) Image`（全量约 40 分钟 / 8 核）。

---

## ⚠️ DTB 在这台机器上不能生效

**ARM64 内核不支持内建 DTB**：`CONFIG_BUILTIN_DTB` 只在 riscv/mips/loongson 存在，`arch/arm64/Kconfig` 不定义它，
`drivers/of/Kconfig` 里的 `GENERIC_BUILTIN_DTB` 无 prompt、arm64 不 select。`olddefconfig` 会把它清掉。

**这台机器的 DTB 来自 ABL 固件内置**：

| 位置 | `dtb_size` |
|---|---|
| `boot_a`（原厂 Android） | **0** |
| `vendor_boot_b` | **0** |
| `dtbo_b` | 只有 1 个 **64 字节**的空 entry |

实测（三次都导致开不了机）：

| 尝试 | 结果 |
|---|---|
| 145 KB DTB 塞进 `boot.img` 的 `dtb_size` 字段 | ❌ 白屏（ABL 不读） |
| 145 KB 完整 DTB 塞进 `dtbo_b` | ❌ 开不了机（与内置 DTB 冲突） |
| 317 字节 overlay 塞进 `dtbo_b` | ❌ 开不了机 |

**结论**：`0013`（波特率 / `swr2`）改的是 DTS，**只有 DTB 真正进入系统才生效**。在搞清 ABL 的 dtbo 合并规则之前，
这项改动在真机上是空转的 —— 这也是麦克风 EIO 至今未解决的原因之一。

---

## 已修复（改内核必须保持）

| # | 症状 | 根因 | 修复 |
|---|---|---|---|
| 1 | 开机 ~31 秒黑屏（系统还活着） | `CONFIG_QRTR=m` 但产物里没有 `qrtr.ko` → `qmi_handle_init()` 的 `sock_create_kern(AF_QIPCRTR)` 失败 → `q6v5_pas` 永久 `-EPROBE_DEFER` → ADSP 起不来 → `pmic_glink` 绑不上 → `pen-boost` 缺失 → regulator core 关掉面板 VSP/VSN | `kylin.config`：`QRTR`/`QRTR_SMD`/`QCOM_Q6V5_PAS`/`QCOM_SYSMON`/`RPMSG_QCOM_GLINK_SMEM`/`QCOM_Q6V5_ADSP` 全部 `=y` |
| 2 | `hciconfig up` 报 `Operation not supported (95)` | ① `BT_HCIUART_QCA` 是 bool，依赖 tristate 的 `BT_HCIUART(=m)` 时被压成 `n`；② `auto.conf` 未同步导致 `hci_qca.o` 不编译；③ `hci_ldisc.o` 是旧产物（`qca_init()` 被 `#ifdef` 包着）；④ `btqca.c` 设 quirk 但 DT 无 `local-bd-address` → `HCI_UNCONFIGURED` | `0010` + `0011`，并且必须 `make syncconfig` + **全量重编** |
| 3 | GPU 合成 CPU 600%（Mesa 认不出 Adreno 830） | `MSM_PARAM_CHIP_ID` 把 speedbin 或进高 32 位，用户态看到 `0xe844050001` | workflow 的 “Patch the GPU chip id” 步骤去掉那行移位 |
| 4 | 桌面弹窗/面板尺寸错乱 | —— | 非内核问题（Qt 5.12 HiDPI），见下游仓库 |

## 未解决

| 问题 | 现状 | 下一步 |
|---|---|---|
| **麦克风 EIO** | `swr2` 上游默认 `disabled`；`va_macro` 报 `supply vdd-micb not found, using dummy regulator`；ADSP 枚举不到 DMIC → capture graph 建不起来。`amixer` 设 `VA DEC0 MUX`/`VA DMIC MUX0` 无效 | 补 `vdd-micb-supply`（参考上游 `glymur-crd.dtsi`）+ DMIC `pinctrl-0` + `qcom,dmic-sample-rate`。前提是先解决 DTB 交付 |
| **DTB 无法交付** | 见上 | 研究 ABL dtbo 合并规则 |
| **蓝牙平均 28 分钟掉一次** | `Frame reassembly failed (-84)` → `qca_setup` 重下载固件 → 1.3 秒不可用 | `0013` 降波特率（需 DTB 生效）；`hci_qca.c` 的 `qca_get_baudrate_value()` **没有 `case 1500000`**，只能用 `1000000` |

---

## 烧写与回滚

```bash
adb shell "su -c 'dd if=/dev/block/by-name/boot_b of=/data/local/tmp/boot_b.bak bs=1M'"
adb shell "su -c 'dd if=/data/local/tmp/boot-new.img of=/dev/block/by-name/boot_b bs=1M'"
adb shell "su -c 'sync && md5sum /dev/block/by-name/boot_b'"
adb shell "su -c 'reboot'"
```

`boot.img` 必须是 **header v4 + AVB footer**（`--partition_size 100663296`）。手工拼装时：
kernel 从 **offset 4096** 开始，末尾 512 字节是 `vbmeta`（`algo=0`，无签名），最末 64 字节是 `AVBf` footer。

**绝对不要写** `boot_a` / `init_boot_a` / `vendor_boot_a` / `userdata` / `vbmeta` / `persist` / `ipados`，不要改 GPT。

已知能启动的备份（rc2，无内建 DTB）：`boot_b-predtb.img`，md5 `de194ec59ff509a253ef81b2772c1a02`。

---

## 许可

GPL-2.0-only。上游与第三方署名见 `THIRD_PARTY.md` 及各补丁头部。

---

## 文档索引

| 文件 | 什么时候读 |
|---|---|
| **[docs/ISSUES.md](docs/ISSUES.md)** | **接手先读这个** —— 所有踩过的问题，按内核/用户态/构建分类，每条含现象、根因、证据、状态、建议 |
| [docs/REFERENCES.md](docs/REFERENCES.md) | 上游来源清单（版本/提交/贡献），以及哪些是"假来源" |
| [docs/DEVICE-FACTS.md](docs/DEVICE-FACTS.md) | 硬件真值（屏幕/触控/音频/无线/充电/USB-C/分区），全部标注实测或原厂 DTB |
| [docs/USERSPACE-FIXES.md](docs/USERSPACE-FIXES.md) | 麒麟桌面的逐条修复步骤（含命令、脚本位置、是否重启后保持） |
| **[docs/BUILD-ENV.md](docs/BUILD-ENV.md)** | **构建环境** —— Windows/WSL2 怎么弄、交叉编译、资源需求、踩过的坑 |
| [kernel/patches/README.md](kernel/patches/README.md) | 每个补丁的作用与应用注意事项 |
