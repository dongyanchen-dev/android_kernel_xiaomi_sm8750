#!/usr/bin/env bash
# 从零重建 piano 的内核（Kylin GFB 版）。
#
#   bash fetch-and-build.sh <工作目录>
#
# 会做：
#   1. clone yzddmr6/linux-sm8750 固定 commit
#   2. 应用 kernel/patches/0010-0013（板级修复）
#   3. defconfig + 合并 sm8750-*.config 片段 + kernel/configs/kylin.config
#   4. 编译 Image 与 piano DTB
#
# 注意：0001/0002 两个 GPU 补丁不在这里打 —— CI 用
# tools/apply-gpu-reclaim-fixes.py 处理（它带哈希校验）。需要手动加时：
#   python3 tools/apply-gpu-reclaim-fixes.py --kernel-tree <tree>
set -euo pipefail

WORK="${1:-$PWD}"
REPO="$(cd "$(dirname "$0")/.." && pwd)"
PIN="${PIANO_PIN:-1c21cb9895d69c1c5e83ceae68952fedf522644a}"
SRC="$WORK/linux-sm8750-$PIN"

mkdir -p "$WORK"

# ---- 工具链（自动识别宿主架构，clang 本身就是交叉编译器）----
HOST_ARCH="$(uname -m)"        # aarch64 | x86_64
LLVM_VER="17.0.6"
case "$HOST_ARCH" in
  aarch64) LLVM_DIR="clang+llvm-$LLVM_VER-aarch64-linux-gnu" ;;
  x86_64)  LLVM_DIR="clang+llvm-$LLVM_VER-x86_64-linux-gnu-ubuntu-22.04" ;;
  *) echo "!! 未知宿主架构: $HOST_ARCH" >&2; exit 1 ;;
esac

if [ -d "$WORK/llvm/$LLVM_DIR/bin" ]; then
  export PATH="$WORK/llvm/$LLVM_DIR/bin:$PATH"
elif ! command -v clang >/dev/null; then
  echo "!! 找不到 clang；需要 LLVM 17+（clang 10 / gcc 9 编不出可启动的内核）" >&2
  echo "   宿主 $HOST_ARCH 请下载: https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM_VER/$LLVM_DIR.tar.xz" >&2
  echo "   解压到 $WORK/llvm/ 即可" >&2
  exit 1
fi
echo "== 宿主: $HOST_ARCH   工具链: $(clang --version | head -1)"
echo "== 目标: arm64（clang 交叉编译，无需额外交叉工具链）"

# ---- 源码 ----
if [ ! -d "$SRC" ]; then
  echo "== clone linux-sm8750 @ $PIN"
  git clone --filter=blob:none https://github.com/yzddmr6/linux-sm8750.git "$SRC"
  git -C "$SRC" checkout "$PIN"
else
  echo "== 源码已存在: $SRC"
fi

cd "$SRC"

# ---- 板级补丁 ----
for p in "$REPO"/kernel/patches/001*.patch; do
  echo "== apply $(basename "$p")"
  patch -p1 --forward --no-backup-if-mismatch -i "$p"
done

# ---- 配置 ----
echo "== defconfig"
make LLVM=1 ARCH=arm64 defconfig
FRAGS=""
for name in sm8750-netfilter sm8750-peripherals sm8750-waydroid sm8750-snap \
            sm8750-virt piano-diagnostic piano-desktop-diag piano-persistent \
            piano-release; do
  f="arch/arm64/configs/$name.config"
  if [ -f "$f" ]; then FRAGS="$FRAGS $f"; else echo "   (跳过缺失片段 $name)"; fi
done
if [ -n "$FRAGS" ]; then
  echo "== merge fragments:$FRAGS"
  scripts/kconfig/merge_config.sh -m -O . .config $FRAGS
fi
echo "== merge kylin.config"
scripts/kconfig/merge_config.sh -m -O . .config "$REPO/kernel/configs/kylin.config"

echo "== merge piano-desktop-gfb.config"
scripts/kconfig/merge_config.sh -m -O . .config "$REPO/kernel/configs/piano-desktop-gfb.config"
make LLVM=1 ARCH=arm64 olddefconfig
rm -f .scmversion

# ---- 断言 ----
fail=0
chk() {
  v=$(grep -E "^$1=" .config | cut -d= -f2)
  if [ "$v" = "$2" ]; then printf '  OK  %-42s %s\n' "$1" "$v"
  else printf '  BAD %-42s %s (want %s)\n' "$1" "${v:-missing}" "$2"; fail=1; fi
}
echo "== 校验关键项"
chk CONFIG_QRTR y
chk CONFIG_QCOM_Q6V5_PAS y
chk CONFIG_QCOM_PMIC_GLINK y
chk CONFIG_DRM_MSM y
chk CONFIG_BT_HCIUART m
chk CONFIG_BT_HCIUART_SERDEV y
chk CONFIG_BT_HCIUART_QCA y
chk CONFIG_SND_SOC_FS19XX m
# 桌面 + GFB 5.4 兼容层
chk CONFIG_ZSWAP y
chk CONFIG_INPUT_MOUSEDEV y
chk CONFIG_USB_CONFIGFS_F_FS y
chk CONFIG_COMPAT y
[ "$fail" -eq 0 ] || { echo "!! 配置校验失败" >&2; exit 1; }

# ---- 编译 ----
echo "== 编译"
make LLVM=1 ARCH=arm64 -j"$(nproc)" Image
make LLVM=1 ARCH=arm64 qcom/sm8750-xiaomi-piano.dtb || \
  echo "   (DTB 编不出来，跳过；ARM64 也不会内建它)"

echo
echo "== 产物"
ls -lh arch/arm64/boot/Image
ls -lh arch/arm64/boot/dts/qcom/sm8750-xiaomi-piano.dtb 2>/dev/null || true
