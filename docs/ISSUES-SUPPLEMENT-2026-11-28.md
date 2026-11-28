# 问题清单补遗（2026-11-28 实测）

> 本文补充 `docs/ISSUES.md`。凡与原文冲突处，**以本文为准**，因为本文全部来自当日真机实测。
> 主题：DTB 交付路径的真相、内建 DTB 与 rebase 的失败记录、gpio-fix 补丁的坑。

---

## ★ 重要更正：A5「DTB 无法交付」的结论需要改写

原文 A5 说：

> **ARM64 不支持内建 DTB。** `CONFIG_BUILTIN_DTB` 只在 riscv/mips/loongson 存在；
> `drivers/of/Kconfig` 里的 `GENERIC_BUILTIN_DTB` 无 prompt、arm64 不 select。

**这句话只说对了一半。** 实测结果如下。

### 更正 1：`vendor_boot_b` 里**有** DTB，原文说的 `dtb_size = 0` 是读错了字段

原文表格写 `vendor_boot_b` 的 `dtb_size = 0`。实际转储该分区后：

```
magic:        VNDRBOOT
header_ver:   4
page_size:    4096
vendor_ramdisk_size: 24,495,958
FDT 实际位置: 0x175e000  (24,469,504 字节处)
FDT 长度:     162,410 字节
```

**那份 FDT 的内容是：**

| 项 | 值 |
|---|---|
| `model` | `Xiaomi Pad 8 Pro` |
| `compatible` | `xiaomi,piano qcom,sm8750` |
| 顶层节点 | 45 |
| `sound` 节点 | **有**（`xiaomi,piano-sndcard`，`model = "Xiaomi-Pad-8-Pro"`） |
| VA macro | `pinctrl-0 = <dmic01/23/45/67-default-state>`、`qcom,dmic-sample-rate = <2400000>` **都有** |
| 蓝牙 | `qcom,wcn7860-bt`、`max-speed = 0x30d400`、**没有 `firmware-name`** |

所以：

- **DTB 根本不需要内建进 Image**，`vendor_boot_b` 就是它的正确投放位置，而且**已经有一份能工作的**
- 头里的 `dtb_size` 字段是 0，但 FDT 确实存在。**不要用 `dtb_size` 判断有没有 DTB**，要按实际内容找 `d00dfeed` magic
- 原文「DTB 来自 ABL 固件内置、改 DTS 永远不生效」**不成立**。运行时 `/sys/firmware/fdt` 是 758,813 字节的
  `Qualcomm Technologies, Inc. Piano based on SM8750`，而 `vendor_boot_b` 里是 162,410 字节的
  `Xiaomi Pad 8 Pro` —— 两者不同，说明内核实际用的是 vendor_boot 那份（或两者叠加）

### 更正 2：`dtbo_b` 不是空 entry

原文 A5 写 `dtbo_b` 只有 1 个 64 字节空 entry。实际转储（`dtbo_a` 与 `dtbo_b` 的 md5 完全相同 = `824ba689552b256a2e490e595a5803ab`）：

```
header: magic d7b7ab1e, size 706,196
entry 0 @0x20: size = 706,132, 内含完整 FDT
  qcom,board-id    = <262152 0>
  xiaomi,miboard-id = <9 0>
  compatible       = qcom,sun-mtp / qcom,sun / qcom,sunp-mtp / qcom,sunp / qcom,mtp
  fragment@0 .. fragment@127+
```

**这是一个 706KB 的完整 overlay，不是空的。** 之前「塞 dtbo 开不了机」很可能是打包格式问题（overlay 需要按
`dtbo` 表格式：32 字节头 + 每条目 4 字节 magic + 4 字节 size + 32 字节 sha + 4 字节 pad），不是 ABL 不认。

### 更正 3：arm64 的 `GENERIC_BUILTIN_DTB` 可以通过自己加 Kconfig 打开

原文说 arm64 无法内建 DTB。实测：在 `arch/arm64/Kconfig` 里自己加

```kconfig
config BUILTIN_DTB
	bool "Built-in device tree"
	depends on OF
	select GENERIC_BUILTIN_DTB

config BUILTIN_DTB_NAME
	string "Built-in device tree source"
	depends on BUILTIN_DTB
```

然后 `CONFIG_BUILTIN_DTB=y` + `CONFIG_BUILTIN_DTB_NAME="qcom/sm8750-xiaomi-piano"`，
`olddefconfig` **不会**清掉它，`scripts/Makefile.vmlinux` 会生成 `.builtin-dtbs.o`
（148KB，符号 `__dtb_sm8750_xiaomi_piano_begin/end`），`Image` 里能确认多出 2 个 FDT magic。

**但这条路实测开不了机，见下一节。**

---

## 新增 A9 ❌ 内建 DTB：两次尝试都卡在 MI logo

### 实现方式（三处改动）

| 文件 | 改动 |
|---|---|
| `arch/arm64/Kconfig` | 加 `BUILTIN_DTB` / `BUILTIN_DTB_NAME`（见上） |
| `arch/arm64/kernel/head.S` | `__primary_switched` 里，`str_l x21, __fdt_pointer` **之前**把 `x21` 换成内建 DTB 的物理地址 |
| `arch/arm64/mm/init.c` | `free_initmem()` 跳过 `.dtb.init.rodata` 所在的页，否则会被 `POISON_FREE_INITMEM` 投毒 |

`head.S` 的地址换算（此时 MMU 已开，`x0 = __pa(KERNEL_START)`，且 `KERNEL_START == _text`）：

```asm
adr_l	x9, __dtb_sm8750_xiaomi_piano_begin
adr_l	x10, _text
sub	x9, x9, x10			// blob VA -> 相对 _text 的偏移
add	x21, x0, x9			// ... + 物理 _text
```

**另一个坑**：`KERNEL_DTB()` 宏位于 `include/asm-generic/vmlinux.lds.h` 的 `INIT_DATA` 里，
`free_initmem()` 会对整个 `__init` 区间 `free_reserved_area(..., POISON_FREE_INITMEM)` 并 `vunmap_range`。
不处理的话 DTB 会在启动后期被投毒成 0x6b。

### 结果：**两次都卡在小米 MI logo**，无法进系统

| 次数 | 源码树 | Image 大小 | 结果 |
|---|---|---|---|
| 第 1 次 | `knl.tar.gz` 解压的原树（7.4.0-rc2）+ 三处改动 | 38,806,016 | MI logo 卡死 |
| 第 2 次 | CI rebase 树（7.4.0-rc4）+ 三处改动 | 39,469,568 | MI logo 卡死 |

两次 `boot.img` 结构均与能开机的备份逐字段一致（header v4、kernel@4096、末尾 64B `AVBf`、
`orig_image_size` 按新布局重算、cmdline 逐字相同）。

**结论：内建 DTB 在 piano + SM8750P + ABL 上不可用，不要再试这条路。**

---

## 新增 A10 ⚠️ `vendor_boot_b` 才是 DTB 的正确投放位置（未验证的通路）

既然 A5 更正后确认 `vendor_boot_b` 里有一份 162KB 的 `Xiaomi Pad 8 Pro` DTB，正确做法应该是：

1. 反编译 `vendor_boot_b` 里的 FDT 得到 `.dts`（`dtc -I dtb -O dts -f`）
2. 在**这份**上改（蓝牙 `firmware-name`、麦克风需要的属性）
3. 用 `mkbootimg --header_version 4 --vendor_boot ... --dtb <新dtb> --vendor_ramdisk <原ramdisk>`
   重新打包，按分区大小 100,663,296 填充，加 AVB hash footer（`avbtool add_hash_footer --algorithm NONE`）
4. 刷 `vendor_boot_b`

**注意**：`scripts/build-vendor-boot.sh` 的注释里明确警告过——2026-11-23 就是因为「拿产物里的新 DTB
现场拼一份 vendor_boot」把 `vendor_boot_b` 刷坏、连能开机的内核都起不来的。所以**这条通路未经验证，
必须在能随时回滚的前提下试**。

---

## 新增 A11 ❌ rebase 到新基线（rc4）会导致黑屏 + 键盘无响应

### 现象

| 尝试 | 结果 |
|---|---|
| rc4 + 完整 CI 流程（充电栈整体恢复 + GPU 补丁 + 我的 DTS 改动） | 进系统但屏幕全黑、**键盘无响应** |
| rc4 + 只保留 `cpuinfo.c` 一行改动 | 同样黑屏 |

**关键诊断**：**键盘也没反应** → 内核根本没跑到用户空间，问题在早期启动阶段，与 GPU / 渲染 / 桌面无关。

### 之前误判的方向

一开始怀疑是 GPU 渲染、llvmpipe、Xorg 驱动，都是错的。
实际 `Xorg.0.log` 显示这台机器一直是 `fbdev` 驱动 + `llvmpipe`（`Accelerated: no`），
**它本来就不走 GPU 加速路径**，所以 GPU 相关的任何改动都不可能造成「完全黑屏 + 键盘无响应」。

### 根因判断

`1c21cb98` 是 `v7.4-rc2` 上的棵树。CI 的做法是 `git rebase -X theirs --onto <新tag> 7475ea8b <tip>`，
把 528 个提交逐个重放到新基线上。

`-X theirs` 遇到冲突自动取「补丁那边」，会产出**半成品代码**：语法能编过，逻辑是坏的。
实测抓到一个典型例子（见 A12），但**这类半成品可能还有几十处没被发现**。

### 结论

- 想升级基线，必须**人工逐个处理冲突**，不能用 `-X theirs` 一把梭
- 本地从未验证过 rebase 产物能开机。**rc2 原树（不 rebase）是唯一确认能开机的组合**

---

## 新增 A12 ❌ CI 的 GPU chip id 补丁在 rc4 上会破坏 `if` 语句结构

`kernel.yml` 里的「Patch the GPU chip id reported to userspace」用**删除行**的方式改代码：

```python
keep = [l for l in lines if "speedbin) << 32" not in l]
```

rc4 的原始代码是：

```c
case MSM_PARAM_CHIP_ID:
    *value = adreno_gpu->chip_id;
    if (!adreno_gpu->info->revn)
        *value |= ((uint64_t) adreno_gpu->speedbin) << 32;
    return 0;
case MSM_PARAM_MAX_FREQ:
```

删掉中间那行后变成：

```c
case MSM_PARAM_CHIP_ID:
    *value = adreno_gpu->chip_id;
    if (!adreno_gpu->info->revn)
    return 0;                          // ← return 成了 if 的语句体！
case MSM_PARAM_MAX_FREQ:               // ← revn != 0 时直接掉进这个分支
```

**后果**：`MSM_PARAM_CHIP_ID`（枚举 2）返回了 `MAX_FREQ` 的值，Mesa 拿到错误 ID 后放弃硬件加速。

**修复**（要么改成无条件 `return 0`，要么保留 `if` 结构）：

```c
case MSM_PARAM_CHIP_ID:
    *value = adreno_gpu->chip_id;
    return 0;
```

**教训**：任何「按行删除」式的源码补丁，删完必须检查 `if`/`for`/`while` 的语句体是否被掏空。
`git diff` 看不出问题（缩进仍然是合法的 C），必须肉眼看上下文。

---

## 新增 A13 ⚠️ `make modules` 失败会导致下一次编译「假成功」

### 现象

`make -j8 Image modules dtbs` 失败后，直接再跑一次 `make Image`，**5 分钟就返回 `RC=0`**，
产物只有 17.6 MB（正常 38-39 MB），`FIND *.o | wc -l` 只有 2129 个（正常 9700+）。

### 原因

失败的那次留下了不完整的 `.o` / `vmlinux.a`，`make` 认为依赖已满足，只做了
`COPY vmlinux.a → MODPOST → OBJCOPY`，**没有任何真正的编译**。

### 判断方法（必须每次都查）

```bash
grep -c "^  CC "  build.log          # 全量应 > 9000
find <tree> -name '*.o' | wc -l      # 全量应 > 9700
stat -c%s arch/arm64/boot/Image      # 应在 38-40 MB
```

三项都对不上就是假成功。

### 预防

清理时**必须 `rm -rf` 输出目录**，不能只 `make clean`。用 `O=` 外置构建目录更容易清干净。

---

## 新增 A14 ⚠️ `CONFIG_GUNYAH=y` 在 rc4 上编不过

```
drivers/virt/gunyah/vm_mgr.c:70:  error: call to undeclared function 'module_refcount'
drivers/virt/gunyah/vm_mgr.h:215: error: too few arguments to function call, expected 2, have 1
```

`module_refcount()` 只在 `#ifdef CONFIG_MODULE_UNLOAD` 里声明，而配置片段没有开它。
这个驱动来自 `arch/arm64/configs/sm8750-virt.config`（`CONFIG_GUNYAH=m` 等）。

**piano 用不到 Gunyah 虚拟化**，直接关掉：

```bash
scripts/config --file .config -d GUNYAH -d GUNYAH_HYPERCALLS -d GUNYAH_TIMER \
  -d GUNYAH_PLATFORM_HOOKS -d GUNYAH_IRQFD -d GUNYAH_IOEVENTFD
```

反过来，**之前的 rc2 能开机内核里 `CONFIG_GUNYAH` 根本不存在**，所以这也是一条「CI 配置和目标设备不匹配」的线索。

---

## 新增 A15 ⚠️ `apply-gpu-reclaim-fixes.py` 在 Python 3.8 上直接崩

```
AttributeError: 'PosixPath' object has no attribute 'is_relative_to'
```

`Path.is_relative_to()` 是 Python 3.9+ 才有的。平板上是 Python 3.8.2。

**临时办法**（不改原脚本，复制一份加 shim）：

```python
import pathlib
if not hasattr(pathlib.Path, "is_relative_to"):
    def _is_relative_to(self, other):
        try:
            self.relative_to(other); return True
        except ValueError:
            return False
    pathlib.Path.is_relative_to = _is_relative_to
```

另外它默认按脚本位置推算 manifest 路径，必须显式传 `--manifest`：

```bash
python3 tools/apply-gpu-reclaim-fixes.py \
  --kernel-tree . \
  --manifest kernel/patches/gpu-reclaim-fixes.json \
  --report out/gpu-fixes.json
```

---

## 新增 A16 ⚠️ `journald Storage=volatile`，崩溃日志全丢

排查黑屏时最大的障碍：`/etc/systemd/journald.conf` 是 `Storage=volatile`，**日志只在内存里，重启就没了**。
`pstore` / `ramoops` 虽然注册了（`ramoops@a3500000`，4 MB），但空着说明那次不是 panic。

### 排查前必须先打开持久化

```ini
# /etc/systemd/journald.conf
[Journal]
Storage=persistent
SystemMaxUse=2G
SystemKeepFree=3G
MaxRetentionSec=1month
```

```bash
sudo mkdir -p /var/log/journal
sudo systemctl restart systemd-journald
```

**否则任何「能开机但看不到画面」的问题都没法查。**

### 另一个判断手段

```bash
sudo ls -la /sys/fs/pstore/          # 有内容 = kernel panic
```

pstore 空 + 屏幕黑 + **键盘无响应** = 内核在早期就停了（不是渲染问题）。

---

## 新增 A17 ⚠️ 排查黑屏时的推荐流程

按这个顺序，能省掉大量弯路：

1. **看键盘灯 / 按 Caps Lock 有没有反应** —— 有反应说明内核活着、只是没输出；没反应说明内核早期就挂了
2. `sudo ls /sys/fs/pstore/` —— 有内容就是 panic
3. SSH 能不能进 —— 能进就是显示层问题，不能进就是内核层问题
4. `sudo journalctl -b -1 -p err` —— 上一次启动的错误（需要 A16 的持久化）
5. 临时切命令行启动，排除桌面/Xorg/GPU：
   ```bash
   sudo systemctl set-default multi-user.target
   sudo systemctl disable lightdm        # 注意：会删掉 display-manager.service 链接
   ```
   **恢复时**要重建链接：
   ```bash
   sudo ln -sf /lib/systemd/system/lightdm.service /etc/systemd/system/display-manager.service
   sudo systemctl set-default graphical.target
   ```

---

## 对 `docs/ISSUES.md` 已有条目的修正补充

| 条目 | 补充 |
|---|---|
| **A3** 蓝牙每 ~28 分钟断一次 | 已确认根因不是波特率。这台机器的原厂是 **`OS4.0.6.0.XPCCNXM`（HyperOS 4）**，属于 **BRAHMA/PEACH** 代际，不是 303 机器的 GANGES。vendor_boot 里的 DTB 写的是 `qcom,wcn7860-bt` + `max-speed=3.2M` + **无 `firmware-name`**，于是加载通用的 `qca/gngbtnv20.bin`。参考 `yzddmr6/xiaomipad-8pro-mainline` issue #27：同代机器换成 `firmware-name = "brhbtnv20.b2e", "brhbtfw20.tlv"` 后恢复正常（对应症状原文：「能搜到的设备很少、蓝牙鼠标连上几秒就断」）。**注意驱动会自动加 `qca/` 前缀，DTS 里不要写。** BRAHMA 固件在 `armbian/firmware` 仓库（PR #143）里有全套 |
| **A4** 麦克风 EIO | vendor_boot 的 DTB 里 DMIC 的 4 组 `pinctrl-0` 和 `qcom,dmic-sample-rate = <2400000>` **都已经有了**，所以「补 DMIC pinctrl」不是缺项。`supply vdd-micb not found, using dummy regulator` 是正常告警（**原厂 5.4 的 DTB 里也没有 `vdd-micb`**）。录音失败时 **dmesg 里一条音频相关错误都没有**，说明 EIO 来自 ADSP 内部的 VA capture graph，不是内核日志能看到的层面 |
| **A5** DTB 无法交付 | 见本文开头三条更正 |
| **A7** Mesa 认不出 Adreno 830 | 实测 `glxinfo -B` 显示 `Vendor: VMware, Inc.` / `Device: llvmpipe` / `Accelerated: no`，Xorg 加载的是 `fbdev_drv.so` 而不是配置里的 `modesetting`（`(WW) Falling back to old probe method for fbdev`）。**所以这台机器一直没有走 GPU 加速**，桌面卡顿是软件渲染导致的。另外 `MSM_PARAM_CHIP_ID` 补丁有 A12 那个 bug |
| **A8** Image 没带改动 | 补充：`btqca` 在当前系统里是 **out-of-tree 模块**（`btqca: loading out-of-tree module taints kernel`），而内核配置里 `CONFIG_BT_HCIUART_QCA is not set`。所以蓝牙能用完全靠那个手工 `insmod` 的 `.ko`，与 Image 无关。要固化的正确做法是把 `CONFIG_BT_HCIUART=y` + `CONFIG_BT_HCIUART_QCA=y` 一起编进去（`BT_HCIUART=m` 时 QCA 跟着进模块，不会进 Image） |
| **C5** 全量约 40 分钟 | 实测本机 8 核全量 **约 14 分钟**（9744 个 `.o`，1573 个 `.ko`）。GitHub Actions `ubuntu-24.04-arm` 上同一次构建是 **111.7 分钟**（其中 `Build Image, DTB and modules` 占 98.2 分钟）。两者差这么多是因为 CI 开了 ccache 且 runner 更慢；**本地 14 分钟是正常的，不要以为是假成功**——判断真假看 A13 那三项指标 |
| **C8/C9** AVB footer | 补充实测细节：AVB footer 标准布局是 `+0 magic(4) + ver_major(4) + ver_minor(4)`，`original_image_size` 在 **+12**、`vbmeta_offset` 在 **+20**、`vbmeta_size` 在 **+28**。按 `+8`/`+16` 解析会得到垃圾值（`0x24d400000000000` 这种）。`vbmeta` 区在能开机的镜像里是**全零 512 字节**，不需要从模板搬内容 |

---

## 建议的下一步（按风险排序）

1. **先固化一个「只加 cpuinfo 一行」的 rc2 原树构建**，验证本地编译链路 + 打包 + 刷机全流程能跑通。
   这是唯一确认能开机的组合，应该先复现它。
2. 蓝牙：改 `vendor_boot_b` 里的 DTB 加 `firmware-name`，重新打包 `vendor_boot`（A10，需可回滚）
3. 麦克风：需要抓 ADSP 侧日志（`adsp.mdt` 的 VA capture graph），内核日志看不到
4. 弹窗位置（B7）：`ukui-panel` 的 `GetPrimaryScreenGeometry` 返回逻辑尺寸 1600，需要在 5 个消费者或 panel 本身里修
5. **不要**再用 `rebase -X theirs` 升基线
