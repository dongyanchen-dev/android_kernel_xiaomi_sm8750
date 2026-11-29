/* 与厂商 KylinCamera.h 布局一致的镜像声明（去掉 kylinlogger 依赖） */
#ifndef KYLINCAMERA_SHIM_H
#define KYLINCAMERA_SHIM_H

#include <QObject>
#include <QWidget>
#include <QImage>
#include <QAudioInput>
#include <linux/videodev2.h>

#define MAX_WIDTH   1920
#define MAX_HEIGHT  1080

struct TypeFramesizes {
    struct v4l2_frmsizeenum frm_size;
    size_t frm_ivals_len;
    struct v4l2_frmivalenum frm_ivals[10];
};

struct TypePixFormats {
    struct v4l2_fmtdesc fmt;
    size_t frm_sizes_len;
    TypeFramesizes frm_sizes[50];
};

struct V4l2DeviceInfo {
    char dev_path[16];
    char dev_name[32];
    int fd;
    int cur_index;
    TypePixFormats fmt_supported[10];
    int fmt_size;
};

struct KylinCameraInfo {
    char devname[16];
    unsigned int format;
    unsigned int width;
    unsigned int height;
    int fps;
};

enum CameraMode { photo, photos, video };

enum CameraOptions {
    CAMERA_NONE = 0,
    CAMERA_CAPTURE,
    CAMERA_DECODE,
    CAMERA_ENCODE,
    CAMERA_PHOTO
};

enum CameraState {
    CAMERA_STATE_NONE = 0,
    CAMERA_CAPTURE_READ,
    CAMERA_CAPTURE_READ_ERR,
    CAMERA_DECODE_OK,
    CAMERA_DECODE_ERR,
    CAMERA_ENCODE_START,
    CAMERA_ENCODE_STOP,
    CAMERA_PHOTO_BUZY,
    CAMERA_PHOTO_FREE
};

class VideoDisplay;

class KylinCamera : public QObject
{
    Q_OBJECT
public:
    explicit KylinCamera(QObject *parent = nullptr);
    ~KylinCamera();

    V4l2DeviceInfo device_info;

    VideoDisplay *create(QWidget *parent, KylinCameraInfo *device);
    static int enum_device(V4l2DeviceInfo *device);
    static int fourcc(unsigned int format);
    static int camera_log_init(int verbose);

    void camera_capture_pause();
    void camera_capture_restore();
    int camera_set_param(KylinCameraInfo *device);
    int camera_get_param(KylinCameraInfo *device);
    int camera_get_mode();
    int camera_take_photo(char *photopath);
    int camera_start_record(char *videopath, bool hwenc = false);
    int camera_stop_record();
    int camera_record_pause(bool on);
    long long camera_get_record_time();
    int camera_set_contrl(int id, int value);
    int camera_get_contrl(int id, int *pvalue);
    int camera_query_contrl(int id, struct v4l2_queryctrl *pvalue);

    int camera_audio_init(const QAudioDeviceInfo &deviceInfo);
    int camera_audio_disable();

    void camera_audio_volume_set(qreal volume);
    qreal camera_audio_volume();

    enum CameraState camera_get_state(enum CameraOptions opt);
    void camera_display_mirror(bool on);
    void camera_record_mirror(bool on);
    void camera_photo_mirror(bool on);

private:
    VideoDisplay *videoWiget;
    unsigned long m_rate;
    unsigned int m_channels;
    unsigned long m_bit_size;
};

class VideoDisplay : public QWidget
{
    Q_OBJECT
public:
    explicit VideoDisplay(QWidget *parent, KylinCameraInfo *device);
    ~VideoDisplay();

    void set_src_ratio(unsigned int width, unsigned int height);
    void set_thread(void *t) { m_thread = t; }
    void *m_thread_ptr() const { return m_thread; }

    CameraMode m_camera_mode;

protected:
    void paintEvent(QPaintEvent *);
    void resizeEvent(QResizeEvent *event);

private:
    void *m_thread;          /* CamThread* */
    double src_w_h_ratio;
};

#endif
