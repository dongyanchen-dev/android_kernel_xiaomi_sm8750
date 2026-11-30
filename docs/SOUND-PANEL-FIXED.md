#!/bin/sh
# piano 声音设置页修复 —— 完整安装/还原说明（2026-11-30）
#
# 适用：小米平板 8 Pro（piano / SM8750） 银河麒麟 V10 国防版
#       麒麟 glibc 2.31 + Qt 5.12.8 + libstdc++(GCC 9，最高 GLIBCXX_3.4.28)
#
# 效果：设置 → 声音 页的「选择输出设备 / 选择输入设备」下拉框
#       能正确显示「扬声器（内置音频）」和「内置麦克风（内置音频）」。
#
# ---------------------------------------------------------------
# 一、根因总结（三层，缺一不可）
# ---------------------------------------------------------------
#
# 【第 1 层】PulseAudio 侧没有正确的 card / profile / port
#   设置面板的声音页靠 card 的 port 来填下拉框。之前：
#     - piano.conf 权限 600 root:root → PA 以用户身份读不了
#     - piano.conf 有 skip-probe = yes   → 跳过 path 探测 → 永远没有 port
#     - 系统 analog-output.conf 声明 HDA 控件（Master/Speaker），
#       piano 一个都没有 → path 被判不适配而丢弃
#   修复：
#     chmod 644 piano.conf，删掉 skip-probe，
#     新增 paths/piano-output.conf 与 paths/piano-input.conf 绑定真实控件，
#     增加输入 mapping，输出+输入合成同一个 profile。
#
# 【第 2 层】libaudio.so 自身链路断裂
#   麒麟 ukui-media 3.1.0 的 libaudio.so：
#     inputStreamMapCardName / outputStreamMapCardName 写 this+0xe0，
#     但**全库 0 处调用**；initOutputComboboxItem 读 this+0x388，
#     而没有任何代码写它 → 下拉框永远空。
#   修复：换用 openKylin yangtze 的 ukui-media 3.1.1.1 的 libaudio.so，
#         它有 16 处调用，功能是完整的。
#
# 【第 3 层】新 libaudio.so 要用在 Qt 5.12 上，缺 8 个符号 + 2 个依赖库
#   自己写 shim 补齐（不伪造逻辑，全部是等价转发）。
#
# ---------------------------------------------------------------
# 二、安装后的文件清单
# ---------------------------------------------------------------
#
# PulseAudio（官方机制，直接生效）
#   /usr/share/pulseaudio/alsa-mixer/profile-sets/piano.conf         (644)
#   /usr/share/pulseaudio/alsa-mixer/paths/piano-output.conf
#   /usr/share/pulseaudio/alsa-mixer/paths/piano-input.conf
#   /usr/local/bin/piano-pa        module-alsa-card + profile_set=...
#
# 面板（全部放在 /opt，不动系统库）
#   /opt/audio-new/libaudio.so                  ← openKylin yangtze 3.1.1.1
#   /opt/kysdk-new/libkysdk-qtwidgets.so.1      ← openKylin nile 2.5.1
#   /opt/kysdk-new/libkysdk-waylandhelper.so.1  ← openKylin nile 2.5.1
#   /opt/qt512-compat/libqt512-compat.so        ← 自编，补 6 个 Qt 符号
#   /opt/qt512-compat/libwl-compat.so           ← 自编，补 wl_proxy_marshal_flags
#   /usr/bin/ukui-control-center                ← wrapper，设 LD_PRELOAD/LD_LIBRARY_PATH
#
# ---------------------------------------------------------------
# 三、shim 补齐的符号（全部是转发，无自造逻辑）
# ---------------------------------------------------------------
#
#   libqt512-compat.so:
#     QTextStreamFunctions::endl(QTextStream&)           -> ::endl
#     QPushButton::hitButton(QPoint const&) const        -> QAbstractButton::hitButton
#     QColor::darker(int) / lighter(int)                 -> 同名旧版
#     QString::split(QString, QFlags<SplitBehavior>, ..) -> 枚举转换后转发
#     QDBusAbstractInterface::doCall(mode, name, ..)     -> callWithArgumentList
#     QLinearGradient::~QLinearGradient                  -> 析构 QGradient 基类
#     QFutureInterfaceBase::mutex(int)                   -> mutex()
#     std::__throw_bad_array_new_length()                -> throw bad_array_new_length
#
#   libwl-compat.so:
#     wl_proxy_marshal_flags(...)  -> wl_proxy_marshal_array_constructor_versioned
#
# ---------------------------------------------------------------
# 四、验证
# ---------------------------------------------------------------
#   pactl list short sinks
#     → alsa_output.0.analog-surround-40
#   pactl list short sources
#     → alsa_input.0.analog-stereo-in
#   pactl list cards | grep -A4 端口
#     → piano-output「扬声器」/ piano-input「内置麦克风」
#   设置 → 声音：两个下拉框分别显示 扬声器（内置音频）/ 内置麦克风（内置音频）
#
# ---------------------------------------------------------------
# 五、还原
# ---------------------------------------------------------------
#   sudo cp /root/piano-backup-1130-audio/libaudio.so.kylin \
#           /usr/lib/aarch64-linux-gnu/ukui-control-center/libaudio.so
#   sudo cp /root/piano-backup-1130-1045/ukui-control-center.wrapper \
#           /usr/bin/ukui-control-center
#   sudo cp /root/piano-backup-1130-1045/piano-pa.prev /usr/local/bin/piano-pa
