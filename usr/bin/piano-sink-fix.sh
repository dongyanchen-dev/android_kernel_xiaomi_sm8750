#!/bin/sh
# 确保内置扬声器 sink 存在。
# PA 启动那一刻 hw:0,0 可能还没就绪，-L module-alsa-sink 会失败且无人补救，
# 表现为"重启后平板自己不能出声"。本脚本重试加载。
export XDG_RUNTIME_DIR=/run/user/1000
for i in $(seq 1 30); do
  pactl info >/dev/null 2>&1 && break
  sleep 1
done
pactl list short sinks 2>/dev/null | grep -q "piano" && exit 0
for i in $(seq 1 10); do
  pactl load-module module-alsa-sink device=hw:0,0 sink_name=piano tsched=0 mmap=0 \
      channels=4 channel_map=front-left,rear-left,front-right,rear-right >/dev/null 2>&1 && exit 0
  sleep 2
done
