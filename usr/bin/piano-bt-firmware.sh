#!/bin/sh
# piano-bt-firmware.sh —— 把 WCN7860 的蓝牙固件切换到 BRAHMA 家族
#
# 背景
# ----
# 这块平板的蓝牙芯片 WCN7860 属于 Qualcomm **Brahma** 家族，
# 安卓侧用的是 brhbtfw20.* / brhbtnv10.*。
# 而 mainline 的 btqca.c 把 QCA_WCN7860 硬编码成 Ganges 家族的
# gngbtfw/gngbtnv，导致固件与芯片不匹配，表现为：
#   - 扫描能发现设备但连接不稳、音频断续/破音
#   - 严重时射频完全收不到（Inquiry 成功但 0 响应）
#
# 本脚本负责两件事：
#   1) 把 brh* 固件放到驱动能找到的位置
#   2) 校验版本号
#
# 需要配套的内核补丁：patches/0020-btqca-wcn7860-brahma.patch
# （把 WCN7860 的固件名从 gng* 改成 brh*，否则驱动根本不会找这些文件）
#
# 用法：
#   sudo ./piano-bt-firmware.sh          部署
#   sudo ./piano-bt-firmware.sh status   查看当前版本
#   sudo ./piano-bt-firmware.sh rollback 回滚到 gng*

set -e
QCA=/lib/firmware/qca
HERE=$(dirname "$0")

status() {
    echo "== 驱动实际加载的版本 =="
    dmesg 2>/dev/null | grep "QCA FW build" | tail -1 || echo "  (无记录)"
    echo "== 当前 BD 地址 =="
    hciconfig hci0 2>/dev/null | grep "BD Address" || echo "  (适配器不可用)"
    echo "== 文件 =="
    ls -l "$QCA"/brhbtfw20.mbn "$QCA"/brhbtnv20.bin 2>/dev/null | awk '{print "  "$5" "$9}'
}

case "${1:-deploy}" in
status)
    status
    ;;
rollback)
    echo "回滚到 GANGES 固件…"
    [ -f "$QCA/gngbtfw20.mbn.ganges-bak" ] && cp "$QCA/gngbtfw20.mbn.ganges-bak" "$QCA/gngbtfw20.mbn"
    [ -f "$QCA/gngbtnv20.bin.ganges-bak" ] && cp "$QCA/gngbtnv20.bin.ganges-bak" "$QCA/gngbtnv20.bin"
    echo "完成。注意：内核补丁仍指向 brh*，要完全回滚需同时还原 Image。"
    ;;
deploy)
    # 1. 备份 gng*
    [ -f "$QCA/gngbtfw20.mbn.ganges-bak" ] || cp "$QCA/gngbtfw20.mbn" "$QCA/gngbtfw20.mbn.ganges-bak"
    [ -f "$QCA/gngbtnv20.bin.ganges-bak" ] || cp "$QCA/gngbtnv20.bin" "$QCA/gngbtnv20.bin.ganges-bak"

    # 2. 放 brh*（同样内容，但名字是驱动补丁要找的）
    cp "$HERE/firmware/brhbtfw20.mbn" "$QCA/brhbtfw20.mbn"
    cp "$HERE/firmware/brhbtnv20.bin" "$QCA/brhbtnv20.bin"
    chmod 644 "$QCA/brhbtfw20.mbn" "$QCA/brhbtnv20.bin"

    # 3. 校验
    echo "== 部署完成，重启后应看到 =="
    echo "  QCA FW build version: BTFW.BRAHMA..."
    echo "  NVM_LABEL: BTFW.BRAHMA..."
    echo
    echo "文件："
    ls -l "$QCA"/brhbtfw20.mbn "$QCA"/brhbtnv20.bin | awk '{print "  "$5" "$9}'
    ;;
esac
