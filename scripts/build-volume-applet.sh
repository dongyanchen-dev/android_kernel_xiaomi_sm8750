#!/bin/sh
# 重编 ukui-volume-control-applet-qt（对齐 PA 17 的 libpulse）
#
# 背景
# ----
# 系统自带的是麒麟 13.99 版 libpulse 编的托盘，而我们的 PulseAudio 是
# 自编的 17.0（/opt/pa17）。两者结构体布局不同，导致：
#   - 托盘频繁 SIGABRT
#   - 音量显示成 5300% / 635200%
#
# 库不能单独换（系统程序把 libpulsecommon-13.99.so 写死在 NEEDED 里，
# 换 libpulse.so.0 会两个 common 同时加载 → "协议错误"），
# 所以只能拿源码、用 /opt/pa17 的头重编这个程序。
#
# 用法：./build-volume-applet.sh <源码目录> <输出路径>
#
# 源码：git clone https://gitee.com/ubuntukylin/ukui-media

set -e

SRC=${1:-/tmp/ukui-media/ukui-volume-control-applet-qt}
OUT=${2:-/usr/bin/ukui-volume-control-applet-qt}
QTI=/usr/include/aarch64-linux-gnu/qt5
PA=/opt/pa17

cd "$SRC"

# --- 1. Qt 关键字与 glib 冲突 ---
# glib 的 gdbusintrospection.h 有个成员就叫 `signals`，
# Qt 的 `#define signals Q_SIGNALS`（→ public ...）会把它改坏。
# 标准解法：QT_NO_KEYWORDS + 源码里的关键字换成长写。
sed -i 's/\bsignals\b/Q_SIGNALS/g; s/\bslots\b/Q_SLOTS/g; s/\bemit\b/Q_EMIT/g' *.h *.cpp

# --- 2. 绕过 matemixer 的私有结构 ---
# 原代码访问 control->priv->server_protocol_version，priv 未导出。
# 我们的 PA 是 protocol 35，那个 >= 34 的判断恒真。
sed -i 's/control->priv->server_protocol_version >= 34/1/' ukmedia_device_switch_widget.cpp
sed -i 's/control->priv->server_protocol_version/PA_PROTOCOL_VERSION/g' ukmedia_device_switch_widget.cpp

# --- 3. 去掉 QtSingleApplication（它自带的实现编不过，且只是单实例检测）---
sed -i 's|#include <QtSingleApplication>|#include <QApplication>|' main.cpp
sed -i 's|QtSingleApplication app(|QApplication app(|' main.cpp
sed -i 's|QApplication app("ukui-volume-control-applet",argc,argv)|QApplication app(argc, argv)|' main.cpp
# 删掉 isRunning() 那段
python3 - <<'PY'
import re
p = "main.cpp"
s = open(p).read()
s = re.sub(r"if \(app\.isRunning\(\)\) \{.*?\n\s*\}\n", "", s, flags=re.S, count=1)
s = s.replace("app.sendMessage(", "// app.sendMessage(")
open(p, "w").write(s)
PY

# --- 4. moc ---
for h in *.h; do
    grep -q Q_OBJECT "$h" 2>/dev/null && moc "$h" -o "moc_${h%.h}.cpp"
done

# --- 5. 编译 ---
INC="-I. -I$QTI -I$QTI/QtCore -I$QTI/QtGui -I$QTI/QtWidgets -I$QTI/QtDBus
     -I$QTI/QtMultimedia -I$QTI/QtX11Extras -I$QTI/QtNetwork -I$QTI/QtXml
     -I$QTI/QtSvg -I$QTI/QGSettings
     -I/usr/include/KF5 -I/usr/include/KF5/KWindowSystem
     -I/usr/include/mate-mixer -I/usr/include/mate-mixer/libmatemixer
     -I/usr/include/glib-2.0 -I/usr/lib/aarch64-linux-gnu/glib-2.0/include
     -I/usr/include/dconf -I$PA/include"

mkdir -p obj
rm -f obj/*.o
for f in *.cpp; do
    g++ -c -fPIC -O2 -DQT_NO_KEYWORDS -o "obj/${f%.cpp}.o" "$f" $INC
done

# --- 6. 链接（rpath 指向 PA17）---
g++ -o volume-applet obj/*.o \
    -L$PA/lib/aarch64-linux-gnu -Wl,-rpath,$PA/lib/aarch64-linux-gnu \
    -lpulse -lpulse-mainloop-glib -lmatemixer -lcanberra -lasound -lgsettings-qt \
    -lgio-2.0 -lgobject-2.0 -lglib-2.0 -ldconf \
    -lQt5Widgets -lQt5Gui -lQt5Core -lQt5DBus -lQt5Multimedia -lQt5X11Extras \
    -lQt5Network -lQt5Xml -lQt5Svg -lKF5WindowSystem -lX11 -lpthread

# --- 7. 安装 ---
[ -f "$OUT.orig" ] || cp "$OUT" "$OUT.orig"
cp volume-applet "$OUT"
chmod 755 "$OUT"
echo "已安装: $OUT"
echo "原版备份: $OUT.orig"
