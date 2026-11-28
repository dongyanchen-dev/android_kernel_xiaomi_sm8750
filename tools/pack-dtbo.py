#!/usr/bin/env python3
"""
把编译好的 DTB 打包成 Android DTBO 格式（用于刷入 dtbo_b）

DTBO 格式（全部 big-endian）：
  header (32 bytes):
    0x00 magic        0xd7b7ab1e
    0x04 total_size
    0x08 header_size  32
    0x0c entry_size   32
    0x10 entry_count
    0x14 entries_offset 32
    0x18 page_size    4096
    0x1c version      0
  entries (entry_count × 32):
    0x00 dtb_offset  (相对文件起点)
    0x04 dtb_size
    0x08 dtb_id
    0x0c..0x20 pad
  dtb payload (page aligned)
"""
import struct, sys

PAGE = 4096
SRC = "/tmp/piano-overlay.dtbo"                 # 编译好的 sm8750-xiaomi-piano.dtb
OUT = "/tmp/piano-overlay.img"
PART_SIZE = 25165824                 # dtbo_b 分区 24 MiB

HDR_SIZE = 32
ENTRY_SIZE = 32

def pad(b, page=PAGE):
    r = len(b) % page
    return b if r == 0 else b + b"\0" * (page - r)

def main():
    dtb = open(SRC, "rb").read()
    assert dtb[:4] == b"\xd0\x0d\xfe\xed", f"不是有效 DTB: {dtb[:4].hex()}"
    print(f"DTB  {len(dtb)} bytes, magic ok")

    # 数据区从第一个 page 开始
    data_off = PAGE
    total_size = data_off + len(pad(dtb))

    # header
    hdr = struct.pack(">7I",
        0xd7b7ab1e,      # magic
        total_size,      # total_size
        HDR_SIZE,        # header_size
        ENTRY_SIZE,      # entry_size
        1,               # entry_count
        HDR_SIZE,        # entries_offset
        PAGE,            # page_size
    ) + struct.pack(">I", 0)      # version
    hdr = hdr.ljust(HDR_SIZE, b"\0")

    # entry
    ent = struct.pack(">3I", data_off, len(dtb), 0)
    ent = ent.ljust(ENTRY_SIZE, b"\0")

    body = bytearray()
    body += hdr
    body += ent
    body += b"\0" * (data_off - len(body))
    body += pad(dtb)

    # 填满分区
    if len(body) < PART_SIZE:
        body += b"\0" * (PART_SIZE - len(body))
    else:
        raise SystemExit(f"内容超过分区: {len(body)} > {PART_SIZE}")

    open(OUT, "wb").write(body)

    print(f"输出 {OUT}")
    print(f"  magic      0x{0xd7b7ab1e:08x}")
    print(f"  total_size {total_size}")
    print(f"  dtb @0x{data_off:x}, size {len(dtb)}")
    print(f"  分区填充至 {len(body)}")

if __name__ == "__main__":
    main()
