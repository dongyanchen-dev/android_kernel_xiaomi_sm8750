#!/usr/bin/env python3
"""
piano boot.img 打包（boot header v4 + 内嵌 DTB + AVB footer）

背景：
  ARM64 主线内核不支持 CONFIG_BUILTIN_DTB（GENERIC_BUILTIN_DTB 由 arch select，
  arm64 不 select）。所以 DTB 必须在 boot.img 里，用 header v2+ 的
  dtb_size(0x6f4) / dtb_addr(0x6f8) 字段。

布局（Android boot image v4）：
  [header (1 page)] [kernel] [ramdisk] [second] [recovery_dtbo] [DTB] [signature]

AVB：
  复用模板 boot-nk.img 的 vbmeta(512B, algo=0)，但必须把
  footer 的 orig_image_size / vbmeta_offset 重新算。
"""
import struct, sys, os

PAGE = 4096
TEMPLATE = "/home/kylin/kbuild/boot-nk.img"
OUT = "/tmp/boot-dtb.img"
PART_SIZE = 100663296          # boot_b 分区 96 MiB
DTB_ADDR = 0x1F00000           # Android 常见 dtb 加载地址

def pad(b, page=PAGE):
    r = len(b) % page
    return b if r == 0 else b + b"\0" * (page - r)

def main():
    S = "/home/kylin/kbuild/linux-sm8750-1c21cb9895d69c1c5e83ceae68952fedf522644a"
    kernel = open(f"{S}/arch/arm64/boot/Image", "rb").read()
    dtb    = open(f"{S}/arch/arm64/boot/dts/qcom/sm8750-xiaomi-piano.dtb", "rb").read()
    tmpl   = open(TEMPLATE, "rb").read()

    print(f"template      : {len(tmpl)} bytes")
    print(f"new kernel    : {len(kernel)} bytes ({len(kernel)/1024/1024:.1f} MB)")
    print(f"new dtb       : {len(dtb)} bytes")

    # 模板 footer / vbmeta
    foot = tmpl[-64:]
    assert foot[0:4] == b"AVBf", f"模板 footer magic 错误: {foot[0:4]}"
    maj, mnr = struct.unpack(">II", foot[4:12])
    orig, voff, vsize = struct.unpack(">QQQ", foot[12:36])
    print(f"template AVB  : ver={maj}.{mnr} orig={orig} vbmeta@{voff} size={vsize}")
    vbmeta = tmpl[voff:voff+vsize]
    assert vbmeta[0:4] == b"AVB0", "vbmeta magic 错误"

    # 构造 header（沿用模板，改尺寸字段）
    hdr = bytearray(tmpl[:PAGE])
    struct.pack_into("<I", hdr, 8,  len(kernel))     # kernel_size
    struct.pack_into("<I", hdr, 0x10, 0)             # ramdisk_size = 0
    struct.pack_into("<I", hdr, 0x18, 0)             # second_size = 0
    struct.pack_into("<I", hdr, 0x6f4, len(dtb))     # dtb_size
    struct.pack_into("<Q", hdr, 0x6f8, DTB_ADDR)     # dtb_addr

    # 拼装：header + kernel + dtb（ramdisk/second/recovery_dtbo 都是 0）
    body = bytearray()
    body += hdr
    body += pad(kernel)
    body += pad(dtb)

    new_voff  = len(body)
    new_orig  = new_voff + vsize

    # 重新写 footer
    nf = bytearray(foot)
    struct.pack_into(">QQQ", nf, 12, new_orig, new_voff, vsize)

    body += vbmeta
    body += b"\0" * (PART_SIZE - len(body) - 64)
    body += nf

    assert len(body) == PART_SIZE, f"大小不对: {len(body)}"
    open(OUT, "wb").write(body)

    print(f"\n输出 {OUT}")
    print(f"  kernel@{PAGE}")
    print(f"  dtb@0x{PAGE + len(pad(kernel)):x}  ({len(dtb)} bytes)  addr=0x{DTB_ADDR:x}")
    print(f"  vbmeta@0x{new_voff:x}  orig_image_size={new_orig}")
    print(f"  total={len(body)}")

if __name__ == "__main__":
    main()
