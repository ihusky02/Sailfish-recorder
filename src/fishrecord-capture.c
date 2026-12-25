/*
 * FishRecord — Native Sailfish OS Lipstick Wayland Screen Capture Engine
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Captures frames directly from Sailfish OS Lipstick compositor via the
 * lipstick_recorder_manager Wayland protocol, handles vertical flip
 * (transform_y_inverted), downscaling, fast BT.601 RGBA -> I420/NV12
 * conversion, steady CFR pacing, and optional hardware H.264 encoding via
 * libdroidmedia.so (loaded dynamically via dlopen).
 *
 * Install with:
 *   chown root:privileged /usr/local/bin/fishrecord-capture
 *   chmod 2755 /usr/local/bin/fishrecord-capture
 * so Lipstick's wl_client_get_credentials() sees gid == privileged.
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "lipstick-recorder-client-protocol.h"

#ifdef __linux__
#include <linux/memfd.h>
#endif

/* ---- Minimal ABI-compatible libdroidmedia definitions (no devel pkg needed) ---- */

typedef struct _DroidMediaCodec DroidMediaCodec;

typedef enum {
    DM_CODEC_SW_ONLY = 0x1,
    DM_CODEC_HW_ONLY = 0x2,
    DM_CODEC_USE_EXTERNAL_LOOP = 0x4,
    DM_CODEC_NO_MEDIA_BUFFER = 0x8,
} DmCodecFlags;

typedef enum {
    DM_BITRATE_DEFAULT = 0,
    DM_BITRATE_VBR = 1,
    DM_BITRATE_CBR = 2,
} DmBitrateMode;

typedef void (*DmCallback)(void *data);

typedef struct {
    void *data;
    ssize_t size;
} DmData;

typedef struct {
    DmCallback ref;
    DmCallback unref;
    void *data;
} DmBufferCallbacks;

typedef struct {
    const char *type;
    int32_t width;
    int32_t height;
    int32_t fps;
    int32_t channels;
    int32_t sample_rate;
    int32_t hal_format;
    DmCodecFlags flags;
    int32_t stride;
    int32_t slice_height;
} DmCodecMetaData;

typedef struct {
    int32_t profile;
    int32_t level;
    int32_t prepend_header_to_sync_frames;
} DmH264Settings;

typedef struct {
    DmCodecMetaData parent;
    int32_t color_format;
    int32_t bitrate;
    int32_t meta_data;
    int32_t stride;
    int32_t slice_height;
    int32_t max_input_size;
    int32_t bitrate_mode;
    union {
        DmH264Settings h264;
    } codec_specific;
} DmCodecEncoderMetaData;

typedef struct {
    DmData data;
    int64_t ts;
    int64_t decoding_ts;
    bool sync;
    bool codec_config;
} DmCodecData;

typedef struct {
    void (*signal_eos)(void *data);
    void (*error)(void *data, int err);
    int (*size_changed)(void *data, int32_t width, int32_t height);
} DmCodecCallbacks;

typedef struct {
    void (*data_available)(void *data, DmCodecData *encoded);
} DmCodecDataCallbacks;

typedef struct {
    void *handle;
    bool (*init)(void);
    void (*deinit)(void);
    DroidMediaCodec *(*create_encoder)(DmCodecEncoderMetaData *meta);
    unsigned int (*get_color_formats)(DmCodecMetaData *meta, int encoder,
                                      uint32_t *formats, unsigned int max_formats);
    void (*set_callbacks)(DroidMediaCodec *codec, DmCodecCallbacks *cb, void *data);
    void (*set_data_callbacks)(DroidMediaCodec *codec, DmCodecDataCallbacks *cb, void *data);
    bool (*start)(DroidMediaCodec *codec);
    void (*stop)(DroidMediaCodec *codec);
    void (*destroy)(DroidMediaCodec *codec);
    void (*queue)(DroidMediaCodec *codec, DmCodecData *data, DmBufferCallbacks *cb);
    void (*drain)(DroidMediaCodec *codec);
} DroidMediaApi;

/* Standard Android OMX color format constants */
#define OMX_COLOR_FORMAT_YUV420_PLANAR      19 /* I420 */
#define OMX_COLOR_FORMAT_YUV420_SEMIPLANAR  21 /* NV12 */

/* ---- Configuration & State ---- */

typedef enum {
    PIXFMT_I420 = 0,
    PIXFMT_NV12 = 1,
} OutputPixFmt;

typedef enum {
    CODEC_RAW = 0,
    CODEC_DROID_H264 = 1,
} CodecMode;

typedef struct {
    struct wl_buffer *wl_buf;
    void *data;
    size_t size;
    int fd;
    bool busy;
} ShmBuffer;

typedef struct {
    /* CLI options */
    int fps;
    int req_width;
    int req_height;
    int max_height;
    int bitrate;
    OutputPixFmt pixfmt;
    CodecMode codec_mode;
    bool probe_only;

    /* Wayland objects */
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_shm *shm;
    struct wl_output *output;
    struct lipstick_recorder_manager *recorder_mgr;
    struct lipstick_recorder *recorder;

    uint32_t shm_formats[32];
    int shm_format_count;

    /* Source geometry from Lipstick setup event */
    bool setup_done;
    int src_width;
    int src_height;
    int src_stride;
    uint32_t src_format;

    /* Output geometry */
    int out_width;
    int out_height;
    size_t yuv_frame_size;

    /* Double-buffered Wayland SHM buffers */
    ShmBuffer shm_bufs[2];
    int next_buf_idx;
    bool frame_pending;
    bool got_first_frame;
    int64_t last_capture_ns;

    /* Double-buffered converted YUV frames shared with writer thread */
    pthread_mutex_t frame_mutex;
    pthread_cond_t frame_cond;
    uint8_t *yuv_latest;
    uint8_t *yuv_stage;
    bool have_yuv;

    /* Optional libdroidmedia hardware encoder */
    DroidMediaApi dm;
    DroidMediaCodec *dm_codec;
    bool dm_eos;
    bool dm_error;
    pthread_mutex_t dm_mutex;
    pthread_cond_t dm_cond;
    int dm_inflight;
    pthread_mutex_t stdout_mutex;

    /* Lifecycle */
    volatile sig_atomic_t running;
    int exit_code;
} AppState;

static AppState g_app;

/* ---- Utility Functions ---- */

static int64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void sleep_until_ns(int64_t target_ns)
{
    struct timespec ts;
    ts.tv_sec = target_ns / 1000000000LL;
    ts.tv_nsec = target_ns % 1000000000LL;
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
        if (!g_app.running)
            break;
    }
}

static bool write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t rem = len;
    while (rem > 0) {
        ssize_t n = write(fd, p, rem);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (n == 0)
            return false;
        p += n;
        rem -= (size_t)n;
    }
    return true;
}

static void handle_signal(int sig)
{
    (void)sig;
    g_app.running = 0;
}

static int create_shm_file(size_t size)
{
    int fd = -1;

#if defined(__linux__) && defined(SYS_memfd_create)
    fd = (int)syscall(SYS_memfd_create, "fishrecord-shm", (unsigned int)MFD_CLOEXEC);
#endif

    if (fd < 0) {
        const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
        char path[256];
        snprintf(path, sizeof(path), "%s/fishrecord-shm-XXXXXX",
                 (runtime_dir && runtime_dir[0]) ? runtime_dir : "/tmp");
        fd = mkstemp(path);
        if (fd >= 0) {
            unlink(path);
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
    }

    if (fd < 0)
        return -1;

    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool shm_supports_format(const AppState *app, uint32_t fmt)
{
    for (int i = 0; i < app->shm_format_count; i++) {
        if (app->shm_formats[i] == fmt)
            return true;
    }
    return false;
}

static int align_down(int val, int align)
{
    int aligned = (val / align) * align;
    return aligned >= align ? aligned : align;
}

static void compute_output_dimensions(AppState *app)
{
    int align = (app->codec_mode == CODEC_DROID_H264) ? 16 : 2;

    if (app->req_width > 0 && app->req_height > 0) {
        app->out_width = align_down(app->req_width, align);
        app->out_height = align_down(app->req_height, align);
    } else if (app->max_height > 0 && app->src_height > app->max_height) {
        double scale = (double)app->max_height / (double)app->src_height;
        int w = (int)(app->src_width * scale + 0.5);
        int h = app->max_height;
        app->out_width = align_down(w, 16);
        app->out_height = align_down(h, 16);
    } else {
        app->out_width = align_down(app->src_width, align);
        app->out_height = align_down(app->src_height, align);
    }

    if (app->out_width < 64)
        app->out_width = 64;
    if (app->out_height < 64)
        app->out_height = 64;

    app->yuv_frame_size = (size_t)app->out_width * (size_t)app->out_height * 3 / 2;
}

/* ---- Fast RGBA -> I420 / NV12 conversion with vertical flip & scaling ----
 *
 * Lipstick's lipstickrecorder.cpp uses:
 *   glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
 * and emits transform_y_inverted (bottom-to-top rows).
 * Memory byte order per pixel is therefore: p[0]=R, p[1]=G, p[2]=B, p[3]=A.
 *
 * BT.601 studio-range (limited) integer coefficients:
 *   Y = (( 66*R + 129*G +  25*B + 128) >> 8) + 16
 *   U = ((-38*R -  74*G + 112*B + 128) >> 8) + 128
 *   V = ((112*R -  94*G -  18*B + 128) >> 8) + 128
 */
static void convert_rgba_to_yuv(const uint8_t *src,
                                int src_w, int src_h, int src_stride,
                                bool y_inverted,
                                uint8_t *dst,
                                int dst_w, int dst_h,
                                OutputPixFmt pixfmt)
{
    uint8_t *y_plane = dst;
    uint8_t *u_plane = dst + (size_t)dst_w * (size_t)dst_h;
    uint8_t *v_plane = u_plane + ((size_t)dst_w * (size_t)dst_h) / 4;

    /* Precompute 16.16 fixed-point source X offsets to avoid division in inner loop */
    int x_map[4096];
    int safe_dst_w = dst_w < 4096 ? dst_w : 4096;
    for (int x = 0; x < safe_dst_w; x++) {
        int sx = (int)(((int64_t)x * src_w) / dst_w);
        if (sx >= src_w)
            sx = src_w - 1;
        x_map[x] = sx * 4;
    }

    for (int y = 0; y < dst_h; y += 2) {
        int sy0 = (int)(((int64_t)y * src_h) / dst_h);
        int sy1 = (int)(((int64_t)(y + 1) * src_h) / dst_h);
        if (sy0 >= src_h) sy0 = src_h - 1;
        if (sy1 >= src_h) sy1 = src_h - 1;

        int row0 = y_inverted ? (src_h - 1 - sy0) : sy0;
        int row1 = y_inverted ? (src_h - 1 - sy1) : sy1;

        const uint8_t *s0 = src + (size_t)row0 * (size_t)src_stride;
        const uint8_t *s1 = src + (size_t)row1 * (size_t)src_stride;

        uint8_t *dy0 = y_plane + (size_t)y * (size_t)dst_w;
        uint8_t *dy1 = y_plane + (size_t)(y + 1) * (size_t)dst_w;

        size_t chroma_row = (size_t)(y >> 1);
        uint8_t *du = u_plane + chroma_row * (size_t)(dst_w >> 1);
        uint8_t *dv = v_plane + chroma_row * (size_t)(dst_w >> 1);
        uint8_t *duv = u_plane + chroma_row * (size_t)dst_w;

        for (int x = 0; x < safe_dst_w; x += 2) {
            const uint8_t *p00 = s0 + x_map[x];
            const uint8_t *p01 = s0 + x_map[x + 1];
            const uint8_t *p10 = s1 + x_map[x];
            const uint8_t *p11 = s1 + x_map[x + 1];

            int r00 = p00[0], g00 = p00[1], b00 = p00[2];
            int r01 = p01[0], g01 = p01[1], b01 = p01[2];
            int r10 = p10[0], g10 = p10[1], b10 = p10[2];
            int r11 = p11[0], g11 = p11[1], b11 = p11[2];

            dy0[x]     = (uint8_t)(((66 * r00 + 129 * g00 + 25 * b00 + 128) >> 8) + 16);
            dy0[x + 1] = (uint8_t)(((66 * r01 + 129 * g01 + 25 * b01 + 128) >> 8) + 16);
            dy1[x]     = (uint8_t)(((66 * r10 + 129 * g10 + 25 * b10 + 128) >> 8) + 16);
            dy1[x + 1] = (uint8_t)(((66 * r11 + 129 * g11 + 25 * b11 + 128) >> 8) + 16);

            /* 2x2 average for crisp chroma subsampling */
            int r = (r00 + r01 + r10 + r11 + 2) >> 2;
            int g = (g00 + g01 + g10 + g11 + 2) >> 2;
            int b = (b00 + b01 + b10 + b11 + 2) >> 2;

            uint8_t u = (uint8_t)(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            uint8_t v = (uint8_t)(((112 * r - 94 * g -  18 * b + 128) >> 8) + 128);

            if (pixfmt == PIXFMT_NV12) {
                duv[x]     = u;
                duv[x + 1] = v;
            } else {
                du[x >> 1] = u;
                dv[x >> 1] = v;
            }
        }
    }
}

/* ---- Optional libdroidmedia Hardware H.264 Encoder ---- */

static void droidmedia_unload(DroidMediaApi *dm)
{
    if (dm->handle) {
        dlclose(dm->handle);
        dm->handle = NULL;
    }
}

static bool droidmedia_load(DroidMediaApi *dm)
{
    memset(dm, 0, sizeof(*dm));

    /* Sailfish OS exports hybris-wrapped droid_media_* symbols from libgstdroid-1.0.so.0 */
    const char *candidates[] = {
        "libgstdroid-1.0.so.0",
        "/usr/lib64/libgstdroid-1.0.so.0",
        "/usr/lib/libgstdroid-1.0.so.0",
        "libdroidmedia.so.1",
        "libdroidmedia.so",
        NULL
    };
    for (int i = 0; candidates[i]; i++) {
        dm->handle = dlopen(candidates[i], RTLD_LAZY);
        if (dm->handle) {
            dm->init = dlsym(dm->handle, "droid_media_init");
            dm->create_encoder = dlsym(dm->handle, "droid_media_codec_create_encoder");
            if (dm->init && dm->create_encoder)
                break;
            dlclose(dm->handle);
            dm->handle = NULL;
        }
    }
    if (!dm->handle)
        return false;

    dm->deinit = dlsym(dm->handle, "droid_media_deinit");
    dm->get_color_formats = dlsym(dm->handle, "droid_media_codec_get_supported_color_formats");
    dm->set_callbacks = dlsym(dm->handle, "droid_media_codec_set_callbacks");
    dm->set_data_callbacks = dlsym(dm->handle, "droid_media_codec_set_data_callbacks");
    dm->start = dlsym(dm->handle, "droid_media_codec_start");
    dm->stop = dlsym(dm->handle, "droid_media_codec_stop");
    dm->destroy = dlsym(dm->handle, "droid_media_codec_destroy");
    dm->queue = dlsym(dm->handle, "droid_media_codec_queue");
    dm->drain = dlsym(dm->handle, "droid_media_codec_drain");

    if (!dm->init || !dm->create_encoder || !dm->set_callbacks ||
        !dm->set_data_callbacks || !dm->start || !dm->stop ||
        !dm->destroy || !dm->queue) {
        droidmedia_unload(dm);
        return false;
    }
    return true;
}

static void dm_on_eos(void *data)
{
    AppState *app = (AppState *)data;
    pthread_mutex_lock(&app->dm_mutex);
    app->dm_eos = true;
    pthread_cond_broadcast(&app->dm_cond);
    pthread_mutex_unlock(&app->dm_mutex);
}

static void dm_on_error(void *data, int err)
{
    AppState *app = (AppState *)data;
    fprintf(stderr, "fishrecord-capture: droidmedia encoder error %d\n", err);
    pthread_mutex_lock(&app->dm_mutex);
    app->dm_error = true;
    app->running = 0;
    pthread_cond_broadcast(&app->dm_cond);
    pthread_mutex_unlock(&app->dm_mutex);
}

static int dm_on_size_changed(void *data, int32_t w, int32_t h)
{
    (void)data;
    fprintf(stderr, "fishrecord-capture: droidmedia size changed %dx%d\n", w, h);
    return 0;
}

static void dm_on_data(void *data, DmCodecData *encoded)
{
    AppState *app = (AppState *)data;
    if (!encoded || !encoded->data.data || encoded->data.size <= 0)
        return;

    pthread_mutex_lock(&app->stdout_mutex);
    bool ok = write_all(STDOUT_FILENO, encoded->data.data, (size_t)encoded->data.size);
    pthread_mutex_unlock(&app->stdout_mutex);

    if (!ok)
        app->running = 0;
}

static void dm_buf_ref(void *data)
{
    (void)data;
}

static void dm_buf_unref(void *data)
{
    free(data);
    pthread_mutex_lock(&g_app.dm_mutex);
    if (g_app.dm_inflight > 0)
        g_app.dm_inflight--;
    pthread_cond_broadcast(&g_app.dm_cond);
    pthread_mutex_unlock(&g_app.dm_mutex);
}

static bool droidmedia_start_encoder(AppState *app)
{
    if (!droidmedia_load(&app->dm)) {
        fprintf(stderr, "fishrecord-capture: libdroidmedia not available\n");
        return false;
    }

    if (!app->dm.init()) {
        fprintf(stderr, "fishrecord-capture: droid_media_init() failed\n");
        return false;
    }

    uint32_t chosen_fmt = OMX_COLOR_FORMAT_YUV420_SEMIPLANAR;
    app->pixfmt = PIXFMT_NV12;

    if (app->dm.get_color_formats) {
        DmCodecMetaData q;
        memset(&q, 0, sizeof(q));
        q.type = "video/avc";
        q.width = app->out_width;
        q.height = app->out_height;
        q.fps = app->fps;
        q.flags = DM_CODEC_HW_ONLY;

        uint32_t fmts[16];
        unsigned int count = app->dm.get_color_formats(&q, 1, fmts, 16);
        bool has_nv12 = false;
        bool has_i420 = false;
        for (unsigned int i = 0; i < count; i++) {
            if (fmts[i] == OMX_COLOR_FORMAT_YUV420_SEMIPLANAR)
                has_nv12 = true;
            else if (fmts[i] == OMX_COLOR_FORMAT_YUV420_PLANAR)
                has_i420 = true;
        }
        if (has_nv12) {
            chosen_fmt = OMX_COLOR_FORMAT_YUV420_SEMIPLANAR;
            app->pixfmt = PIXFMT_NV12;
        } else if (has_i420) {
            chosen_fmt = OMX_COLOR_FORMAT_YUV420_PLANAR;
            app->pixfmt = PIXFMT_I420;
        }
    }

    DmCodecEncoderMetaData md;
    memset(&md, 0, sizeof(md));
    md.parent.type = "video/avc";
    md.parent.width = app->out_width;
    md.parent.height = app->out_height;
    md.parent.fps = app->fps;
    md.parent.flags = DM_CODEC_HW_ONLY;
    md.parent.stride = app->out_width;
    md.parent.slice_height = app->out_height;
    md.color_format = (int32_t)chosen_fmt;
    md.bitrate = app->bitrate;
    md.meta_data = 0; /* raw YUV input, not Android camera metadata */
    md.stride = app->out_width;
    md.slice_height = app->out_height;
    md.max_input_size = (int32_t)app->yuv_frame_size;
    md.bitrate_mode = DM_BITRATE_VBR;
    md.codec_specific.h264.prepend_header_to_sync_frames = 1;

    app->dm_codec = app->dm.create_encoder(&md);
    if (!app->dm_codec) {
        /* Retry allowing any MediaCodec encoder */
        md.parent.flags = 0;
        app->dm_codec = app->dm.create_encoder(&md);
    }
    if (!app->dm_codec) {
        fprintf(stderr, "fishrecord-capture: droid_media_codec_create_encoder failed\n");
        return false;
    }

    static DmCodecCallbacks cbs = {
        .signal_eos = dm_on_eos,
        .error = dm_on_error,
        .size_changed = dm_on_size_changed,
    };
    static DmCodecDataCallbacks data_cbs = {
        .data_available = dm_on_data,
    };

    app->dm.set_callbacks(app->dm_codec, &cbs, app);
    app->dm.set_data_callbacks(app->dm_codec, &data_cbs, app);

    if (!app->dm.start(app->dm_codec)) {
        fprintf(stderr, "fishrecord-capture: droid_media_codec_start failed\n");
        app->dm.destroy(app->dm_codec);
        app->dm_codec = NULL;
        return false;
    }

    fprintf(stderr, "fishrecord-capture: droidmedia HW H.264 started (%dx%d @ %dfps, fmt=%u, bitrate=%d)\n",
            app->out_width, app->out_height, app->fps, chosen_fmt, app->bitrate);
    return true;
}

static void droidmedia_stop_encoder(AppState *app)
{
    if (!app->dm_codec)
        return;

    if (app->dm.drain) {
        app->dm.drain(app->dm_codec);
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2;
        pthread_mutex_lock(&app->dm_mutex);
        while (!app->dm_eos && !app->dm_error) {
            if (pthread_cond_timedwait(&app->dm_cond, &app->dm_mutex, &ts) == ETIMEDOUT)
                break;
        }
        pthread_mutex_unlock(&app->dm_mutex);
    }

    app->dm.stop(app->dm_codec);
    app->dm.destroy(app->dm_codec);
    app->dm_codec = NULL;

    if (app->dm.deinit)
        app->dm.deinit();
    droidmedia_unload(&app->dm);
}

/* ---- CFR Output / Writer Thread ---- */

static void *writer_thread_main(void *arg)
{
    AppState *app = (AppState *)arg;
    uint8_t *local_buf = malloc(app->yuv_frame_size);
    if (!local_buf) {
        app->running = 0;
        return NULL;
    }

    /* Wait for first captured frame (up to 3 seconds) */
    pthread_mutex_lock(&app->frame_mutex);
    while (!app->have_yuv && app->running) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 1;
        pthread_cond_timedwait(&app->frame_cond, &app->frame_mutex, &ts);
    }
    pthread_mutex_unlock(&app->frame_mutex);

    const int64_t frame_period_ns = 1000000000LL / app->fps;
    int64_t next_tick_ns = monotonic_ns();
    int64_t frame_index = 0;

    while (app->running) {
        pthread_mutex_lock(&app->frame_mutex);
        bool ready = app->have_yuv;
        if (ready)
            memcpy(local_buf, app->yuv_latest, app->yuv_frame_size);
        pthread_mutex_unlock(&app->frame_mutex);

        if (ready) {
            if (app->codec_mode == CODEC_DROID_H264 && app->dm_codec) {
                /* Backpressure: keep at most 4 buffers queued in MediaCodec */
                pthread_mutex_lock(&app->dm_mutex);
                while (app->dm_inflight >= 4 && app->running && !app->dm_error) {
                    struct timespec ts;
                    clock_gettime(CLOCK_REALTIME, &ts);
                    ts.tv_nsec += 50000000;
                    if (ts.tv_nsec >= 1000000000) {
                        ts.tv_sec += 1;
                        ts.tv_nsec -= 1000000000;
                    }
                    pthread_cond_timedwait(&app->dm_cond, &app->dm_mutex, &ts);
                }
                pthread_mutex_unlock(&app->dm_mutex);

                if (!app->running || app->dm_error)
                    break;

                uint8_t *enc_buf = malloc(app->yuv_frame_size);
                if (!enc_buf) {
                    app->running = 0;
                    break;
                }
                memcpy(enc_buf, local_buf, app->yuv_frame_size);

                DmCodecData qdata;
                memset(&qdata, 0, sizeof(qdata));
                qdata.data.data = enc_buf;
                qdata.data.size = (ssize_t)app->yuv_frame_size;
                qdata.ts = (frame_index * 1000000LL) / app->fps; /* microseconds */
                qdata.sync = (frame_index % (app->fps * 2)) == 0;

                DmBufferCallbacks bcb = {
                    .ref = dm_buf_ref,
                    .unref = dm_buf_unref,
                    .data = enc_buf,
                };

                pthread_mutex_lock(&app->dm_mutex);
                app->dm_inflight++;
                pthread_mutex_unlock(&app->dm_mutex);

                app->dm.queue(app->dm_codec, &qdata, &bcb);
            } else {
                if (!write_all(STDOUT_FILENO, local_buf, app->yuv_frame_size)) {
                    app->running = 0;
                    break;
                }
            }
            frame_index++;
        }

        next_tick_ns += frame_period_ns;
        int64_t now_ns = monotonic_ns();
        if (now_ns > next_tick_ns + frame_period_ns * 3) {
            /* Catch up cleanly if system stalled briefly */
            next_tick_ns = now_ns;
        } else if (next_tick_ns > now_ns) {
            sleep_until_ns(next_tick_ns);
        }
    }

    free(local_buf);
    return NULL;
}

/* ---- Wayland Callbacks ---- */

static void free_shm_buffers(AppState *app)
{
    for (int i = 0; i < 2; i++) {
        if (app->shm_bufs[i].wl_buf) {
            wl_buffer_destroy(app->shm_bufs[i].wl_buf);
            app->shm_bufs[i].wl_buf = NULL;
        }
        if (app->shm_bufs[i].data && app->shm_bufs[i].data != MAP_FAILED) {
            munmap(app->shm_bufs[i].data, app->shm_bufs[i].size);
            app->shm_bufs[i].data = NULL;
        }
        if (app->shm_bufs[i].fd >= 0) {
            close(app->shm_bufs[i].fd);
            app->shm_bufs[i].fd = -1;
        }
        app->shm_bufs[i].busy = false;
    }
}

static bool alloc_shm_buffers(AppState *app)
{
    free_shm_buffers(app);
    size_t size = (size_t)app->src_stride * (size_t)app->src_height;

    uint32_t wl_fmt = app->src_format;
    if (!shm_supports_format(app, wl_fmt)) {
        /* Lipstick writes GL_RGBA bytes directly regardless of wl_shm enum tag */
        wl_fmt = WL_SHM_FORMAT_ARGB8888;
    }

    for (int i = 0; i < 2; i++) {
        int fd = create_shm_file(size);
        if (fd < 0) {
            fprintf(stderr, "fishrecord-capture: failed to create shm file: %s\n", strerror(errno));
            free_shm_buffers(app);
            return false;
        }
        void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (data == MAP_FAILED) {
            close(fd);
            free_shm_buffers(app);
            return false;
        }
        struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
        struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0,
                                                          app->src_width,
                                                          app->src_height,
                                                          app->src_stride,
                                                          wl_fmt);
        wl_shm_pool_destroy(pool);

        app->shm_bufs[i].fd = fd;
        app->shm_bufs[i].data = data;
        app->shm_bufs[i].size = size;
        app->shm_bufs[i].wl_buf = buf;
        app->shm_bufs[i].busy = false;
    }
    return true;
}

static void request_next_frame(AppState *app, bool force_repaint)
{
    if (!app->running || !app->recorder || app->frame_pending)
        return;

    int idx = app->next_buf_idx;
    if (app->shm_bufs[idx].busy)
        idx ^= 1;
    if (app->shm_bufs[idx].busy || !app->shm_bufs[idx].wl_buf)
        return;

    app->shm_bufs[idx].busy = true;
    app->frame_pending = true;
    app->next_buf_idx = idx ^ 1;
    lipstick_recorder_record_frame(app->recorder, app->shm_bufs[idx].wl_buf);
    if (force_repaint)
        lipstick_recorder_repaint(app->recorder);
    wl_display_flush(app->display);
}

static void on_recorder_setup(void *data,
                              struct lipstick_recorder *recorder,
                              int32_t width,
                              int32_t height,
                              int32_t stride,
                              int32_t format)
{
    (void)recorder;
    AppState *app = (AppState *)data;
    app->src_width = width;
    app->src_height = height;
    app->src_stride = stride;
    app->src_format = (uint32_t)format;
    app->setup_done = true;

    if (app->probe_only)
        return;

    if (!alloc_shm_buffers(app)) {
        app->exit_code = 2;
        app->running = 0;
        return;
    }
}

static void on_recorder_frame(void *data,
                              struct lipstick_recorder *recorder,
                              struct wl_buffer *buffer,
                              uint32_t time_ms,
                              int32_t transform)
{
    (void)recorder;
    (void)time_ms;
    AppState *app = (AppState *)data;
    app->frame_pending = false;

    ShmBuffer *sb = NULL;
    for (int i = 0; i < 2; i++) {
        if (app->shm_bufs[i].wl_buf == buffer) {
            sb = &app->shm_bufs[i];
            break;
        }
    }

    if (sb && sb->data && app->yuv_stage && app->running) {
        bool y_inv = (transform == LIPSTICK_RECORDER_TRANSFORM_Y_INVERTED);
        convert_rgba_to_yuv((const uint8_t *)sb->data,
                            app->src_width, app->src_height, app->src_stride,
                            y_inv,
                            app->yuv_stage,
                            app->out_width, app->out_height,
                            app->pixfmt);

        pthread_mutex_lock(&app->frame_mutex);
        uint8_t *tmp = app->yuv_latest;
        app->yuv_latest = app->yuv_stage;
        app->yuv_stage = tmp;
        app->have_yuv = true;
        pthread_cond_signal(&app->frame_cond);
        pthread_mutex_unlock(&app->frame_mutex);

        app->got_first_frame = true;
        app->last_capture_ns = monotonic_ns();
    }

    if (sb)
        sb->busy = false;
}

static void on_recorder_failed(void *data,
                               struct lipstick_recorder *recorder,
                               int32_t result,
                               struct wl_buffer *buffer)
{
    (void)recorder;
    AppState *app = (AppState *)data;
    fprintf(stderr, "fishrecord-capture: frame capture failed (result=%d)\n", result);
    app->frame_pending = false;
    for (int i = 0; i < 2; i++) {
        if (app->shm_bufs[i].wl_buf == buffer)
            app->shm_bufs[i].busy = false;
    }
}

static void on_recorder_cancelled(void *data,
                                  struct lipstick_recorder *recorder,
                                  struct wl_buffer *buffer)
{
    (void)recorder;
    AppState *app = (AppState *)data;
    app->frame_pending = false;
    for (int i = 0; i < 2; i++) {
        if (app->shm_bufs[i].wl_buf == buffer)
            app->shm_bufs[i].busy = false;
    }
}

static const struct lipstick_recorder_listener recorder_listener = {
    .setup = on_recorder_setup,
    .frame = on_recorder_frame,
    .failed = on_recorder_failed,
    .cancelled = on_recorder_cancelled,
};

static void on_shm_format(void *data, struct wl_shm *shm, uint32_t format)
{
    (void)shm;
    AppState *app = (AppState *)data;
    if (app->shm_format_count < 32)
        app->shm_formats[app->shm_format_count++] = format;
}

static const struct wl_shm_listener shm_listener = {
    .format = on_shm_format,
};

static void on_registry_global(void *data,
                               struct wl_registry *registry,
                               uint32_t name,
                               const char *interface,
                               uint32_t version)
{
    (void)version;
    AppState *app = (AppState *)data;

    if (strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
        wl_shm_add_listener(app->shm, &shm_listener, app);
    } else if (strcmp(interface, wl_output_interface.name) == 0 && !app->output) {
        app->output = wl_registry_bind(registry, name, &wl_output_interface, 1);
    } else if (strcmp(interface, lipstick_recorder_manager_interface.name) == 0) {
        app->recorder_mgr = wl_registry_bind(registry, name,
                                             &lipstick_recorder_manager_interface, 1);
    }
}

static void on_registry_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = on_registry_global,
    .global_remove = on_registry_remove,
};

/* ---- Main ---- */

static void usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --fps N           Target FPS (1..60, default 30)\n"
            "  --width W         Explicit output width\n"
            "  --height H        Explicit output height\n"
            "  --max-height N    Scale height down to N (0=native, default 1280)\n"
            "  --pixfmt FMT      i420 | nv12 (default i420)\n"
            "  --codec MODE      raw | droid-h264 (default raw)\n"
            "  --bitrate N       Bitrate in bps for droid-h264 (default 8000000)\n"
            "  --probe           Query Lipstick screen geometry & droidmedia, print JSON\n",
            prog);
}

int main(int argc, char **argv)
{
    /* Ensure both real and effective GID match setgid 'privileged' for SO_PEERCRED */
    gid_t egid = getegid();
    if (egid != getgid()) {
        if (setregid(egid, egid) != 0) {
            /* Non-fatal if already privileged via group */
        }
    }

    memset(&g_app, 0, sizeof(g_app));
    g_app.fps = 30;
    g_app.max_height = 1280;
    g_app.bitrate = 8000000;
    g_app.pixfmt = PIXFMT_I420;
    g_app.codec_mode = CODEC_RAW;
    g_app.running = 1;
    g_app.shm_bufs[0].fd = -1;
    g_app.shm_bufs[1].fd = -1;
    pthread_mutex_init(&g_app.frame_mutex, NULL);
    pthread_cond_init(&g_app.frame_cond, NULL);
    pthread_mutex_init(&g_app.dm_mutex, NULL);
    pthread_cond_init(&g_app.dm_cond, NULL);
    pthread_mutex_init(&g_app.stdout_mutex, NULL);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            g_app.fps = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            g_app.req_width = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            g_app.req_height = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--max-height") == 0 && i + 1 < argc) {
            g_app.max_height = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--bitrate") == 0 && i + 1 < argc) {
            g_app.bitrate = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--pixfmt") == 0 && i + 1 < argc) {
            const char *f = argv[++i];
            g_app.pixfmt = (strcmp(f, "nv12") == 0) ? PIXFMT_NV12 : PIXFMT_I420;
        } else if (strcmp(argv[i], "--codec") == 0 && i + 1 < argc) {
            const char *c = argv[++i];
            g_app.codec_mode = (strcmp(c, "droid-h264") == 0) ? CODEC_DROID_H264 : CODEC_RAW;
        } else if (strcmp(argv[i], "--probe") == 0) {
            g_app.probe_only = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        }
    }

    if (g_app.fps < 1) g_app.fps = 1;
    if (g_app.fps > 60) g_app.fps = 60;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    signal(SIGPIPE, SIG_IGN);

    g_app.display = wl_display_connect(NULL);
    if (!g_app.display) {
        g_app.display = wl_display_connect("/run/display/wayland-0");
    }
    if (!g_app.display) {
        g_app.display = wl_display_connect("../../display/wayland-0");
    }
    if (!g_app.display) {
        fprintf(stderr, "fishrecord-capture: cannot connect to Wayland display (WAYLAND_DISPLAY=%s, XDG_RUNTIME_DIR=%s)\n",
                getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "(unset)",
                getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "(unset)");
        return 1;
    }

    g_app.registry = wl_display_get_registry(g_app.display);
    wl_registry_add_listener(g_app.registry, &registry_listener, &g_app);
    wl_display_roundtrip(g_app.display); /* globals */
    wl_display_roundtrip(g_app.display); /* wl_shm formats */

    if (!g_app.shm || !g_app.output || !g_app.recorder_mgr) {
        fprintf(stderr, "fishrecord-capture: missing Wayland globals (shm=%p output=%p recorder_mgr=%p)\n",
                (void *)g_app.shm, (void *)g_app.output, (void *)g_app.recorder_mgr);
        return 2;
    }

    g_app.recorder = lipstick_recorder_manager_create_recorder(g_app.recorder_mgr, g_app.output);
    if (!g_app.recorder) {
        fprintf(stderr, "fishrecord-capture: create_recorder failed\n");
        return 3;
    }
    lipstick_recorder_add_listener(g_app.recorder, &recorder_listener, &g_app);

    if (wl_display_roundtrip(g_app.display) < 0 || !g_app.setup_done) {
        fprintf(stderr, "fishrecord-capture: Lipstick denied lipstick_recorder_manager (check setgid privileged)\n");
        return 4;
    }

    if (g_app.probe_only) {
        DroidMediaApi dm;
        bool has_dm = droidmedia_load(&dm);
        if (has_dm)
            droidmedia_unload(&dm);
        printf("{\"width\":%d,\"height\":%d,\"stride\":%d,\"format\":%u,\"droidmedia\":%s}\n",
               g_app.src_width, g_app.src_height, g_app.src_stride, g_app.src_format,
               has_dm ? "true" : "false");
        lipstick_recorder_destroy(g_app.recorder);
        wl_display_disconnect(g_app.display);
        return 0;
    }

    compute_output_dimensions(&g_app);

    if (g_app.codec_mode == CODEC_DROID_H264) {
        if (!droidmedia_start_encoder(&g_app)) {
            g_app.exit_code = 5;
            goto cleanup;
        }
    }

    g_app.yuv_latest = calloc(1, g_app.yuv_frame_size);
    g_app.yuv_stage = calloc(1, g_app.yuv_frame_size);
    if (!g_app.yuv_latest || !g_app.yuv_stage) {
        g_app.exit_code = 6;
        goto cleanup;
    }

    fprintf(stderr, "READY width=%d height=%d fps=%d pixfmt=%s codec=%s\n",
            g_app.out_width, g_app.out_height, g_app.fps,
            g_app.pixfmt == PIXFMT_NV12 ? "nv12" : "i420",
            g_app.codec_mode == CODEC_DROID_H264 ? "droid-h264" : "raw");
    fflush(stderr);

    pthread_t writer_tid;
    if (pthread_create(&writer_tid, NULL, writer_thread_main, &g_app) != 0) {
        g_app.exit_code = 7;
        goto cleanup;
    }

    /* Request initial frame with repaint so static screens capture immediately */
    request_next_frame(&g_app, true);

    int wl_fd = wl_display_get_fd(g_app.display);
    const int64_t min_interval_ns = 1000000000LL / g_app.fps;

    while (g_app.running) {
        if (!g_app.frame_pending) {
            int64_t now = monotonic_ns();
            int64_t elapsed = now - g_app.last_capture_ns;
            if (!g_app.got_first_frame || elapsed >= min_interval_ns) {
                request_next_frame(&g_app, false);
            }
        }

        while (wl_display_prepare_read(g_app.display) != 0) {
            if (wl_display_dispatch_pending(g_app.display) < 0) {
                g_app.running = 0;
                break;
            }
        }
        if (!g_app.running) {
            wl_display_cancel_read(g_app.display);
            break;
        }

        if (wl_display_flush(g_app.display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(g_app.display);
            g_app.running = 0;
            break;
        }

        int timeout_ms = 20;
        if (!g_app.frame_pending && g_app.got_first_frame) {
            int64_t rem_ns = min_interval_ns - (monotonic_ns() - g_app.last_capture_ns);
            timeout_ms = (rem_ns > 1000000LL) ? (int)(rem_ns / 1000000LL) : 1;
            if (timeout_ms > 20)
                timeout_ms = 20;
        }

        struct pollfd pfd = { .fd = wl_fd, .events = POLLIN };
        int ret = poll(&pfd, 1, timeout_ms);
        if (ret > 0) {
            if (wl_display_read_events(g_app.display) < 0 ||
                wl_display_dispatch_pending(g_app.display) < 0) {
                g_app.running = 0;
                break;
            }
        } else {
            wl_display_cancel_read(g_app.display);
            if (ret < 0 && errno != EINTR) {
                g_app.running = 0;
                break;
            }
        }
    }

    /* Wake writer thread and join cleanly */
    pthread_mutex_lock(&g_app.frame_mutex);
    pthread_cond_broadcast(&g_app.frame_cond);
    pthread_mutex_unlock(&g_app.frame_mutex);
    pthread_join(writer_tid, NULL);

cleanup:
    droidmedia_stop_encoder(&g_app);
    free(g_app.yuv_latest);
    free(g_app.yuv_stage);
    free_shm_buffers(&g_app);
    if (g_app.recorder)
        lipstick_recorder_destroy(g_app.recorder);
    if (g_app.recorder_mgr)
        lipstick_recorder_manager_destroy(g_app.recorder_mgr);
    if (g_app.output)
        wl_output_destroy(g_app.output);
    if (g_app.shm)
        wl_shm_destroy(g_app.shm);
    if (g_app.registry)
        wl_registry_destroy(g_app.registry);
    if (g_app.display)
        wl_display_disconnect(g_app.display);

    return g_app.exit_code;
}
