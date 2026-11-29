/*
 * libkylincamera 兼容实现
 *
 * 目标：替换厂商闭源的 libkylincamera.so，让系统自带的 kylin-camera
 *       能在 mainline 内核上工作。
 *
 * 原库的问题（已在 openKylin 源码 + 实测中定位）：
 *   - enum_device() 会挑到 camss 的 MPLANE-only 节点（如 /dev/video10），
 *     检查 "mandatory capability" 后不跳过而是继续使用 → 段错误。
 *
 * 本实现：
 *   - enum_device() 只报告真正可用的单/多平面采集节点（优先 camss PIX）
 *   - 采集走 V4L2 MPLANE NV12 4080x3072
 *   - 软件做 白平衡 / CCM / 色调映射（数值同 piano-camera）
 *   - VideoDisplay 用 QWidget 直接画 QImage
 *
 * 只实现 App 实际引用的 13 个符号（nm -D 确认），其余按需补。
 */
#include <QWidget>
#include <QImage>
#include <QPainter>
#include <QThread>
#include <QMutex>
#include <QDebug>
#include <QDateTime>
#include <QFile>
#include <stdarg.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>

#include "shim.h"

static FILE *g_log = nullptr;
static void shimlog(const char *fmt, ...)
{
    if (!g_log) g_log = fopen("/tmp/kylincam-shim.log", "a");
    if (!g_log) return;
    va_list ap; va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

/* ---------------- 全局状态 ---------------- */
static bool g_is_front = false;
static QString g_last_req;   /* 上一次请求的设备名 */
static unsigned char g_tone[256];
static bool g_tone_ready = false;

static const int CCM_REAR[9]  = { 1732, -667, -40, -230, 1337, -82, -93, -989, 2106 };
static const int CCM_FRONT[9] = { 1649, -375, -251, -245, 1525, -255, -169, -308, 1501 };

static void build_tone(void)
{
    if (g_tone_ready) return;
    for (int i = 0; i < 256; i++) {
        float x = i / 255.0f;
        if (x > 0.75f) x = 0.75f + 0.25f * tanhf((x - 0.75f) / 0.25f);
        x = powf(x, 0.85f);
        int v = (int)(x * 255.0f + 0.5f);
        g_tone[i] = v < 0 ? 0 : v > 255 ? 255 : v;
    }
    g_tone_ready = true;
}

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do { r = ioctl(fd, req, arg); } while (r == -1 && errno == EINTR);
    return r;
}

/* ---------------- 采集线程 ---------------- */
class CamThread : public QThread
{
public:
    CamThread(const QString &dev, QWidget *view, QObject *parent = nullptr)
        : QThread(parent), m_dev(dev), m_view(view) {}
    ~CamThread() override { stop(); }

    void stop() { m_run = false; wait(2000); }

    QImage frame() { QMutexLocker l(&m_lock); return m_img; }
    void setMirror(bool on) { m_mirror = on; }
    void setCcm(const int *m) { memcpy(m_ccm, m, sizeof(m_ccm)); }
    void setVflip(bool on) { m_vflip = on; }

protected:
    void run() override
    {
        build_tone();
        int fd = open(m_dev.toLocal8Bit().constData(), O_RDWR);
        if (fd < 0) { shimlog("[shim] open %s failed: %s", m_dev.toLocal8Bit().constData(), strerror(errno)); return; }

        struct v4l2_format f; memset(&f, 0, sizeof(f));
        f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        f.fmt.pix_mp.width = 4080;
        f.fmt.pix_mp.height = 3072;
        f.fmt.pix_mp.pixelformat = v4l2_fourcc('N','V','1','2');
        f.fmt.pix_mp.field = V4L2_FIELD_NONE;
        f.fmt.pix_mp.num_planes = 1;
        if (xioctl(fd, VIDIOC_S_FMT, &f) < 0) {
            shimlog("[shim] S_FMT failed: %s", strerror(errno));
            close(fd); return;
        }
        int W = f.fmt.pix_mp.width, H = f.fmt.pix_mp.height;

        struct v4l2_requestbuffers req; memset(&req, 0, sizeof(req));
        req.count = 4;
        req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        req.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0) { close(fd); return; }

        struct { void *p; size_t len; } bufs[8];
        struct v4l2_plane planes[8];
        for (unsigned i = 0; i < req.count && i < 8; i++) {
            struct v4l2_buffer b; memset(&b, 0, sizeof(b));
            memset(planes, 0, sizeof(planes));
            b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
            b.memory = V4L2_MEMORY_MMAP; b.index = i;
            b.m.planes = planes; b.length = 1;
            if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0) { close(fd); return; }
            bufs[i].len = planes[0].length;
            bufs[i].p = mmap(NULL, planes[0].length, PROT_READ|PROT_WRITE,
                             MAP_SHARED, fd, planes[0].m.mem_offset);
            if (bufs[i].p == MAP_FAILED) { close(fd); return; }
            xioctl(fd, VIDIOC_QBUF, &b);
        }
        enum v4l2_buf_type t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        if (xioctl(fd, VIDIOC_STREAMON, &t) < 0) {
            shimlog("[shim] STREAMON failed: %s", strerror(errno));
            close(fd); return;
        }
        shimlog("[shim] capture started %s %dx%d", m_dev.toLocal8Bit().constData(), W, H);

        /* 自动对焦：对比度爬山（粗扫 + 细扫）。
         * mainline 没有 3A，镜头停在任意位置都会糊，必须自己找焦点。 */
        {
            int vcm = -1;
            char sp[64], nm[64];
            for (int i = 0; i < 64; i++) {
                snprintf(sp, sizeof(sp), "/sys/class/video4linux/v4l-subdev%d/name", i);
                FILE *f = fopen(sp, "r");
                if (!f) continue;
                bool hit = false;
                if (fgets(nm, sizeof(nm), f) && strstr(nm, "dw9768")) hit = true;
                fclose(f);
                if (hit) {
                    snprintf(sp, sizeof(sp), "/dev/v4l-subdev%d", i);
                    vcm = open(sp, O_RDWR);
                    break;
                }
            }
            if (vcm >= 0) {
                int best_f = -1; long best_s = -1;
                for (int step = 0; step < 2; step++) {
                    int lo = step ? (best_f > 85 ? best_f - 85 : 0) : 0;
                    int hi = step ? (best_f + 85 < 1023 ? best_f + 85 : 1023) : 1023;
                    int inc = step ? 17 : 85;
                    if (!step) best_s = -1;
                    for (int fpos = lo; fpos <= hi; fpos += inc) {
                        struct v4l2_control c = { 0x009a090a, fpos };
                        ioctl(vcm, VIDIOC_S_CTRL, &c);
                        /* 丢掉 2 帧让镜头稳定，再取 1 帧算清晰度 */
                        long sharp = 0;
                        for (int skip = 0; skip < 3; skip++) {
                            struct v4l2_buffer b2; memset(&b2, 0, sizeof(b2));
                            memset(planes, 0, sizeof(planes));
                            b2.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
                            b2.memory = V4L2_MEMORY_MMAP;
                            b2.m.planes = planes; b2.length = 1;
                            if (xioctl(fd, VIDIOC_DQBUF, &b2) < 0) break;
                            if (skip == 2) {
                                const unsigned char *Yb = (const unsigned char *)bufs[b2.index].p;
                                for (int yy = H / 4; yy < H * 3 / 4; yy += 8)
                                    for (int xx = W / 4; xx < W * 3 / 4; xx += 2)
                                        sharp += abs((int)Yb[(size_t)yy * W + xx] -
                                                     (int)Yb[(size_t)yy * W + xx + 1]);
                            }
                            xioctl(fd, VIDIOC_QBUF, &b2);
                        }
                        if (sharp > best_s) { best_s = sharp; best_f = fpos; }
                    }
                }
                if (best_f >= 0) {
                    struct v4l2_control c = { 0x009a090a, best_f };
                    ioctl(vcm, VIDIOC_S_CTRL, &c);
                    shimlog("[shim] autofocus: focus=%d sharp=%ld", best_f, best_s);
                }
                usleep(300000);
            } else {
                shimlog("[shim] autofocus: 找不到 VCM");
            }
        }

        while (m_run) {
            struct v4l2_buffer b; memset(&b, 0, sizeof(b));
            memset(planes, 0, sizeof(planes));
            b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
            b.memory = V4L2_MEMORY_MMAP;
            b.m.planes = planes; b.length = 1;
            if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) continue;

            const unsigned char *Y  = (const unsigned char *)bufs[b.index].p;
            const unsigned char *UV = Y + (size_t)W * H;
            /* 采集线程里直接降采样：显示端不需要 12MP，全尺寸处理会让 UI 卡死。
             * 每个输出像素在 4x4 块内做 2x2 平均，避免点采样的锯齿。 */
            const int STEP = 3;
            int DW = W / STEP, DH = H / STEP;
            QImage img(DW, DH, QImage::Format_RGB32);

            /* 灰度世界自动白平衡（带阻尼），解决换光源就偏色 */
            double sr = 0, sg = 0, sb = 0; long sn = 0;
            for (int dy = 0; dy < DH; dy++) {
                int y = dy * STEP;
                unsigned int *dst = (unsigned int *)img.scanLine(dy);
                const unsigned char *yrow = Y + (size_t)y * W;
                const unsigned char *urow = UV + (size_t)(y / 2) * W;
                for (int dx = 0; dx < DW; dx++) {
                    int x = dx * STEP;
                    /* 2x2 平均，降低点采样带来的噪点和锯齿 */
                    int Yv = (yrow[x] + yrow[x+1] + yrow[x+W] + yrow[x+W+1] + 2) >> 2;  /* 2x2 平均 */
                    int Uv = urow[(x >> 1) * 2] - 128;      /* 标准 UV 顺序 */
                    int Vv = urow[(x >> 1) * 2 + 1] - 128;
                    int R = (int)(Yv + 1.402f * Vv);
                    int G = (int)(Yv - 0.344f * Uv - 0.714f * Vv);
                    int B = (int)(Yv + 1.772f * Uv);
                    R = (int)(R * m_wb_r); B = (int)(B * m_wb_b);
                    R = R < 0 ? 0 : R > 255 ? 255 : R;
                    G = G < 0 ? 0 : G > 255 ? 255 : G;
                    B = B < 0 ? 0 : B > 255 ? 255 : B;
                    int r2 = (m_ccm[0]*R + m_ccm[1]*G + m_ccm[2]*B) >> 10;
                    int g2 = (m_ccm[3]*R + m_ccm[4]*G + m_ccm[5]*B) >> 10;
                    int b2 = (m_ccm[6]*R + m_ccm[7]*G + m_ccm[8]*B) >> 10;
                    r2 = r2 < 0 ? 0 : r2 > 255 ? 255 : r2;
                    g2 = g2 < 0 ? 0 : g2 > 255 ? 255 : g2;
                    b2 = b2 < 0 ? 0 : b2 > 255 ? 255 : b2;
                    if (Yv > 30 && Yv < 230) { sr += r2; sg += g2; sb += b2; sn++; }
                    dst[dx] = (0xffu << 24) | (g_tone[r2] << 16) | (g_tone[g2] << 8) | g_tone[b2];
                }
            }
            /* 更新白平衡增益：把三通道均值拉平，单次最多变 10% */
            if (sn > 500 && sr > 0 && sb > 0 && sg > 0) {
                double mr = sr / sn, mg = sg / sn, mb = sb / sn;
                double tr = m_wb_r * mg / mr, tb = m_wb_b * mg / mb;
                if (tr < 0.5) tr = 0.5; if (tr > 3.0) tr = 3.0;
                if (tb < 0.5) tb = 0.5; if (tb > 3.0) tb = 3.0;
                m_wb_r = m_wb_r * 0.90 + tr * 0.10;
                m_wb_b = m_wb_b * 0.90 + tb * 0.10;
            }
            if (m_mirror || m_vflip) img = img.mirrored(m_mirror, m_vflip);

            {
                QMutexLocker l(&m_lock);
                m_img = img;
            }
            if (m_view)
                QMetaObject::invokeMethod(m_view, "update", Qt::QueuedConnection);
            xioctl(fd, VIDIOC_QBUF, &b);
        }
        xioctl(fd, VIDIOC_STREAMOFF, &t);
        close(fd);
    }

private:
    QString m_dev;
    QWidget *m_view = nullptr;
    volatile bool m_run = true;
    volatile bool m_mirror = false;
    volatile bool m_vflip = false;
    int m_ccm[9] = { 1732, -667, -40, -230, 1337, -82, -93, -989, 2106 };
    double m_wb_r = 1.16, m_wb_b = 1.30;
    QMutex m_lock;
    QImage m_img;
};

/* ---------------- VideoDisplay ---------------- */
VideoDisplay::VideoDisplay(QWidget *parent, KylinCameraInfo *device)
    : QWidget(parent)
{
    m_camera_mode = photo;
    m_thread = nullptr;
    src_w_h_ratio = 4080.0 / 3072.0;
    Q_UNUSED(device);
}

VideoDisplay::~VideoDisplay() {}

void VideoDisplay::set_src_ratio(unsigned int width, unsigned int height)
{
    if (height) src_w_h_ratio = (double)width / height;
}

void VideoDisplay::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    CamThread *t = (CamThread *)m_thread;
    if (!t) return;
    QImage img = t->frame();
    if (img.isNull()) return;
    QSize sz = size();
    QImage scaled = img.scaled(sz, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    p.drawImage((sz.width() - scaled.width()) / 2,
                (sz.height() - scaled.height()) / 2, scaled);
}

void VideoDisplay::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    update();
}

/* ---------------- KylinCamera ---------------- */
KylinCamera::KylinCamera(QObject *parent) : QObject(parent)
{
    memset(&device_info, 0, sizeof(device_info));
    videoWiget = nullptr;
    m_rate = 48000; m_channels = 2; m_bit_size = 16;
}

KylinCamera::~KylinCamera() {}

int KylinCamera::fourcc(unsigned int format) { return (int)format; }
int KylinCamera::camera_log_init(int) { return 0; }

/* 找一个真正可用的采集设备：优先 camss 的 PIX 节点 */
int KylinCamera::enum_device(V4l2DeviceInfo *device)
{
    if (!device) return -1;

    /* 先按 /sys 名字找 msm_vfe0_video3 / vfe1_video3（PIX 节点） */
    const char *want[] = { "msm_vfe0_video3", "msm_vfe1_video3", NULL };
    char path[64], name[64];

    for (int i = 0; i < 64; i++) {
        snprintf(path, sizeof(path), "/sys/class/video4linux/video%d/name", i);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        bool hit = false;
        if (fgets(name, sizeof(name), f)) {
            name[strcspn(name, "\n")] = 0;
            for (int k = 0; want[k]; k++)
                if (strstr(name, want[k])) { hit = true; break; }
        }
        fclose(f);
        if (!hit) continue;

        snprintf(device->dev_path, sizeof(device->dev_path), "/dev/video%d", i);
        snprintf(device->dev_name, sizeof(device->dev_name), "%s", name);
        device->fd = -1;
        device->cur_index = 0;
        device->fmt_size = 0;
        shimlog("[shim] enum_device -> %s", device->dev_path);
        return 0;
    }

    /* 退路：v4l2loopback */
    if (access("/dev/video40", R_OK) == 0) {
        snprintf(device->dev_path, sizeof(device->dev_path), "/dev/video40");
        snprintf(device->dev_name, sizeof(device->dev_name), "Rear Camera");
        device->fd = -1; device->cur_index = 0; device->fmt_size = 0;
        shimlog("[shim] enum_device -> /dev/video40 (loopback)");
        return 0;
    }
    shimlog("[shim] enum_device: none");
    return -1;
}

VideoDisplay *KylinCamera::create(QWidget *parent, KylinCameraInfo *device)
{
    /* App 传给我们的可能是 camss 的 RDI 节点（MPLANE-only，开流会 EPIPE）。
     * 做法：读它 /sys 里的名字判断属于哪个 VFE，再映射到同一个 VFE 的 PIX 节点。
     *   vfe0 -> 后摄（s5kjn1）
     *   vfe1 -> 前摄（ov32d40）
     * 这样 App 切换前后摄时传不同设备，我们就能真的切过去。 */
    QString dev;
    if (device && device->devname[0]) {
        QString req = (device->devname[0] == '/')
                      ? QString::fromLocal8Bit(device->devname)
                      : QString("/dev/") + QString::fromLocal8Bit(device->devname);

        /* 取 /sys 名字 */
        QString sysname;
        QFile sf(QString("/sys/class/video4linux/%1/name")
                 .arg(req.section('/', -1)));
        if (sf.open(QIODevice::ReadOnly))
            sysname = QString::fromLocal8Bit(sf.readLine()).trimmed();

        int vfe = -1;
        if (sysname.contains("vfe0")) vfe = 0;
        else if (sysname.contains("vfe1")) vfe = 1;
        shimlog("[shim] create 请求=%s sys=%s vfe=%d",
                req.toLocal8Bit().constData(), sysname.toLocal8Bit().constData(), vfe);

        char pth[64];
        const char *want = (vfe == 1) ? "msm_vfe1_video3" : "msm_vfe0_video3";
        QString mapped;
        for (int i = 0; i < 64; i++) {
            snprintf(pth, sizeof(pth), "/sys/class/video4linux/video%d/name", i);
            QFile f(QString::fromLocal8Bit(pth));
            if (!f.open(QIODevice::ReadOnly)) continue;
            QString n = QString::fromLocal8Bit(f.readLine()).trimmed();
            if (n.contains(want)) { mapped = QString("/dev/video%1").arg(i); break; }
        }
        /* App 请求的节点（如 msm_vfe2_video0）和真实摄像头没有一一对应关系，
         * 这里用「请求的设备变了就前后摄轮换」来实现切换按钮。 */
        if (!g_last_req.isEmpty() && req != g_last_req)
            g_is_front = !g_is_front;
        g_last_req = req;
        if (vfe == 1) g_is_front = true;

        const char *want2 = g_is_front ? "msm_vfe1_video3" : "msm_vfe0_video3";
        QString mapped2;
        char pth2[64];
        for (int i = 0; i < 64; i++) {
            snprintf(pth2, sizeof(pth2), "/sys/class/video4linux/video%d/name", i);
            QFile f2(QString::fromLocal8Bit(pth2));
            if (!f2.open(QIODevice::ReadOnly)) continue;
            QString n2 = QString::fromLocal8Bit(f2.readLine()).trimmed();
            if (n2.contains(want2)) { mapped2 = QString("/dev/video%1").arg(i); break; }
        }
        if (!mapped2.isEmpty()) dev = mapped2;
        shimlog("[shim] -> %s (%s)", dev.toLocal8Bit().constData(),
                g_is_front ? "front" : "rear");
    }
    if (dev.isEmpty()) {
        V4l2DeviceInfo tmp;
        memset(&tmp, 0, sizeof(tmp));
        dev = "/dev/video5";
        if (KylinCamera::enum_device(&tmp) == 0 && tmp.dev_path[0])
            dev = QString::fromLocal8Bit(tmp.dev_path);
    }

    videoWiget = new VideoDisplay(parent, device);
    CamThread *t = new CamThread(dev, videoWiget, videoWiget);
    videoWiget->set_thread(t);
    t->start();
    shimlog("[shim] create(%s)", dev.toLocal8Bit().constData());
    return videoWiget;
}

int KylinCamera::camera_set_param(KylinCameraInfo *device)
{
    if (!device) return -1;
    shimlog("[shim] set_param %ux%u", device->width, device->height);
    return 0;
}

int KylinCamera::camera_get_param(KylinCameraInfo *device)
{
    if (!device) return -1;
    device->width = 4080; device->height = 3072;
    device->format = v4l2_fourcc('N', 'V', '1', '2');
    device->fps = 30;
    return 0;
}

int KylinCamera::camera_get_mode()
{
    return videoWiget ? (int)videoWiget->m_camera_mode : (int)photo;
}

int KylinCamera::camera_take_photo(char *photopath)
{
    if (!photopath || !videoWiget) return -1;
    CamThread *t = videoWiget ? (CamThread *)videoWiget->m_thread_ptr() : nullptr;
    if (!t) return -1;
    QImage img = t->frame();
    if (img.isNull()) return -1;
    return img.save(QString::fromLocal8Bit(photopath)) ? 0 : -1;
}

int KylinCamera::camera_start_record(char *, bool) { return 0; }
int KylinCamera::camera_stop_record() { return 0; }
int KylinCamera::camera_record_pause(bool) { return 0; }
long long KylinCamera::camera_get_record_time() { return 0; }

void KylinCamera::camera_display_mirror(bool on)
{
    if (!videoWiget) return;
    CamThread *t = videoWiget ? (CamThread *)videoWiget->m_thread_ptr() : nullptr;
    if (t) t->setMirror(on);
}
void KylinCamera::camera_record_mirror(bool) {}
void KylinCamera::camera_photo_mirror(bool) {}
void KylinCamera::camera_capture_pause() {}
void KylinCamera::camera_capture_restore() {}

int KylinCamera::camera_set_contrl(int, int) { return 0; }
int KylinCamera::camera_get_contrl(int, int *) { return 0; }
int KylinCamera::camera_query_contrl(int, struct v4l2_queryctrl *) { return -1; }

int KylinCamera::camera_audio_init(const QAudioDeviceInfo &) { return 0; }
int KylinCamera::camera_audio_disable() { return 0; }
void KylinCamera::camera_audio_volume_set(qreal) {}
qreal KylinCamera::camera_audio_volume() { return 1.0; }

enum CameraState KylinCamera::camera_get_state(enum CameraOptions)
{
    return CAMERA_CAPTURE_READ;
}
