/*
 * piano-camera.c —— 平板内置相机（后摄 / 前摄）
 *
 * 为什么自己写：
 *   - kylin-camera 链接 Qt5Multimedia，启动即 SIGSEGV（无符号，无法定位）
 *   - gst + ffplay 走管道路径，4080x3072@30fps = 564MB/s 全靠软件处理，卡顿
 *   - mainline 没有 3A，需要自己做曝光 / 白平衡 / 对焦
 *
 * 做法：
 *   直接 V4L2 取 NV12 → RGB 域白平衡 + 饱和度 + 色调映射 → 最近邻缩放 →
 *   XShm 送到 X11。只处理输出分辨率（~1M 像素/帧），30fps 无压力。
 *
 * 已实现的“伪 3A”（全部在主循环里按帧自适应）：
 *   AE  —— 高光优先测光，先调曝光后调增益
 *   AWB —— 固定通道增益（RGB 域 von Kries），实测 R×1.16 / B×1.30
 *   AF  —— 启动时对比度爬山（粗扫 + 细扫），按 f 重新对焦
 *
 * 用法：
 *   piano-camera [后摄|前摄]
 *   按键：q 退出  s 切换前后摄  f 重新对焦
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <math.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <signal.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <linux/videodev2.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>

#define DEV      "/dev/video5"
#define SRC_W    4080
#define SRC_H    3072
#define DST_W    1200
#define DST_H     900
#define NBUF     4

#define CID_FOCUS_ABSOLUTE 0x009a090a
#define CID_ANALOGUE_GAIN  0x009e0903

/* 白平衡：mainline 无 AWB，这里实现灰度世界 + 高光白点混合的自动白平衡。
 * wb_r / wb_b 每 8 帧根据画面统计更新一次，带阻尼避免闪烁。 */
static float wb_r = 1.16f;
static float wb_b = 1.30f;
/* 每帧累加，用于 AWB 统计 */
static double awb_sr = 0, awb_sg = 0, awb_sb = 0;
static long   awb_n  = 0;
/* 色彩校正矩阵（CCM），Q10 定点，camera RGB -> sRGB。
 * 数值来自社区 mainline 移植（yzddmr6/xiaomipad-8pro-mainline）,
 * 他们对 stock 调校矩阵取平均得到：
 *   rear  (s5kjn1): {1732,-667,-40,-230,1337,-82,-93,-989,2106}
 *   front (ov32d40):{1649,-375,-251,-245,1525,-255,-169,-308,1501}
 * 有了 CCM 之后饱和度就是 1:1，不需要再手调。 */
static const int ccm_rear[9]  = { 1732, -667, -40, -230, 1337, -82, -93, -989, 2106 };
static const int ccm_front[9] = { 1649, -375, -251, -245, 1525, -255, -169, -308, 1501 };
static const int *g_ccm = ccm_rear;
static float saturation = 1.0f;

static volatile sig_atomic_t g_quit = 0;
static Atom g_wm_delete;
static void on_signal(int sig) { (void)sig; g_quit = 1; }

static int sensor_fd = -1;
static int vcm_fd = -1;

struct buf { void *start; size_t len; };

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do { r = ioctl(fd, req, arg); } while (r == -1 && errno == EINTR);
    return r;
}

static int set_ctrl(int fd, unsigned id, int val)
{
    struct v4l2_control c;
    c.id = id; c.value = val;
    return xioctl(fd, VIDIOC_S_CTRL, &c);
}

/* 按名字在 /sys/class/video4linux 里找 subdev 编号 */
static int find_subdev(const char *needle)
{
    char path[128], name[64];
    for (int i = 0; i < 64; i++) {
        snprintf(path, sizeof(path), "/sys/class/video4linux/v4l-subdev%d/name", i);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(name, sizeof(name), f) && strstr(name, needle)) {
            fclose(f);
            return i;
        }
        fclose(f);
    }
    return -1;
}

/* 色调映射：模拟 Android ISP 的高光软压缩。
 * mainline 线性输出，>255 直接削顶 -> 太阳直射一片死白。
 * 这里用软膝把 0.75 以上压进去，再把中间调提亮一点。 */
static unsigned char tone_lut[256];

static void build_tone_lut(void)
{
    for (int i = 0; i < 256; i++) {
        float x = i / 255.0f;
        if (x > 0.75f) x = 0.75f + 0.25f * tanhf((x - 0.75f) / 0.25f);
        x = powf(x, 0.85f);
        int v = (int)(x * 255.0f + 0.5f);
        tone_lut[i] = v < 0 ? 0 : v > 255 ? 255 : v;
    }
}

static void yuv2rgb_block(const unsigned char *ybase, const unsigned char *uvbase,
                          unsigned char *out, int dst_w, int src_w,
                          int step_x, int step_y)
{
    for (int x = 0; x < dst_w; x++) {
        int x0 = x * step_x;
        int Ys = 0, Us = 0, Vs = 0, n = 0;
        for (int dy = 0; dy < step_y; dy++) {
            const unsigned char *row = ybase + (size_t)dy * src_w;
            const unsigned char *urow = uvbase + (size_t)(dy / 2) * src_w;
            for (int dx = 0; dx < step_x; dx++) {
                int sx = x0 + dx;
                if (sx >= src_w) break;
                Ys += row[sx];
                /* 驱动给的 NV12 实际是 VU 顺序：先 V 后 U */
                Vs += urow[(sx >> 1) * 2];
                Us += urow[(sx >> 1) * 2 + 1];
                n++;
            }
        }
        if (!n) n = 1;
        int Y = Ys / n;
        int v = Vs / n - 128;
        int u = Us / n - 128;

        int R = (int)(Y + 1.402f * v);
        int G = (int)(Y - 0.344f * u - 0.714f * v);
        int B = (int)(Y + 1.772f * u);

        R = (int)(R * wb_r);
        B = (int)(B * wb_b);
        if (R < 0) R = 0; else if (R > 255) R = 255;
        if (G < 0) G = 0; else if (G > 255) G = 255;
        if (B < 0) B = 0; else if (B > 255) B = 255;

        /* 色彩校正矩阵：相机 RGB -> sRGB（Q10） */
        {
            int r0 = (g_ccm[0] * R + g_ccm[1] * G + g_ccm[2] * B) >> 10;
            int g0 = (g_ccm[3] * R + g_ccm[4] * G + g_ccm[5] * B) >> 10;
            int b0 = (g_ccm[6] * R + g_ccm[7] * G + g_ccm[8] * B) >> 10;
            R = r0 < 0 ? 0 : r0 > 255 ? 255 : r0;
            G = g0 < 0 ? 0 : g0 > 255 ? 255 : g0;
            B = b0 < 0 ? 0 : b0 > 255 ? 255 : b0;
        }

        int gray = (299 * R + 587 * G + 114 * B) / 1000;
        R = gray + (int)(saturation * (R - gray));
        G = gray + (int)(saturation * (G - gray));
        B = gray + (int)(saturation * (B - gray));

        if (B < 0) B = 0; else if (B > 255) B = 255;
        if (G < 0) G = 0; else if (G > 255) G = 255;
        if (R < 0) R = 0; else if (R > 255) R = 255;

        if (Y > 30 && Y < 230) { awb_sr += R; awb_sg += G; awb_sb += B; awb_n++; }
        out[x*4+0] = tone_lut[B];
        out[x*4+1] = tone_lut[G];
        out[x*4+2] = tone_lut[R];
        out[x*4+3] = 255;
    }
}

/* 清晰度：中心区域的 |水平梯度| 之和。用于自动对焦。 */
static long sharpness(const unsigned char *Y)
{
    long sum = 0;
    int x0 = SRC_W / 4, x1 = SRC_W * 3 / 4;
    int y0 = SRC_H / 4, y1 = SRC_H * 3 / 4;
    for (int y = y0; y < y1; y += 8) {
        const unsigned char *row = Y + (size_t)y * SRC_W;
        for (int x = x0; x < x1; x += 2)
            sum += abs((int)row[x] - (int)row[x + 1]);
    }
    return sum;
}

/* 取一帧并返回 Y 平面指针（跳过几帧让曝光/对焦稳定） */
static const unsigned char *grab_frame(int fd, struct buf *bufs,
                                       struct v4l2_plane *planes, int skip)
{
    struct v4l2_buffer b;
    const unsigned char *last = NULL;
    for (int i = 0; i <= skip; i++) {
        memset(&b, 0, sizeof(b));
        memset(planes, 0, NBUF * sizeof(*planes));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        b.memory = V4L2_MEMORY_MMAP;
        b.m.planes = planes; b.length = 1;
        if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) continue;
        last = bufs[b.index].start;
        xioctl(fd, VIDIOC_QBUF, &b);
    }
    return last;
}

/* 自动对焦：粗扫 0..1023 步进 85，再在最佳点附近细扫 */
static int autofocus(int fd, struct buf *bufs, struct v4l2_plane *planes)
{
    if (vcm_fd < 0) return -1;

    /* 暗光保护：噪点会主导对比度指标，此时对焦必然跑偏 */
    const unsigned char *probe = grab_frame(fd, bufs, planes, 3);
    if (probe) {
        long sum = 0; int cnt = 0;
        for (int yy = 0; yy < SRC_H; yy += 32)
            for (int xx = 0; xx < SRC_W; xx += 32) { sum += probe[yy * SRC_W + xx]; cnt++; }
        int mean = cnt ? (int)(sum / cnt) : 0;
        if (mean < 45) {
            fprintf(stderr, "画面太暗（均值 %d），跳过自动对焦\n", mean);
            return -1;
        }
    }

    int best_f = -1; long best_s = -1;

    for (int f = 0; f <= 1023; f += 85) {
        set_ctrl(vcm_fd, CID_FOCUS_ABSOLUTE, f);
        const unsigned char *Y = grab_frame(fd, bufs, planes, 2);
        if (!Y) continue;
        long s = sharpness(Y);
        if (s > best_s) { best_s = s; best_f = f; }
    }
    if (best_f < 0) return -1;

    int lo = best_f - 85; if (lo < 0) lo = 0;
    int hi = best_f + 85; if (hi > 1023) hi = 1023;
    for (int f = lo; f <= hi; f += 17) {
        set_ctrl(vcm_fd, CID_FOCUS_ABSOLUTE, f);
        const unsigned char *Y = grab_frame(fd, bufs, planes, 2);
        if (!Y) continue;
        long s = sharpness(Y);
        if (s > best_s) { best_s = s; best_f = f; }
    }
    set_ctrl(vcm_fd, CID_FOCUS_ABSOLUTE, best_f);
    fprintf(stderr, "对焦完成: focus=%d 清晰度=%ld\n", best_f, best_s);
    return best_f;
}

int main(int argc, char **argv)
{
    const char *who = argc > 1 ? argv[1] : "后摄";
    int is_front = strcmp(who, "前摄") == 0;

    build_tone_lut();
    g_ccm = is_front ? ccm_front : ccm_rear;

    /* 传感器 / 对焦马达（失败就退化为固定值） */
    int sidx = find_subdev(is_front ? "ov32d40" : "s5kjn1");
    if (sidx >= 0) {
        char p[64]; snprintf(p, sizeof(p), "/dev/v4l-subdev%d", sidx);
        sensor_fd = open(p, O_RDWR);
        if (sensor_fd < 0) fprintf(stderr, "警告: 打不开 %s（AE 失效）\n", p);
    }
    int vidx = find_subdev("dw9768");
    if (vidx >= 0) {
        char p[64]; snprintf(p, sizeof(p), "/dev/v4l-subdev%d", vidx);
        vcm_fd = open(p, O_RDWR);
        if (vcm_fd < 0) fprintf(stderr, "警告: 打不开 %s（AF 失效）\n", p);
    }
    if (sensor_fd >= 0) {
        set_ctrl(sensor_fd, CID_ANALOGUE_GAIN, 192);
        set_ctrl(sensor_fd, V4L2_CID_EXPOSURE, 2500);
    }

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "无法打开 X display\n"); return 1; }
    int scr = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0,
                                     DST_W, DST_H, 1,
                                     BlackPixel(dpy, scr), BlackPixel(dpy, scr));
    XStoreName(dpy, win, "摄像头");
    XSelectInput(dpy, win, KeyPressMask | ExposureMask | StructureNotifyMask);
    XMapWindow(dpy, win);

    /* 点窗口关闭按钮或收到 SIGTERM 时走干净退出，避免留下坏的 pipeline */
    g_wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &g_wm_delete, 1);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    XShmSegmentInfo shm;
    XImage *img = XShmCreateImage(dpy, DefaultVisual(dpy, scr), 24, ZPixmap,
                                  NULL, &shm, DST_W, DST_H);
    shm.shmid = shmget(IPC_PRIVATE, img->bytes_per_line * DST_H, IPC_CREAT | 0600);
    shm.shmaddr = img->data = shmat(shm.shmid, NULL, 0);
    shm.readOnly = False;
    if (!XShmAttach(dpy, &shm)) { fprintf(stderr, "XShmAttach 失败\n"); return 1; }
    XSync(dpy, False);

    int fd = open(DEV, O_RDWR);
    if (fd < 0) { perror("打开摄像头"); return 1; }

    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    fmt.fmt.pix_mp.width = SRC_W;
    fmt.fmt.pix_mp.height = SRC_H;
    fmt.fmt.pix_mp.pixelformat = v4l2_fourcc('N','V','1','2');
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) { perror("S_FMT"); return 1; }
    fprintf(stderr, "S_FMT 结果: %ux%u fmt=%c%c%c%c planes=%u sizeimage=%u\n",
            fmt.fmt.pix_mp.width, fmt.fmt.pix_mp.height,
            (fmt.fmt.pix_mp.pixelformat)&0xff,
            ((fmt.fmt.pix_mp.pixelformat)>>8)&0xff,
            ((fmt.fmt.pix_mp.pixelformat)>>16)&0xff,
            ((fmt.fmt.pix_mp.pixelformat)>>24)&0xff,
            fmt.fmt.pix_mp.num_planes, fmt.fmt.pix_mp.plane_fmt[0].sizeimage);

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = NBUF;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0) { perror("REQBUFS"); return 1; }

    struct buf bufs[NBUF];
    struct v4l2_plane planes[NBUF];
    for (unsigned i = 0; i < req.count; i++) {
        struct v4l2_buffer b; memset(&b, 0, sizeof(b));
        memset(planes, 0, sizeof(planes));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        b.memory = V4L2_MEMORY_MMAP; b.index = i;
        b.m.planes = planes; b.length = 1;
        if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0) { perror("QUERYBUF"); return 1; }
        bufs[i].len = planes[0].length;
        bufs[i].start = mmap(NULL, planes[0].length, PROT_READ | PROT_WRITE,
                             MAP_SHARED, fd, planes[0].m.mem_offset);
        if (bufs[i].start == MAP_FAILED) { perror("mmap"); return 1; }
        if (xioctl(fd, VIDIOC_QBUF, &b) < 0) { perror("QBUF"); return 1; }
    }

    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) { perror("STREAMON"); return 1; }

    fprintf(stderr, "相机就绪（%s）。q 退出，s 切换前后摄，f 重新对焦\n", who);

    autofocus(fd, bufs, planes);

    double cur_exposure = 2500, cur_gain = 192;
    unsigned long frames = 0;
    time_t t0 = time(NULL);

    for (; !g_quit; ) {
        struct v4l2_buffer b; memset(&b, 0, sizeof(b));
        memset(planes, 0, sizeof(planes));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        b.memory = V4L2_MEMORY_MMAP;
        b.m.planes = planes; b.length = 1;
        if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) continue;

        const unsigned char *base = bufs[b.index].start;
        const unsigned char *Y = base;
        const unsigned char *UV = base + (size_t)SRC_W * SRC_H;

        /* 自动曝光：高光优先测光（每 4 帧一次） */
        if (sensor_fd >= 0 && (frames % 4) == 0) {
            long sum = 0; int cnt = 0, clip = 0;
            for (int yy = 0; yy < SRC_H; yy += 24)
                for (int xx = 0; xx < SRC_W; xx += 24) {
                    int v = Y[(size_t)yy * SRC_W + xx];
                    sum += v; cnt++;
                    if (v > 248) clip++;
                }
            int mean = (int)(sum / cnt);
            int clip_pct = clip * 100 / cnt;

            if (clip_pct > 1 || mean > 125) {
                if (cur_exposure > 600) cur_exposure -= cur_exposure / 4 + 20;
                else if (cur_gain > 32)  cur_gain -= cur_gain / 6 + 4;
                else                     cur_exposure -= cur_exposure / 6 + 10;
            } else if (mean < 80 && clip_pct == 0) {
                if (cur_exposure < 4266) cur_exposure += cur_exposure / 5 + 30;
                else if (cur_gain < 2048) cur_gain += cur_gain / 6 + 8;
            }
            if (cur_exposure > 4266) cur_exposure = 4266;
            if (cur_exposure < 8)    cur_exposure = 8;
            if (cur_gain > 2048)     cur_gain = 2048;
            if (cur_gain < 32)       cur_gain = 32;
            set_ctrl(sensor_fd, V4L2_CID_EXPOSURE, (int)cur_exposure);
            set_ctrl(sensor_fd, CID_ANALOGUE_GAIN, (int)cur_gain);
        }

        /* 自动白平衡（灰度世界）：每 8 帧更新一次，带阻尼 */
        if ((frames % 8) == 7 && awb_n > 1000) {
            double mr = awb_sr / awb_n, mg = awb_sg / awb_n, mb = awb_sb / awb_n;
            if (mr > 1 && mg > 1 && mb > 1) {
                /* 目标：三通道均值相等 */
                double tr = wb_r * mg / mr;
                double tb = wb_b * mg / mb;
                /* 单次最多变化 12%，并限制在合理范围 */
                double lo = 0.5, hi = 3.0;
                if (tr < lo) tr = lo; if (tr > hi) tr = hi;
                if (tb < lo) tb = lo; if (tb > hi) tb = hi;
                wb_r = (float)(wb_r * 0.88 + tr * 0.12);
                wb_b = (float)(wb_b * 0.88 + tb * 0.12);
            }
        }
        if ((frames % 8) == 0) { awb_sr = awb_sg = awb_sb = 0; awb_n = 0; }

        int step_y = SRC_H / DST_H;
        if (step_y < 1) step_y = 1;
        {
            int step_x = SRC_W / DST_W;
            if (step_x < 1) step_x = 1;
            if (step_y < 1) step_y = 1;
            for (int y = 0; y < DST_H; y++) {
                const unsigned char *sy = Y + (size_t)(y * step_y) * SRC_W;
                const unsigned char *suv = UV + ((size_t)(y * step_y) / 2) * SRC_W;
                unsigned char *dst = (unsigned char *)img->data + y * img->bytes_per_line;
                yuv2rgb_block(sy, suv, dst, DST_W, SRC_W, step_x, step_y);
            }
        }
        XShmPutImage(dpy, win, DefaultGC(dpy, scr), img, 0, 0, 0, 0,
                     DST_W, DST_H, False);
        XFlush(dpy);
        xioctl(fd, VIDIOC_QBUF, &b);
        frames++;

        while (XPending(dpy)) {
            XEvent e; XNextEvent(dpy, &e);
            if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == g_wm_delete)
                goto done;
            if (e.type == KeyPress) {
                char k[8] = {0};
                XLookupString(&e.xkey, k, sizeof(k), NULL, NULL);
                if (k[0] == 'q') goto done;
                if (k[0] == 'f') autofocus(fd, bufs, planes);
                if (k[0] == 's') {
                    char cmd[256];
                    snprintf(cmd, sizeof(cmd),
                             "sudo -n /usr/local/bin/piano-camera-select %s 2>/dev/null",
                             is_front ? "rear" : "front");
                    system(cmd);
                    fprintf(stderr, "切换相机...\n");
                }
            }
        }
        if (frames % 60 == 0 && time(NULL) - t0 > 0)
            fprintf(stderr, "%.1f fps  exp=%.0f gain=%.0f\n",
                    frames / (double)(time(NULL) - t0), cur_exposure, cur_gain);
    }
done:
    xioctl(fd, VIDIOC_STREAMOFF, &type);
    close(fd);
    if (sensor_fd >= 0) close(sensor_fd);
    if (vcm_fd >= 0) close(vcm_fd);
    XShmDetach(dpy, &shm);
    XDestroyImage(img);
    shmdt(shm.shmaddr);
    shmctl(shm.shmid, IPC_RMID, 0);
    XCloseDisplay(dpy);
    return 0;
}
