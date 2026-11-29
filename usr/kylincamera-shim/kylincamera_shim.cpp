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

        while (m_run) {
            struct v4l2_buffer b; memset(&b, 0, sizeof(b));
            memset(planes, 0, sizeof(planes));
            b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
            b.memory = V4L2_MEMORY_MMAP;
            b.m.planes = planes; b.length = 1;
            if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) continue;

            const unsigned char *Y  = (const unsigned char *)bufs[b.index].p;
            const unsigned char *UV = Y + (size_t)W * H;
            /* 采集线程里直接降采样：显示端不需要 12MP，全尺寸处理会让 UI 卡死 */
            const int STEP = 4;
            int DW = W / STEP, DH = H / STEP;
            QImage img(DW, DH, QImage::Format_RGB32);

            float wb_r = 1.16f, wb_b = 1.30f;
            for (int dy = 0; dy < DH; dy++) {
                int y = dy * STEP;
                unsigned int *dst = (unsigned int *)img.scanLine(dy);
                const unsigned char *yrow = Y + (size_t)y * W;
                const unsigned char *urow = UV + (size_t)(y / 2) * W;
                for (int dx = 0; dx < DW; dx++) {
                    int x = dx * STEP;
                    int Yv = yrow[x];
                    int Vv = urow[(x >> 1) * 2] - 128;      /* 驱动是 VU 顺序 */
                    int Uv = urow[(x >> 1) * 2 + 1] - 128;
                    int R = (int)(Yv + 1.402f * Vv);
                    int G = (int)(Yv - 0.344f * Uv - 0.714f * Vv);
                    int B = (int)(Yv + 1.772f * Uv);
                    R = (int)(R * wb_r); B = (int)(B * wb_b);
                    R = R < 0 ? 0 : R > 255 ? 255 : R;
                    G = G < 0 ? 0 : G > 255 ? 255 : G;
                    B = B < 0 ? 0 : B > 255 ? 255 : B;
                    int r2 = (m_ccm[0]*R + m_ccm[1]*G + m_ccm[2]*B) >> 10;
                    int g2 = (m_ccm[3]*R + m_ccm[4]*G + m_ccm[5]*B) >> 10;
                    int b2 = (m_ccm[6]*R + m_ccm[7]*G + m_ccm[8]*B) >> 10;
                    r2 = r2 < 0 ? 0 : r2 > 255 ? 255 : r2;
                    g2 = g2 < 0 ? 0 : g2 > 255 ? 255 : g2;
                    b2 = b2 < 0 ? 0 : b2 > 255 ? 255 : b2;
                    dst[dx] = (0xffu << 24) | (g_tone[r2] << 16) | (g_tone[g2] << 8) | g_tone[b2];
                }
            }
            if (m_mirror) img = img.mirrored(true, false);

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
    int m_ccm[9] = { 1732, -667, -40, -230, 1337, -82, -93, -989, 2106 };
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
    QImage scaled = img.scaled(sz, Qt::KeepAspectRatio, Qt::FastTransformation);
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
    /* App 自己的设备列表可能指向 MPLANE-only 的 RDI 节点（如 video10），
     * 那种节点开了流也会 EPIPE。这里一律用我们自己枚举出的可用节点。 */
    V4l2DeviceInfo tmp;
    memset(&tmp, 0, sizeof(tmp));
    QString dev = "/dev/video5";
    if (KylinCamera::enum_device(&tmp) == 0 && tmp.dev_path[0])
        dev = QString::fromLocal8Bit(tmp.dev_path);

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
