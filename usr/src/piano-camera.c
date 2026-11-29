/*
 * piano-camera.c —— 平板内置相机（后摄 / 前摄）
 *
 * 为什么自己写：
 *   - kylin-camera 链接 Qt5Multimedia，启动即 SIGSEGV（无符号，无法定位）
 *   - gst + ffplay 走管道路径，4080x3072@30fps = 564MB/s 全靠软件处理，卡顿
 *   - mainline 没有 3A，画面偏绿，需要在 YUV 域做白平衡
 *
 * 做法：
 *   直接 V4L2 取 NV12 → 在 UV 平面做增益（等效白平衡）→ 最近邻缩放 →
 *   XShm 送到 X11。只处理输出分辨率（~1M 像素/帧），30fps 无压力。
 *
 * 用法：
 *   piano-camera [后摄|前摄]
 *   按键：q 退出，s 切换前后摄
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

/* 白平衡：mainline 无 AWB，实测 G 比 R/B 高约 18%，
 * 在 YUV 域放大 U/V 即可抬 R/B 并压低 G */
static float gain_u = 1.18f;
static float gain_v = 1.18f;

struct buf { void *start; size_t len; };

static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do { r = ioctl(fd, req, arg); } while (r == -1 && errno == EINTR);
    return r;
}


/* 色调映射：模拟 Android ISP 的高光软压缩。
 * mainline 线性输出，>255 直接削顶 -> 太阳直射一片死白。
 * 这里用软膝把 0.75 以上压进去，再把中间调提亮一点。 */
static unsigned char tone_lut[256];
static int tone_lut_ready = 0;

static void build_tone_lut(void)
{
    for (int i = 0; i < 256; i++) {
        float x = i / 255.0f;
        if (x > 0.75f) x = 0.75f + 0.25f * tanhf((x - 0.75f) / 0.25f);
        x = powf(x, 0.85f);
        int v = (int)(x * 255.0f + 0.5f);
        tone_lut[i] = v < 0 ? 0 : v > 255 ? 255 : v;
    }
    tone_lut_ready = 1;
}

static void yuv2rgb_row(const unsigned char *y, const unsigned char *uv,
                        unsigned char *out, int dst_w, int src_w,
                        float gu, float gv)
{
    int step_x = src_w / dst_w;
    if (step_x < 1) step_x = 1;
    for (int x = 0; x < dst_w; x++) {
        int sx = x * step_x;
        int Y = y[sx];
        int u = uv[(sx >> 1) * 2] - 128;
        int v = uv[(sx >> 1) * 2 + 1] - 128;
        float U = u * gu, V = v * gv;
        int R = (int)(Y + 1.402f * V);
        int G = (int)(Y - 0.344f * U - 0.714f * V);
        int B = (int)(Y + 1.772f * U);
        if (B < 0) B = 0; else if (B > 255) B = 255;
        if (G < 0) G = 0; else if (G > 255) G = 255;
        if (R < 0) R = 0; else if (R > 255) R = 255;
        out[x*4+0] = tone_lut[B];
        out[x*4+1] = tone_lut[G];
        out[x*4+2] = tone_lut[R];
        out[x*4+3] = 255;
    }
}

int main(int argc, char **argv)
{
    const char *who = argc > 1 ? argv[1] : "后摄";

    build_tone_lut();

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "无法打开 X display\n"); return 1; }
    int scr = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0,
                                     DST_W, DST_H, 1,
                                     BlackPixel(dpy, scr), BlackPixel(dpy, scr));
    XStoreName(dpy, win, "摄像头");
    XSelectInput(dpy, win, KeyPressMask | ExposureMask | StructureNotifyMask);
    XMapWindow(dpy, win);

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
    }
    for (unsigned i = 0; i < req.count; i++) {
        struct v4l2_buffer b; memset(&b, 0, sizeof(b));
        memset(planes, 0, sizeof(planes));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        b.memory = V4L2_MEMORY_MMAP; b.index = i;
        b.m.planes = planes; b.length = 1;
        xioctl(fd, VIDIOC_QBUF, &b);
    }
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) { perror("STREAMON"); return 1; }

    fprintf(stderr, "相机就绪（%s）。q 退出，s 切换前后摄\n", who);

    int step_y = SRC_H / DST_H;
    if (step_y < 1) step_y = 1;
    unsigned char *row = malloc(DST_W * 4);
    time_t t0 = time(NULL); int frames = 0;

    for (;;) {
        fd_set fds; FD_ZERO(&fds); FD_SET(fd, &fds);
        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
        if (select(fd + 1, &fds, NULL, NULL, &tv) <= 0) continue;

        struct v4l2_buffer b; memset(&b, 0, sizeof(b));
        memset(planes, 0, sizeof(planes));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        b.memory = V4L2_MEMORY_MMAP;
        b.m.planes = planes; b.length = 1;
        if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) continue;

        const unsigned char *base = bufs[b.index].start;
        const unsigned char *Y = base;
        const unsigned char *UV = base + SRC_W * SRC_H;

        for (int y = 0; y < DST_H; y++) {
            const unsigned char *sy = Y + (y * step_y) * SRC_W;
            const unsigned char *suv = UV + ((y * step_y) / 2) * SRC_W;
            unsigned char *dst = (unsigned char *)img->data + y * img->bytes_per_line;
            yuv2rgb_row(sy, suv, dst, DST_W, SRC_W, gain_u, gain_v);
        }
        XShmPutImage(dpy, win, DefaultGC(dpy, scr), img, 0, 0, 0, 0,
                     DST_W, DST_H, False);
        XFlush(dpy);
        xioctl(fd, VIDIOC_QBUF, &b);
        frames++;

        while (XPending(dpy)) {
            XEvent e; XNextEvent(dpy, &e);
            if (e.type == KeyPress) {
                char k[8] = {0};
                XLookupString(&e.xkey, k, sizeof(k), NULL, NULL);
                if (k[0] == 'q') goto done;
                if (k[0] == 's') {
                    int front = strcmp(who, "前摄") == 0;
                    char cmd[256];
                    snprintf(cmd, sizeof(cmd),
                             "pkexec /usr/local/bin/piano-camera-select %s 2>/dev/null",
                             front ? "rear" : "front");
                    system(cmd);
                    fprintf(stderr, "切换相机...\n");
                }
            }
        }
        if (frames % 60 == 0 && time(NULL) - t0 > 0)
            fprintf(stderr, "%.1f fps\n", frames / (double)(time(NULL) - t0));
    }
done:
    xioctl(fd, VIDIOC_STREAMOFF, &type);
    close(fd);
    XShmDetach(dpy, &shm);
    XDestroyImage(img);
    shmdt(shm.shmaddr);
    shmctl(shm.shmid, IPC_RMID, 0);
    XCloseDisplay(dpy);
    return 0;
}
