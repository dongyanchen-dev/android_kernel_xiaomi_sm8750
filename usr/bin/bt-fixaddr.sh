#!/bin/sh
# 开机后校正 bluetoothd 的适配器身份。
#
# 背景：hci_qca 加载固件后控制器地址才从 ROM 占位地址
# (00:00:00:00:xx:xx) 变成真实地址 (78:55:00:01:5A:AD)。
# bluetoothd 如果启动早，会缓存占位地址，把配对密钥写进
# /var/lib/bluetooth/00:00:00:00:5A:AD/，之后每次连接都找不到密钥、
# 反复重新配对，耳机侧直接把链路断掉（sdptool: Connection reset by peer）。
#
# 本脚本在开机后比对 hciconfig 与 bluetoothctl 报告的地址，不一致就重启
# bluetoothd，让它用正确身份读写配对记录。
#
# 日志：/var/log/bt-fixaddr.log

for i in $(seq 1 40); do
  A=$(hciconfig hci0 2>/dev/null | awk '/BD Address/{print $3}')
  case "$A" in ""|00:00:00:00:*) sleep 1 ;; *) break ;; esac
done

sleep 5

B=$(bluetoothctl show 2>/dev/null | awk '/Controller/{print $2}' | head -1)
echo "$(date +%H:%M:%S) hciconfig=$A bluez=$B" >> /var/log/bt-fixaddr.log

if [ -n "$A" ] && [ -n "$B" ] && [ "$A" != "$B" ]; then
  echo "  -> 不一致，重启 bluetoothd" >> /var/log/bt-fixaddr.log
  systemctl restart bluetooth
fi
