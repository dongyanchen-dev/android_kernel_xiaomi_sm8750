#!/bin/bash
# 修改 vendor_boot 里的 DTB（本机 DTB 的唯一正确位置）
#
# 用法：
#   ./patch-vendor-boot-dtb.sh                    # 只启用 swr2（默认，已验证）
#   ./patch-vendor-boot-dtb.sh --dump             # 只导出 DTB 到 /tmp/vb.dtb，不写回
#   ./patch-vendor-boot-dtb.sh --restore FILE     # 从备份恢复整个 vendor_boot
#
# 前提：本机 DTB 在 vendor_boot 的 0x175E000，大小 162,406~162,410 字节。
# 详见 docs/DTB-DELIVERY.md

set -euo pipefail

PART=/dev/disk/by-partlabel/vendor_boot_b
DTB_OFF=0x175E000
WORK=/tmp/piano-vb
BAK=/home/kylin/kbuild/vendor_boot_b-stock.img

[ "$(id -u)" -eq 0 ] || { echo "需要 root" >&2; exit 1; }
[ -e "$PART" ] || { echo "找不到 $PART" >&2; exit 1; }

case "${1:-}" in
  --restore)
    [ -f "${2:-}" ] || { echo "用法: $0 --restore <备份镜像>" >&2; exit 1; }
    echo "恢复 vendor_boot_b ← $2"
    dd if="$2" of="$PART" bs=1M
    sync
    echo "完成，重启生效"
    exit 0
    ;;
esac

mkdir -p "$WORK"

# 首次运行自动备份
if [ ! -f "$BAK" ]; then
  echo "== 备份原厂 vendor_boot_b → $BAK"
  dd if="$PART" of="$BAK" bs=1M
fi

echo "== 导出分区"
dd if="$PART" of="$WORK/vb.img" bs=1M

echo "== 提取 DTB @$DTB_OFF"
python3 - "$WORK" "$DTB_OFF" <<'PY'
import struct, sys
work, off = sys.argv[1], int(sys.argv[2], 0)
d = open(f"{work}/vb.img", "rb").read()
sz = struct.unpack_from(">I", d, off + 4)[0]
if d[off:off+4] != b"\xd0\x0d\xfe\xed":
    sys.exit("该偏移不是 FDT")
open(f"{work}/vb.dtb", "wb").write(d[off:off+sz])
print(f"   DTB {sz} 字节")
PY

echo "== 修改 swr2 为 okay"
fdtput -t s "$WORK/vb.dtb" /soc@0/soundwire@7630000 status okay
# dout-ports 必须保持 0（改 1 会让 probe 失败 -75）
fdtput -t x "$WORK/vb.dtb" /soc@0/soundwire@7630000 qcom,dout-ports 0
# max-speed 必须保持 3200000（改 1M 会让固件下载超时 -110）
fdtput -t x "$WORK/vb.dtb" /soc@0/geniqup@8c0000/serial@898000/bluetooth max-speed 0x30d400

if [ "${1:-}" = "--dump" ]; then
  echo "== 仅导出：$WORK/vb.dtb"
  fdtget -t s "$WORK/vb.dtb" /soc@0/soundwire@7630000 status
  exit 0
fi

echo "== 写回（新 DTB 必须 ≤ 原大小）"
python3 - "$WORK" "$DTB_OFF" <<'PY'
import struct, sys
work, off = sys.argv[1], int(sys.argv[2], 0)
d = bytearray(open(f"{work}/vb.img", "rb").read())
sz = struct.unpack_from(">I", d, off + 4)[0]
new = open(f"{work}/vb.dtb", "rb").read()
if len(new) > sz:
    sys.exit(f"新 DTB {len(new)} 大于原 {sz}，需要重排布局，本脚本不处理")
d[off:off+len(new)] = new
d[off+len(new):off+sz] = b"\x00" * (sz - len(new))
open(f"{work}/vb-new.img", "wb").write(bytes(d))
print(f"   写入 {len(new)} 字节，补零 {sz-len(new)} 字节")
PY

echo "== 刷入 vendor_boot_b"
dd if="$WORK/vb-new.img" of="$PART" bs=1M
sync

echo "== 完成。重启后验证："
echo "   sudo cat /proc/device-tree/soc@0/soundwire@7630000/status   # 应为 okay"
echo "== 恢复原厂："
echo "   $0 --restore $BAK"
