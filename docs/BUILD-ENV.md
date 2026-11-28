# 构建环境

## 结论：Windows 可以用，但要走 WSL2

原生 Windows 编不了 Linux 内核（依赖 POSIX 工具链、大小写敏感文件系统、
`make` / `perl` / `bc` / `dwarves` 等）。WSL2 就是完整 Linux，完全够用。

| 宿主 | 可行性 | 备注 |
|---|---|---|
| **WSL2（Ubuntu 22.04 / 24.04）** | ✅ 推荐 | `wsl --install` 一条命令；比原生 Linux 慢 10-20% |
| 原生 Linux（x86_64 或 aarch64） | ✅ 最好 | 无虚拟化开销 |
| Docker Desktop | ✅ 可以 | 挂载卷有性能损失 |
| 原生 Windows | ❌ | 不建议 |

## 这是交叉编译

平板上是 **aarch64 原生编**；x86_64 机器上是 **交叉编 aarch64**。

**clang 本身就是交叉编译器**，`make LLVM=1 ARCH=arm64` 在 x86_64 上直接可用，
不需要 `aarch64-linux-gnu-gcc` 那一套。

唯一区别是 LLVM 包要下对应宿主架构的：

```
aarch64 宿主 → clang+llvm-18.1.8-aarch64-linux-gnu        （1002 MB 压缩 / 6.6 GB 解压）
x86_64  宿主 → clang+llvm-18.1.8-x86_64-linux-gnu-ubuntu-22.04
```

`scripts/fetch-and-build.sh` 用 `uname -m` 自动选对目录。

---

# 工具链版本核对（实测）

内核要求来自 `Documentation/process/changes.rst`。
下表是 **麒麟 GFB V10 上实测** 的对照，2026-11-29 验证。

| 工具 | 内核要求 | 麒麟 GFB 自带 | 处理后 | 状态 |
|---|---|---|---|---|
| **Clang/LLVM** | **17.0.1** | clang **10.0.0** | `clang+llvm-18.1.8-aarch64` | ✅ 已升级 |
| **Python** | **3.9.x** | **3.8.2** | 装 `python3.9` (3.9.5)，构建时 `PYTHON3=python3.9` | ✅ 已补齐 |
| bash | 4.2 | 5.0 | — | ✅ |
| binutils | 2.30 | 2.34 | — | ✅ |
| bison | 2.0 | 3.5.1 | — | ✅ |
| flex | 2.5.35 | 2.6.4 | — | ✅ |
| GNU make | 4.0 | 4.2.1 | — | ✅ |
| GNU C (gcc) | 8.1 | 9.3.0 | — | ✅ |
| pahole | 1.26（仅 BTF 需要） | 未安装（源自带 1.15，太老） | **从源码编 1.26**，`CONFIG_PAHOLE_VERSION=126` | ✅ 已补齐 |
| libelf | 0.8.13 | 0.176 | — | ✅ |
| kmod | 13 | 27 | — | ✅ |
| perl | 5.10 | 5.30.0 | — | ✅ |

## 两个曾导致失败的坑

### 1. gcc-10 编出的 Image 是 51 MB，刷进去开不了机

```
gcc-10         → 51.0 MB   ❌ boot 失败，ABL 回退 A 槽
LLVM 17        → 41.0 MB   （未单独验证）
clang 18.1.8   → 40.7 MB   ✅ 本次验证
原版 GH CI     → 38.6 MB   ✅ 已实测能启动
```

关掉 `CONFIG_DEBUG_INFO` 也不能把 gcc-10 的 51 MB 降下来——
是编译器生成的代码本身就大，不是调试信息。

**必须 clang 17+ / gcc 11+。**

### 2. `olddefconfig` 会静默吃掉手改的配置

尤其 bool 类型被写成 `=m`：

```ini
CONFIG_BT_HCIUART_SERDEV=m    ← bool，=m 无效
CONFIG_BT_HCIUART_QCA=m       ← 依赖没满足，被强制 n
```

结果是 `hci_qca.o` 根本不编译，蓝牙起不来。
正确写法见 `kernel/configs/kylin.config`，改完必须
`grep` 确认 `.config` 里真的变成了 `=y`。

---

# 从零开始（WSL2）

```powershell
# Windows PowerShell（管理员）
wsl --install -d Ubuntu-24.04
wsl --set-default-version 2
```

```bash
sudo apt update
sudo apt install -y build-essential bc bison flex libssl-dev libelf-dev \
                    dwarves cpio rsync git python3 device-tree-compiler \
                    kmod xz-utils zstd

# 工具链
mkdir -p ~/piano/llvm && cd ~/piano/llvm
curl -fL -O https://github.com/llvm/llvm-project/releases/download/llvmorg-18.1.8/clang+llvm-18.1.8-x86_64-linux-gnu-ubuntu-22.04.tar.xz
tar xf clang+llvm-18.1.8-x86_64-linux-gnu-ubuntu-22.04.tar.xz

# 构建
cd ~/piano && git clone <本仓库> piano-kernel && cd piano-kernel
PIANO_WORK=~/piano/work ./scripts/fetch-and-build.sh
```

产物在 `$PIANO_WORK/out/`：`Image`、`sm8750-xiaomi-piano.dtb`、`boot.img`。

---

# 在麒麟 GFB 平板本机构建（备用路径）

```bash
# 1. 工具链
mkdir -p ~/llvm && cd ~/llvm
curl -fL -O https://github.com/llvm/llvm-project/releases/download/llvmorg-18.1.8/clang+llvm-18.1.8-aarch64-linux-gnu.tar.xz
tar xf clang+llvm-18.1.8-aarch64-linux-gnu.tar.xz

# 2. Python 3.9（GFB 自带 3.8.2，不满足内核要求）
sudo apt install -y python3.9

# 3. 构建（脚本已内置 PYTHON3=python3.9 和 PATH）
cd ~/kbuild/_repo && sh build-piano.sh
```

**实测结果（2026-11-29）**：

```
clang version 18.1.8
Python 3.9.5
Image:  40.7 MB      ← 健康（GH CI 38.6 MB 对应版）
DTB:    145 KB
kernel: 7.4.0-rc2-piano9
6 个补丁全部应用成功
CONFIG_BT_HCIUART_QCA=y  ✅
CONFIG_QRTR=y            ✅
CONFIG_ZSWAP             ✅
```

---

# 资源需求

| 项 | 需求 | 说明 |
|---|---|---|
| 磁盘 | **约 20 GB** | 源码 3.7 GB + 编译产物 8-12 GB + 工具链 6.6 GB |
| 内存 | 8 GB 起 | 16 GB 更稳；不够就加 swap |
| 时间 | 首次 30-60 分钟，增量 2-10 分钟 | `-j$(nproc)` |

WSL2 先配 `%USERPROFILE%\.wslconfig`：

```ini
[wsl2]
memory=12GB
processors=8
swap=8GB
```

然后 `wsl --shutdown` 生效。

---

# 注意事项

1. **不要在 Windows 的 `/mnt/c/` 下构建** —— 跨文件系统 I/O 慢 5-10 倍，
   大小写不敏感还会让部分构建步骤出错。**源码放 WSL 的 `~/` 下**。
2. `make LLVM=1` 会自动设置 `CC=clang LD=ld.lld AR=llvm-ar ...` 全套。
3. 要产出可启动的 boot，还需要 AVB footer —— 见 README 的“烧写与回滚”。
4. **改内核配置后必须验证**：`grep -q '^CONFIG_XXX=y' .config`
   —— `olddefconfig` 静默丢配置是最容易踩的坑。
