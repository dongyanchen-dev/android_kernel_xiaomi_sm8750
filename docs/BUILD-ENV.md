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

好消息：**clang 本身就是交叉编译器**，`make LLVM=1 ARCH=arm64` 在 x86_64
上直接可用，不需要 `aarch64-linux-gnu-gcc` 那一套。

唯一区别是 LLVM 包要下对应宿主架构的：

```
aarch64 宿主 → clang+llvm-17.0.6-aarch64-linux-gnu
x86_64  宿主 → clang+llvm-17.0.6-x86_64-linux-gnu-ubuntu-22.04
```

`scripts/fetch-and-build.sh` 会自动用 `uname -m` 选对目录。

## 从零开始（WSL2）

```powershell
# Windows PowerShell（管理员）
wsl --install -d Ubuntu-24.04
# 重启后设置 Linux 用户名密码
wsl --set-default-version 2
```

```bash
# WSL 里
sudo apt update
sudo apt install -y build-essential bc bison flex libssl-dev libelf-dev \
                    dwarves cpio rsync git python3 device-tree-compiler \
                    kmod xz-utils zstd

# 工具链（约 918 MB 压缩、6.6 GB 解压）
mkdir -p ~/piano/llvm && cd ~/piano/llvm
curl -fL -O https://github.com/llvm/llvm-project/releases/download/llvmorg-17.0.6/clang+llvm-17.0.6-x86_64-linux-gnu-ubuntu-22.04.tar.xz
tar xf clang+llvm-17.0.6-x86_64-linux-gnu-ubuntu-22.04.tar.xz

# 仓库 + 构建
cd ~/piano
git clone <本仓库> piano-kernel
cd piano-kernel
PIANO_WORK=~/piano/work ./scripts/fetch-and-build.sh
```

产物在 `$PIANO_WORK/out/`：`Image`、`sm8750-xiaomi-piano.dtb`、`boot.img`。

## 资源需求

| 项 | 需求 | 说明 |
|---|---|---|
| 磁盘 | **约 20 GB** | 源码 3.7 GB + 编译产物 8-12 GB + 工具链 6.6 GB |
| 内存 | 8 GB 起 | 16 GB 更稳；不够就加 swap |
| 时间 | 首次 30-60 分钟，增量 2-10 分钟 | `-j$(nproc)` |

WSL2 默认磁盘是动态扩展的 vhdx，先把 `%USERPROFILE%\.wslconfig` 配好：

```ini
[wsl2]
memory=12GB
processors=8
swap=8GB
```

然后 `wsl --shutdown` 生效。

## 复制产物到 Windows / 平板

```bash
# WSL 里（产物直接出现在 Windows 资源管理器）
cp -r ~/piano/work/out /mnt/c/Users/<你的用户名>/Desktop/piano-out
```

刷机、`fastboot`、`adb` 那些在 Windows 上跑就行。

## 踩过的坑

| 坑 | 说明 |
|---|---|
| **gcc-10 编出 51 MB 的 Image** | 原版 38.6 MB。刷进去 **boot 失败，ABL 回退 A 槽**。必须 LLVM 17+ |
| **`CONFIG_DEBUG_INFO` 不是主因** | 关掉了还是 51 MB，gcc-10 生成的代码本身就大 |
| **`make olddefconfig` 会吃掉手改的配置** | 尤其 bool 类型的 `=m`（见 ISSUES C1） |
| **磁盘不够会静默失败** | 编译中途 `No space left on device`，日志刷屏容易被忽略 |
| **WSL2 内存不配会 OOM** | 默认给宿主一半内存，`-j` 开太大容易 OOM killer |

## 交叉编译注意事项

1. **不要在 Windows 的 `/mnt/c/` 下构建** —— 跨文件系统 I/O 慢 5-10 倍，
   而且大小写不敏感会让某些内核构建步骤出问题。**把源码放在 WSL 的 `~/` 下**。
2. `make LLVM=1` 会自动设置 `CC=clang LD=ld.lld AR=llvm-ar ...` 全套。
3. 要产出可启动的 boot，还需要 AVB footer —— 见 README 的“烧写与回滚”。
