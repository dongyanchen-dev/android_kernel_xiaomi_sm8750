#!/bin/sh
# 在平板上用 clang 18 构建 piano 内核
set -e

S="${S:-$HOME/kbuild/linux-sm8750-1c21cb9895d69c1c5e83ceae68952fedf522644a}"
R="${R:-$HOME/kbuild/_repo}"
L="${L:-$HOME/llvm/clang+llvm-18.1.8-aarch64-linux-gnu}"

export PATH="$L/bin:$PATH"
cd "$S"

echo "== 工具链 =="
clang --version | head -1
ld.lld --version 2>/dev/null | head -1

echo ""
echo "== 1. 应用 4 处源码改动 =="
for p in 0010-bt-hciuart-qca-allow-modular-uart \
         0011-btqca-do-not-force-bdaddr-property \
         0012-arm64-cpuinfo-export-hardware-line \
         0013-dts-piano-max-speed-and-swr2; do
    if patch -p1 --forward --dry-run < "$R/$p.patch" >/dev/null 2>&1; then
        patch -p1 --forward < "$R/$p.patch" >/dev/null
        echo "  ✅ $p"
    else
        echo "  ⏭  $p（已应用或冲突）"
        patch -p1 --dry-run < "$R/$p.patch" 2>&1 | head -3
    fi
done

echo ""
echo "== 2. 应用 GPU 补丁（0001/0002）=="
for p in 0001-msm-signal-completed-hw-fences 0002-msm-block-active-reclaim-only-in-kswapd; do
    if patch -p1 --forward --dry-run < "$R/$p.patch" >/dev/null 2>&1; then
        patch -p1 --forward < "$R/$p.patch" >/dev/null
        echo "  ✅ $p"
    else
        echo "  ⏭  $p（已应用或冲突）"
    fi
done

echo ""
echo "== 3. 生成配置 =="
make LLVM=1 ARCH=arm64 defconfig >/dev/null 2>&1
scripts/kconfig/merge_config.sh -m -O . .config "$R/kylin.config" "$R/piano-desktop-gfb.config" >/dev/null 2>&1 || true
make LLVM=1 ARCH=arm64 olddefconfig >/dev/null 2>&1
echo "  行数: $(wc -l < .config)"
grep -q '^CONFIG_BT_HCIUART_QCA=y' .config && echo "  ✅ BT_HCIUART_QCA=y" || echo "  ❌ BT_HCIUART_QCA 未生效"
grep -q '^CONFIG_QRTR=y' .config && echo "  ✅ QRTR=y" || echo "  ❌ QRTR"
grep -q '^CONFIG_ZSWAP' .config && echo "  ✅ ZSWAP" || echo "  ⚠ ZSWAP"

echo ""
echo "== 4. 编译 Image + DTB =="
make LLVM=1 ARCH=arm64 -j"$(nproc)" Image
make LLVM=1 ARCH=arm64 qcom/sm8750-xiaomi-piano.dtb

echo ""
echo "== 5. 产物 =="
ls -lh arch/arm64/boot/Image
ls -lh arch/arm64/boot/dts/qcom/sm8750-xiaomi-piano.dtb
make -s LLVM=1 ARCH=arm64 kernelrelease

echo ""
echo "BUILD_OK"
