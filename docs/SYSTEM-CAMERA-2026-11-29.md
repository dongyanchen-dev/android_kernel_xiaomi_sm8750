# 系统相机 App（kylin-camera）在 mainline 上跑起来

## 问题

`kylin-camera` 启动即 SIGSEGV。用 openKylin 源码
（`gitee.com/ubuntukylin/kylin-camera`）重新编译后定位到真正原因：

```
[kylincameralibs][NOTICE]: driver:qcom-camss capabilities:a5201000 mandatory:4000001
[kylincameralibs][NOTICE]: /dev/video10 support streaming
[kylincameralibs][ERROR] : Mandatory capability not available for device:/dev/video10
[kylincameralibs][ERROR] : Cannot init device:/dev/video10  → 段错误
```

闭源的 `libkylincamera.so` 会选中 camss 的 **RDI 节点**（只有 MPLANE，
没有 `V4L2_CAP_VIDEO_CAPTURE`），检查能力失败后**不跳过而是继续用**，
然后空指针崩溃。Kylin 不提供这个库的源码包。

## 解决：写一个 ABI 兼容的替代库

`usr/kylincamera-shim/`：
- `shim.h` —— 与厂商 `KylinCamera.h` 布局一致的镜像声明
- `kylincamera_shim.cpp` —— 完整实现

App 实际只引用 **13 个符号**（`nm -D` 确认），全部实现：

```
KylinCamera::{create, enum_device, fourcc, camera_log_init,
              camera_set_param, camera_get_param, camera_get_mode,
              camera_take_photo, camera_start_record, camera_stop_record,
              camera_audio_init, camera_audio_disable,
              camera_get_state, camera_display_mirror,
              camera_record_mirror, camera_photo_mirror, 构造/析构}
```

关键实现点：

1. **enum_device 自己选设备** —— 按 `/sys/class/video4linux/*/name`
   找 `msm_vfe0_video3`（PIX 节点），跳过 RDI 节点
2. **create 忽略调用方传入的设备名** —— App 会传 `/dev/video10`，
   一律改用我们自己枚举的结果（这是崩溃的直接原因）
3. **采集线程里降采样 4×** —— 12MP 全尺寸处理会让 UI 卡死
4. **每帧 `invokeMethod(view, "update")`** —— 否则界面停在第一帧
5. 色彩：RGB 域白平衡 + 官方 CCM（Q10）+ 色调映射，色度按 **VU** 顺序读

## 构建

```sh
moc shim.h -o moc_shim.cpp
g++ -shared -fPIC -O2 -o libkylincamera.so kylincamera_shim.cpp moc_shim.cpp \
    -I. -I/usr/include/aarch64-linux-gnu/qt5/{QtCore,QtGui,QtWidgets,QtMultimedia} \
    -lQt5Widgets -lQt5Gui -lQt5Core -lQt5Multimedia -lm
```

## 部署

```sh
# 备份原库
sudo cp /usr/lib/aarch64-linux-gnu/libkylincamera.so{,.orig}
sudo cp libkylincamera.so /usr/lib/aarch64-linux-gnu/
sudo ldconfig

# App 也从源码重编（原二进制同样依赖坏库的行为）
sudo cp /usr/bin/kylin-camera{,.orig}
sudo cp kylin-camera /usr/bin/
```

依赖：`qtmultimedia5-dev`、`libkf5windowsystem-dev` 因 libpulse 版本冲突
无法正常安装，用 `apt-get download` + `dpkg -i --force-depends` 只取头文件。

## 验证

```
进程存活: 1
两帧差异: 2.30  → 实时刷新（不是冻结帧）
画面: 绿色柜门 / 浅色地板 / 墙面，颜色正常
```

## 仍需完善

- `camera_start_record` 目前是空实现（录像不可用）
- 音频采集未接
- 拍照（`camera_take_photo`）保存的是当前预览帧，非全分辨率

## 后续修正（同日）

| 问题 | 原因 | 修复 |
|---|---|---|
| 拖鞋蓝色显示成棕色、门木色变绿 | **U/V 顺序读反**（按 VU 读），导致 R/B 互换 | 改回标准 **UV** 顺序 |
| 画面糊 | 输出 1020x768 < 显示区，被放大 | STEP 4→3，输出 **1360x1024**，变成缩小 |
| 画面软 + 噪点 | 点采样降采样 | 4x4 块内做 **2x2 平均** |
| 换光源就偏色 | 固定白平衡 | 灰度世界 **AWB**（每帧统计中间调，阻尼 0.10） |
| 对焦不准 | shim 里没实现 AF | 加**对比度爬山**（粗扫 85 步进 + 细扫 17 步进），实测 focus=527 sharp=284203 |

最终效果：拖鞋编织纹理、地砖缝、门框细节都能看清，颜色自然。

## 现状（2026-11-30 00:35）

### ✅ 后摄：完整可用
- 系统相机 App 启动、实时预览（帧差 2.3）
- 自动对焦（focus=527，清晰度 284203）
- 自动白平衡 + 官方 CCM + 色调映射
- 颜色正确（蓝拖鞋显示蓝色、木门显示木色）

### ⚠️ 前摄：链路不通
```
[shim] create 请求=/dev/video10 sys=msm_vfe2_video0
Unable to setup formats: Invalid argument (22)
VIDIOC_STREAMON returned -1 (Broken pipe)
```
- 拓扑：`ov32d40 -> msm_csiphy4 -> msm_csid0`（**和都后摄共用 csid0**，
  不是参考仓库说的 csid1 —— 这台的设备树不同）
- 已把 setup 脚本的前摄改成 csid0/vfe0_pix，但格式协商仍失败
- 待查：ov32d40 的 mode/链路频率，csiphy4 是否支持 3264x2448 的 SGBRG10

### ⚠️ 功能是"摆设"
`libkylincamera` 兼容层里这些是空实现：
| 函数 | 现状 |
|---|---|
| `camera_start_record` / `stop_record` | 返回 0，不录像 |
| `camera_take_photo` | 保存当前**预览帧**，非全分辨率 |
| `camera_set/get_contrl` | 返回 0，无实际控制 |
| `camera_audio_*` | 无音频 |

App 只引用 13 个符号，其余功能它自己实现或根本没接。

### ⚠️ 强杀后必须重启
进程被 SIGKILL 会留下 CSI PHY/传感器的半流状态，
`STREAMON` 之后一直 EPIPE，**连热重启都可能清不掉**，需要彻底断电。
正常退出（点窗口关闭按钮）不会。

### 前后摄切换
已实现「请求设备变化时前后摄轮换」的逻辑，但因为前摄链路本身不通，
切换后会是黑屏。

## 最终状态（2026-11-30 02:20）

### 已完成
- 系统相机 App 从源码重编，不再崩溃
- 自写 `libkylincamera.so` 兼容层（13 个符号）
- **后摄**：实时预览、自动对焦、AWB、官方 CCM，颜色正确
- 桌面图标 → `piano-camera-launch`（先配管线再启动 App）

### 前摄：驱动层起不来
```
media-ctl -V "ov32d40 3-0010":0[...]   ← 实体名修正后不再报错
csid0: csiphy4 [ENABLED] / csiphy1 []
各节点格式统一为 SGBRG10_1X10/3264x2448
→ STREAMON 仍然 -32，内核只有一句 "Failed to start media pipeline"
```
这台机器**前后摄共用 csid0**（不是参考仓库的 csid1），格式协商全部对齐后
依然起不来，怀疑 ov32d40 的 mode/链路频率或 csiphy4 的配置有问题。
需要从 `ov32d40.c` 和 DTS 的 `link-frequencies` 入手。

### 仍是空实现
`camera_start_record` / `camera_take_photo`（只存预览帧）/ `camera_*_contrl` / 音频

### 已知限制
- 进程被强杀后 CSI PHY 留在半流状态，STREAMON 一直 EPIPE，需断电复位
- 夜间无补光时画面全黑（正常，没有红外）
