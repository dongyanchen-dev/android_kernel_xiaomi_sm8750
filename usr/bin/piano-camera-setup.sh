#!/bin/sh
# 配置 qcom-camss 的媒体管线：后摄 s5kjn1 -> csiphy1 -> csid0 -> vfe0_pix
# 输出 NV12（SM8750 TFE 的 pixel 通路），供 v4l2src / Qt5Multimedia 使用。
#
# 注意：
#  1) 每次开机链路和格式都会重置，必须重新配置。
#  2) subdev 编号不固定（按 probe 顺序变），必须按名字查找。
#  3) s5kjn1 的 camera_sensor_rotation = 180（只读），画面是反的，
#     需要同时打开 horizontal_flip + vertical_flip 校正。

M=/dev/media0
[ -e "$M" ] || exit 0

find_subdev() {   # $1 = 名字匹配
    for i in $(seq 0 60); do
        n=$(cat /sys/class/video4linux/v4l-subdev$i/name 2>/dev/null) || continue
        case "$n" in $1*) echo "$i"; return 0;; esac
    done
    return 1
}

SENSOR=$(find_subdev "s5kjn1")
VCM=$(find_subdev "dw9768")

F="SGRBG10_1X10/4080x3072"

media-ctl -d "$M" --link '"msm_csiphy1":1->"msm_csid0":0[1]' 2>/dev/null
media-ctl -d "$M" --link '"msm_csid0":4->"msm_vfe0_pix":0[1]' 2>/dev/null

media-ctl -d "$M" -V '"s5kjn1 10-0010":0[fmt:'"$F"']' 2>/dev/null
media-ctl -d "$M" -V '"msm_csiphy1":0[fmt:'"$F"']' 2>/dev/null
media-ctl -d "$M" -V '"msm_csiphy1":1[fmt:'"$F"']' 2>/dev/null
media-ctl -d "$M" -V '"msm_csid0":0[fmt:'"$F"']' 2>/dev/null
media-ctl -d "$M" -V '"msm_csid0":4[fmt:'"$F"']' 2>/dev/null
media-ctl -d "$M" -V '"msm_vfe0_pix":0[fmt:'"$F"']' 2>/dev/null
media-ctl -d "$M" -V '"msm_vfe0_pix":1[fmt:YUYV8_1_5X8/4080x3072]' 2>/dev/null

if [ -n "$SENSOR" ]; then
    # 方向校正（装反 180°），用控件 ID 避免名字差异
    v4l2-ctl -d /dev/v4l-subdev$SENSOR -c 0x00980914=1 2>/dev/null   # horizontal_flip
    v4l2-ctl -d /dev/v4l-subdev$SENSOR -c 0x00980915=1 2>/dev/null   # vertical_flip
    # 曝光/增益（mainline 无 3A，给一组室内可用的固定值）
    v4l2-ctl -d /dev/v4l-subdev$SENSOR -c 0x009e0903=800 2>/dev/null  # analogue_gain
    v4l2-ctl -d /dev/v4l-subdev$SENSOR -c 0x00980911=3500 2>/dev/null # exposure
fi

if [ -n "$VCM" ]; then
    v4l2-ctl -d /dev/v4l-subdev$VCM -c 0x009a090a=300 2>/dev/null      # focus_absolute
fi

echo "$(date '+%H:%M:%S') camera: sensor=subdev$SENSOR vcm=subdev$VCM" >> /var/log/piano-camera.log
