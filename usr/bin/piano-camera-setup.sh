#!/bin/sh
# 配置 qcom-camss 媒体管线（后摄 / 前摄）
#
# 关键点（都是踩过的坑）：
#   1) csid 只能有一个启用的输入，残留的 TPG / csiphy4 链接会让
#      STREAMON 直接 EPIPE
#   2) 残留的 RDI 输出链接同样会让 pipeline 校验失败
#   3) 传感器真实 Bayer 顺序是 SGBRG10（不是 SGRBG10）
#   4) PIX 通路输出 YUYV8_1_5X8（对应 V4L2 的 NV12）
#   5) subdev 编号每次开机都变，必须按名字找
#
# 用法：piano-camera-setup.sh [rear|front]   默认 rear

M=/dev/media0
WHICH=${1:-rear}
[ -e "$M" ] || exit 0

find_subdev() {
    for i in $(seq 0 60); do
        n=$(cat /sys/class/video4linux/v4l-subdev$i/name 2>/dev/null) || continue
        case "$n" in $1*) echo "$i"; return 0;; esac
    done
    return 1
}

if [ "$WHICH" = "front" ]; then
    SENSOR_N="ov32d40"; PHY="msm_csiphy4"; CSID="msm_csid1"
    PIX="msm_vfe1_pix"; W=3264; H=2448
else
    SENSOR_N="s5kjn1"; PHY="msm_csiphy1"; CSID="msm_csid0"
    PIX="msm_vfe0_pix"; W=4080; H=3072
fi
F="SGBRG10_1X10/${W}x${H}"

# --- 1. 关掉所有可能的输入源（避免多输入）---
for i in 0 1 2; do
    media-ctl -d "$M" --link "\"msm_tpg$i\":0->\"$CSID\":0[0]" 2>/dev/null
done
media-ctl -d "$M" --link "\"msm_csiphy4\":1->\"$CSID\":0[0]" 2>/dev/null
media-ctl -d "$M" --link "\"msm_csiphy1\":1->\"$CSID\":0[0]" 2>/dev/null

# --- 2. 关掉 RDI 输出链接（残留会让校验失败）---
for p in 1 2 3; do
    for v in 0 1 2 3 4; do
        media-ctl -d "$M" --link "\"$CSID\":$p->\"msm_vfe${v}_rdi$((p-1))\":0[0]" 2>/dev/null
    done
done
media-ctl -d "$M" --link "\"$CSID\":4->\"$PIX\":0[0]" 2>/dev/null
sleep 0.3

# --- 3. 启用本路链路 ---
media-ctl -d "$M" --link "\"$PHY\":1->\"$CSID\":0[1]" 2>/dev/null
media-ctl -d "$M" --link "\"$CSID\":4->\"$PIX\":0[1]" 2>/dev/null

# --- 4. 全链路统一格式 ---
SNAME="$SENSOR_N"
media-ctl -d "$M" -V "\"$SNAME\":0[fmt:$F]" 2>/dev/null
media-ctl -d "$M" -V "\"$PHY\":0[fmt:$F]" 2>/dev/null
media-ctl -d "$M" -V "\"$PHY\":1[fmt:$F]" 2>/dev/null
media-ctl -d "$M" -V "\"$CSID\":0[fmt:$F]" 2>/dev/null
media-ctl -d "$M" -V "\"$CSID\":4[fmt:$F]" 2>/dev/null
media-ctl -d "$M" -V "\"$PIX\":0[fmt:$F]" 2>/dev/null
media-ctl -d "$M" -V "\"$PIX\":1[fmt:YUYV8_1_5X8/${W}x${H}]" 2>/dev/null

# --- 5. 传感器控制 ---
S=$(find_subdev "$SENSOR_N")
V=$(find_subdev "dw9768")
if [ -n "$S" ]; then
    v4l2-ctl -d /dev/v4l-subdev$S -c horizontal_flip=1 2>/dev/null
    v4l2-ctl -d /dev/v4l-subdev$S -c vertical_flip=1 2>/dev/null
    v4l2-ctl -d /dev/v4l-subdev$S -c analogue_gain=192 2>/dev/null
    v4l2-ctl -d /dev/v4l-subdev$S -c exposure=2500 2>/dev/null
fi
[ -n "$V" ] && v4l2-ctl -d /dev/v4l-subdev$V -c focus_absolute=300 2>/dev/null

echo "$(date '+%H:%M:%S') camera($WHICH): sensor=subdev$S vcm=subdev$V" >> /var/log/piano-camera.log
