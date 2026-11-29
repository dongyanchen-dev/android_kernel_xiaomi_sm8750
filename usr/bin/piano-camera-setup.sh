#!/bin/sh
# 配置 qcom-camss 媒体管线（后摄 / 前摄）
#
# 坑（都踩过）：
#   1) csid 只能有一个启用的输入，残留的 TPG / 另一路 csiphy 链接会让
#      STREAMON 直接 EPIPE
#   2) 残留的 RDI 输出链接同样会让 pipeline 校验失败
#   3) 后摄 Bayer 顺序 SGBRG10；前摄也是 SGBRG10
#   4) 传感器实体名带 i2c 后缀（"s5kjn1 10-0010"），只写 "s5kjn1" 会 EINVAL
#   5) 这台机器前后摄**共用 csid0**，切换时必须先摘掉另一路
#   6) subdev 编号每次开机都变，必须按名字找
#
# 用法：piano-camera-setup.sh [rear|front]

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

# 取带 i2c 后缀的完整实体名
entity_name() {
    media-ctl -p -d "$M" 2>/dev/null \
        | sed -n "s/^- entity [0-9]*: \($1 [^ ]*\).*/\1/p" \
        | head -1
}

if [ "$WHICH" = "front" ]; then
    SENSOR_N="ov32d40"; PHY="msm_csiphy4"; CSID="msm_csid0"
    PIX="msm_vfe0_pix"; W=3264; H=2448
else
    SENSOR_N="s5kjn1"; PHY="msm_csiphy1"; CSID="msm_csid0"
    PIX="msm_vfe0_pix"; W=4080; H=3072
fi
F="SGBRG10_1X10/${W}x${H}"
SNAME=$(entity_name "$SENSOR_N")
[ -z "$SNAME" ] && SNAME="$SENSOR_N"

# --- 1. 摘掉所有输入源（关键：前后摄共用 csid0）---
for i in 0 1 2; do
    media-ctl -d "$M" --link "\"msm_tpg$i\":0->\"$CSID\":0[0]" 2>/dev/null
done
media-ctl -d "$M" --link "\"msm_csiphy4\":1->\"$CSID\":0[0]" 2>/dev/null
media-ctl -d "$M" --link "\"msm_csiphy1\":1->\"$CSID\":0[0]" 2>/dev/null

# --- 2. 摘掉 RDI 输出 ---
for p in 1 2 3; do
    for v in 0 1 2 3 4; do
        media-ctl -d "$M" --link "\"$CSID\":$p->\"msm_vfe${v}_rdi$((p-1))\":0[0]" 2>/dev/null
    done
done
media-ctl -d "$M" --link "\"$CSID\":4->\"$PIX\":0[0]" 2>/dev/null
sleep 0.3

# --- 3. 启用本路 ---
media-ctl -d "$M" --link "\"$PHY\":1->\"$CSID\":0[1]" 2>/dev/null
media-ctl -d "$M" --link "\"$CSID\":4->\"$PIX\":0[1]" 2>/dev/null

# --- 4. 全链路统一格式（传感器用完整实体名）---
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

echo "$(date '+%H:%M:%S') camera($WHICH): sensor=$SNAME subdev$S vcm=subdev$V" >> /var/log/piano-camera.log
echo "配置完成: $WHICH  sensor=$SNAME"
