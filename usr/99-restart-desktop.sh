#!/bin/sh
# 完整重启 UKUI 桌面组件（按依赖顺序 + 正确环境）
# 关键：kwin / settings-daemon / panel 用 Mesa 26 + libxinitthreads
#       Qt5.12 托盘程序不注入 Mesa 26（否则段错误）

export DISPLAY=:0
export XAUTHORITY=/home/kylin/.Xauthority
export DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus
export XDG_SESSION_TYPE=x11
export XDG_CURRENT_DESKTOP=UKUI
export LD_PRELOAD=/usr/local/lib/libxinitthreads.so
export LD_LIBRARY_PATH=/opt/piano/libglvnd/lib/aarch64-linux-gnu:/opt/piano/mesa-26.2.6/lib/aarch64-linux-gnu
export LIBGL_DRIVERS_PATH=/opt/piano/mesa-26.2.6/lib/aarch64-linux-gnu/dri

echo "=== 1. 停止所有组件 ==="
killall ukui-sidebar ukui-power-manager-tray ukui-volume-control-applet-qt \
        ukui-bluetooth kylin-nm ukui-settings-daemon ukui-panel fcitx 2>/dev/null
sleep 3
killall ukui-kwin_x11 2>/dev/null
sleep 3
echo "剩余: kwin=$(pgrep -c ukui-kwin_x11) panel=$(pgrep -c ukui-panel)"

echo "=== 2. 启动 KWin (WM) ==="
setsid /usr/bin/ukui-kwin_x11 --replace > /tmp/r-kwin.log 2>&1 &
sleep 5
echo "kwin: $(pgrep -c ukui-kwin_x11)"

echo "=== 3. 启动 settings-daemon (OSD/快捷键/音频) ==="
setsid /usr/bin/ukui-settings-daemon > /tmp/r-usd.log 2>&1 &
sleep 4
echo "usd: $(pgrep -c ukui-settings-d)"

echo "=== 4. 启动面板 ==="
setsid /usr/bin/ukui-panel > /tmp/r-panel.log 2>&1 &
sleep 5
echo "panel: $(pgrep -c ukui-panel)"

echo "=== 5. 启动托盘 (不注入 Mesa 26) ==="
for a in kylin-nm ukui-bluetooth ukui-volume-control-applet-qt ukui-power-manager-tray ukui-sidebar; do
    [ -x /usr/bin/$a ] || continue
    setsid env -u LD_PRELOAD -u LD_LIBRARY_PATH -u LIBGL_DRIVERS_PATH \
        /usr/bin/$a > /dev/null 2>&1 &
    sleep 1
done

echo "=== 6. 启动输入法 ==="
setsid fcitx > /dev/null 2>&1 &
sleep 4

echo ""
echo "=== 最终状态 ==="
for a in ukui-kwin_x11 ukui-settings-d ukui-panel kylin-nm ukui-bluetooth \
         ukui-volume-con ukui-power-mana ukui-sidebar fcitx; do
    n=$(pgrep -c "$a" 2>/dev/null || echo 0)
    printf "  %-24s %s\n" "$a" "$n"
done

echo ""
echo "=== 窗口检查 ==="
xwininfo -root -tree 2>/dev/null | grep -E '"UKUI Panel"|"ukui-sidebar"' | head -3
echo ""
echo "=== 环境检查 ==="
for p in ukui-kwin_x11 ukui-settings-d ukui-panel ukui-sidebar; do
    PID=$(pgrep -x "$p" | head -1)
    [ -z "$PID" ] && continue
    t=$(tr '\0' '\n' < /proc/$PID/environ 2>/dev/null | grep '^XDG_SESSION_TYPE' | cut -d= -f2)
    printf "  %-24s XDG_SESSION_TYPE=%s\n" "$p" "$t"
done
