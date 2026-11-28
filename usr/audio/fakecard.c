/*
 * libfakecard.so — 让 ukui-control-center 的 libaudio.so 能列出音频设备
 *
 * 背景：
 *   GFB 的 PA 用 module-alsa-sink 驱动 4 声道（module-alsa-card 在 sm8750 上
 *   初始化失败："Failed to find a working profile"），因此 PA 里没有 card 对象，
 *   而 sink/source 的 card 字段都是 PA_INVALID_INDEX。
 *
 *   ukui-control-center 的 libaudio.so 逻辑：
 *     1. pa_context_get_card_info_list()  -> 拿 card 列表填"选择输出/输入设备"
 *     2. pa_context_get_sink_info_list()  -> 拿 sink，用 sink->card 匹配 card
 *   没有 card + sink 的 card 字段无效  -> 下拉框永远空白
 *
 * 做法（三个 hook）：
 *   A. pa_context_get_card_info_list       -> 插入一个伪造 card（index=0）
 *   B. pa_context_get_sink_info_{list,by_*} -> 把 sink->card 改成 0，description 美化
 *   C. pa_context_get_source_info_{list,by_*} -> 同上（输入设备）
 *
 * 全程保持"只发一次 eol"，不打乱上层计数。
 *
 * 用法：
 *   LD_PRELOAD=/usr/local/lib/libfakecard.so ukui-control-center
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <stdio.h>
#include <pulse/introspect.h>

#define FAKE_CARD_INDEX 0u

/* ================= 伪造 card ================= */
static pa_card_info *build_fake_card(void) {
    static pa_card_profile_info  p1;
    static pa_card_profile_info2 p2;
    static pa_card_profile_info2 *pa2_arr[2];
    /* 关键：下拉框读的是 card->ports，n_ports=0 会被直接 remove 掉 */
    static pa_card_port_info  port_out;
    static pa_card_port_info  port_in;
    static pa_card_port_info *ports_arr[3];
    static pa_card_info info;
    static pa_proplist *pl = NULL;
    static int built = 0;

    if (built) return &info;
    built = 1;

    memset(&p1, 0, sizeof(p1));
    p1.name        = "output:analog-surround-40";
    p1.description = "Analog Surround 4.0";
    p1.n_sinks     = 1;
    p1.n_sources   = 0;
    p1.priority    = 100;

    memset(&p2, 0, sizeof(p2));
    p2.name        = "output:analog-surround-40";
    p2.description = "Analog Surround 4.0";
    p2.n_sinks     = 1;
    p2.n_sources   = 0;
    p2.priority    = 100;
    p2.available   = PA_PORT_AVAILABLE_YES;      /* 非零即可用 */

    pa2_arr[0] = &p2;
    pa2_arr[1] = NULL;

    /* 输出端口：direction=1(OUTPUT)，available 必须 != PA_PORT_AVAILABLE_NO(1) */
    memset(&port_out, 0, sizeof(port_out));
    port_out.name        = "analog-output";
    port_out.description = "扬声器";
    port_out.priority    = 100;
    port_out.available   = PA_PORT_AVAILABLE_YES;   /* 2 */
    port_out.direction   = PA_DIRECTION_OUTPUT;     /* 1 */
    port_out.profiles2   = pa2_arr;

    /* 输入端口：direction=2(INPUT) */
    memset(&port_in, 0, sizeof(port_in));
    port_in.name        = "analog-input";
    port_in.description = "内置麦克风";
    port_in.priority    = 100;
    port_in.available   = PA_PORT_AVAILABLE_YES;
    port_in.direction   = PA_DIRECTION_INPUT;       /* 2 */
    port_in.profiles2   = pa2_arr;

    ports_arr[0] = &port_out;
    ports_arr[1] = &port_in;
    ports_arr[2] = NULL;

    pa_proplist* (*pl_new)(void) = dlsym(RTLD_NEXT, "pa_proplist_new");
    int (*pl_sets)(pa_proplist*, const char*, const char*) = dlsym(RTLD_NEXT, "pa_proplist_sets");
    if (pl_new) {
        pl = pl_new();
        if (pl && pl_sets) {
            pl_sets(pl, "device.description", "Piano Speakers");
            pl_sets(pl, "device.api", "alsa");
            pl_sets(pl, "device.class", "sound");
            pl_sets(pl, "device.bus", "platform");
            pl_sets(pl, "card.description", "Piano Speakers");
        }
    }

    memset(&info, 0, sizeof(info));
    info.index           = FAKE_CARD_INDEX;
    info.name            = "piano";
    info.owner_module    = 0;
    info.driver          = "module-alsa-sink";
    info.n_profiles      = 1;
    info.profiles        = &p1;
    info.active_profile  = &p1;
    info.proplist        = pl;
    info.n_ports         = 2;
    info.ports           = ports_arr;
    info.profiles2       = pa2_arr;
    info.active_profile2 = &p2;

    return &info;
}

/* ================= A. card 列表 ================= */
static pa_card_info_cb_t g_card_cb = NULL;
static void *g_card_ud = NULL;

static void card_my_cb(pa_context *c, const pa_card_info *i, int eol, void *ud) {
    (void)i; (void)ud;
    if (!eol) return;
    if (!g_card_cb) return;
    /* 真实列表结束 -> 插入伪造 card + 唯一 eol */
    pa_card_info *fake = build_fake_card();
    g_card_cb(c, fake, 0, g_card_ud);
    g_card_cb(c, fake, 1, g_card_ud);
}

pa_operation* pa_context_get_card_info_list(pa_context *c, pa_card_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, pa_card_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_card_info_list");
    FILE *fp = fopen("/tmp/fakecard.log", "a");
    if (fp) { fprintf(fp, "card_list hooked\n"); fclose(fp); }
    g_card_cb = cb; g_card_ud = userdata;
    if (real) return real(c, card_my_cb, userdata);
    return NULL;
}

/* 上层往往先读 sink->card 索引，再调 by_index 取 card 详情 */
pa_operation* pa_context_get_card_info_by_index(pa_context *c, uint32_t idx, pa_card_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, uint32_t, pa_card_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_card_info_by_index");
    FILE *fp = fopen("/tmp/fakecard.log", "a");
    if (fp) { fprintf(fp, "card_by_index idx=%u\n", idx); fclose(fp); }
    if (idx == FAKE_CARD_INDEX)
        return pa_context_get_card_info_list(c, cb, userdata);   /* 复用 list 的 hook */
    if (real) return real(c, idx, cb, userdata);
    return NULL;
}

pa_operation* pa_context_get_card_info_by_name(pa_context *c, const char *name, pa_card_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, const char*, pa_card_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_card_info_by_name");
    FILE *fp = fopen("/tmp/fakecard.log", "a");
    if (fp) { fprintf(fp, "card_by_name name=%s\n", name ? name : "(null)"); fclose(fp); }
    if (name && strcmp(name, "piano") == 0)
        return pa_context_get_card_info_list(c, cb, userdata);
    if (real) return real(c, name, cb, userdata);
    return NULL;
}

/* ================= B. sink（输出设备） ================= */
static pa_sink_info_cb_t g_sink_cb = NULL;
static void *g_sink_ud = NULL;

static void sink_fix(pa_context *c, const pa_sink_info *i, int eol, void *ud) {
    (void)ud;
    if (!g_sink_cb) return;
    if (eol) { g_sink_cb(c, i, eol, g_sink_ud); return; }
    pa_sink_info copy = *i;
    copy.card = FAKE_CARD_INDEX;                 /* 关联到伪造 card */
    if (strcmp(i->name, "piano") == 0)
        copy.description = "Piano 四扬声器 (4ch)";
    g_sink_cb(c, &copy, 0, g_sink_ud);
}

pa_operation* pa_context_get_sink_info_list(pa_context *c, pa_sink_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, pa_sink_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_sink_info_list");
    g_sink_cb = cb; g_sink_ud = userdata;
    if (real) return real(c, sink_fix, userdata);
    return NULL;
}

pa_operation* pa_context_get_sink_info_by_name(pa_context *c, const char *name, pa_sink_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, const char*, pa_sink_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_sink_info_by_name");
    g_sink_cb = cb; g_sink_ud = userdata;
    if (real) return real(c, name, sink_fix, userdata);
    return NULL;
}

pa_operation* pa_context_get_sink_info_by_index(pa_context *c, uint32_t idx, pa_sink_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, uint32_t, pa_sink_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_sink_info_by_index");
    g_sink_cb = cb; g_sink_ud = userdata;
    if (real) return real(c, idx, sink_fix, userdata);
    return NULL;
}

/* ================= C. source（输入设备） ================= */
static pa_source_info_cb_t g_src_cb = NULL;
static void *g_src_ud = NULL;

static void source_fix(pa_context *c, const pa_source_info *i, int eol, void *ud) {
    (void)ud;
    if (!g_src_cb) return;
    if (eol) { g_src_cb(c, i, eol, g_src_ud); return; }
    pa_source_info copy = *i;
    copy.card = FAKE_CARD_INDEX;
    if (strstr(i->name, "monitor") != NULL)
        copy.description = "Piano 输出监听 (4ch)";
    g_src_cb(c, &copy, 0, g_src_ud);
}

pa_operation* pa_context_get_source_info_list(pa_context *c, pa_source_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, pa_source_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_source_info_list");
    g_src_cb = cb; g_src_ud = userdata;
    if (real) return real(c, source_fix, userdata);
    return NULL;
}

pa_operation* pa_context_get_source_info_by_name(pa_context *c, const char *name, pa_source_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, const char*, pa_source_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_source_info_by_name");
    g_src_cb = cb; g_src_ud = userdata;
    if (real) return real(c, name, source_fix, userdata);
    return NULL;
}

pa_operation* pa_context_get_source_info_by_index(pa_context *c, uint32_t idx, pa_source_info_cb_t cb, void *userdata) {
    static pa_operation* (*real)(pa_context*, uint32_t, pa_source_info_cb_t, void*) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "pa_context_get_source_info_by_index");
    g_src_cb = cb; g_src_ud = userdata;
    if (real) return real(c, idx, source_fix, userdata);
    return NULL;
}
