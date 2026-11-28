#!/usr/bin/env python3
"""
把 kylin 分支的内核改动重新施加到上游源码树上。

用法:  apply-kylin-changes.py <内核源码树>

四处改动：
  1. drivers/bluetooth/Kconfig          QCA 只依赖 BT_HCIUART_SERDEV（drop tristate 依赖）
  2. drivers/bluetooth/btqca.c          不再强制 HCI_QUIRK_USE_BDADDR_PROPERTY
  3. arch/arm64/kernel/cpuinfo.c        输出 Hardware 行（UKUI 的 CPU 页读这个）
  4. sm8750-xiaomi-piano.dts            max-speed 3.2M→1M、启用 swr2
幂等：重复运行不会叠加改动。
"""
import sys, pathlib

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else '.')
changed, skipped = [], []
T = '\t'

# ---------- 1. Kconfig ----------
p = root / 'drivers/bluetooth/Kconfig'
t = p.read_text()
i = t.index('config BT_HCIUART_QCA')
j = t.index('\nconfig ', i + 1)
block = t[i:j]
if '\tdepends on BT_HCIUART\n' in block:
    block = block.replace('\tdepends on BT_HCIUART\n', '', 1)
    t = t[:i] + block + t[j:]
    p.write_text(t)
    changed.append('Kconfig: drop "depends on BT_HCIUART" from BT_HCIUART_QCA')
else:
    skipped.append('Kconfig')

# ---------- 2. btqca.c ----------
p = root / 'drivers/bluetooth/btqca.c'
t = p.read_text()
old = ('\tif (!bacmp(&bda->bdaddr, &config->bdaddr))\n'
       '\t\thci_set_quirk(hdev, HCI_QUIRK_USE_BDADDR_PROPERTY);\n')
if old in t:
    t = t.replace(old,
                  '\t/*\n'
                  '\t * piano: do NOT force HCI_QUIRK_USE_BDADDR_PROPERTY here.\n'
                  '\t * The firmware reports a valid address, but this quirk makes\n'
                  '\t * hci_core expect local-bd-address in DT (absent on this\n'
                  '\t * board), so the device is marked HCI_UNCONFIGURED and\n'
                  '\t * hciconfig up fails with EOPNOTSUPP (95).\n'
                  '\t */\n', 1)
    p.write_text(t)
    changed.append('btqca.c: drop HCI_QUIRK_USE_BDADDR_PROPERTY')
else:
    skipped.append('btqca.c')

# ---------- 3. cpuinfo.c ----------
p = root / 'arch/arm64/kernel/cpuinfo.c'
t = p.read_text()
if 'Hardware\\t:' in t:
    skipped.append('cpuinfo.c')
else:
    i = t.index('static int c_show(')
    j = t.index('\n\treturn 0;\n}', i)
    ins = ('\n'
           '\t/* piano: ukui-control-center parses this line for the CPU name.\n'
           '\t * ARM64 has no "model name" and no "Hardware" by default, so the\n'
           '\t * settings panel shows "Unknown". */\n'
           '\tseq_printf(m, "Hardware\\t: %s\\n", "Xiaomi Pad 8 Pro (SM8750)");')
    t = t[:j] + ins + t[j:]
    p.write_text(t)
    changed.append('cpuinfo.c: add Hardware line')

# ---------- 4. DTS ----------
p = root / 'arch/arm64/boot/dts/qcom/sm8750-xiaomi-piano.dts'
t = p.read_text()
if 'max-speed = <1000000>' in t:
    skipped.append('dts max-speed')
else:
    if 'max-speed = <3200000>;' not in t:
        print('!! DTS 里找不到 max-speed = <3200000>;')
    t = t.replace('max-speed = <3200000>;', 'max-speed = <1000000>;', 1)
    changed.append('dts: max-speed 3200000 -> 1000000')
if '&swr2' in t:
    skipped.append('dts swr2')
else:
    t = t.rstrip('\n') + ('\n\n'
        '/*\n'
        ' * piano: enable the VA-macro SoundWire controller.\n'
        ' * Upstream leaves swr2 disabled; without it the ADSP cannot enumerate\n'
        ' * the DMIC endpoints and arecord on hw:0,2 fails with -EIO.\n'
        ' * NOTE: this only takes effect if the DTB actually reaches the kernel;\n'
        ' * ARM64 has no CONFIG_BUILTIN_DTB and ABL ignores boot.img dtb fields.\n'
        ' */\n'
        '&swr2 {\n'
        '\tstatus = "okay";\n'
        '};\n')
    changed.append('dts: enable &swr2')
p.write_text(t)

print('=== 已改动 ===')
for c in changed:  print('  +', c)
if not changed:    print('  （无，已是目标状态）')
print('=== 已跳过（本来就对）===')
for s in skipped:  print('  =', s)
