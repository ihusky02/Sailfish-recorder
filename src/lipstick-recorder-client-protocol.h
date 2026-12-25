/* Generated from protocol/lipstick-recorder.xml (MIT License, Jolla Ltd.) */
#ifndef LIPSTICK_RECORDER_CLIENT_PROTOCOL_H
#define LIPSTICK_RECORDER_CLIENT_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <wayland-client.h>

#ifdef __cplusplus
extern "C" {
#endif

struct lipstick_recorder;
struct lipstick_recorder_manager;
struct wl_buffer;
struct wl_output;

extern const struct wl_interface lipstick_recorder_manager_interface;
extern const struct wl_interface lipstick_recorder_interface;

#define LIPSTICK_RECORDER_MANAGER_CREATE_RECORDER 0
#define LIPSTICK_RECORDER_MANAGER_CREATE_RECORDER_SINCE_VERSION 1

static inline void
lipstick_recorder_manager_set_user_data(struct lipstick_recorder_manager *mgr, void *user_data)
{
    wl_proxy_set_user_data((struct wl_proxy *)mgr, user_data);
}

static inline void *
lipstick_recorder_manager_get_user_data(struct lipstick_recorder_manager *mgr)
{
    return wl_proxy_get_user_data((struct wl_proxy *)mgr);
}

static inline void
lipstick_recorder_manager_destroy(struct lipstick_recorder_manager *mgr)
{
    wl_proxy_destroy((struct wl_proxy *)mgr);
}

static inline struct lipstick_recorder *
lipstick_recorder_manager_create_recorder(struct lipstick_recorder_manager *mgr,
                                          struct wl_output *output)
{
    struct wl_proxy *recorder;
    recorder = wl_proxy_marshal_constructor((struct wl_proxy *)mgr,
                                            LIPSTICK_RECORDER_MANAGER_CREATE_RECORDER,
                                            &lipstick_recorder_interface,
                                            NULL,
                                            output);
    return (struct lipstick_recorder *)recorder;
}

#ifndef LIPSTICK_RECORDER_RESULT_ENUM
#define LIPSTICK_RECORDER_RESULT_ENUM
enum lipstick_recorder_result {
    LIPSTICK_RECORDER_RESULT_BAD_BUFFER = 2,
};
#endif

#ifndef LIPSTICK_RECORDER_TRANSFORM_ENUM
#define LIPSTICK_RECORDER_TRANSFORM_ENUM
enum lipstick_recorder_transform {
    LIPSTICK_RECORDER_TRANSFORM_NORMAL = 1,
    LIPSTICK_RECORDER_TRANSFORM_Y_INVERTED = 2,
};
#endif

struct lipstick_recorder_listener {
    void (*setup)(void *data,
                  struct lipstick_recorder *lipstick_recorder,
                  int32_t width,
                  int32_t height,
                  int32_t stride,
                  int32_t format);
    void (*frame)(void *data,
                  struct lipstick_recorder *lipstick_recorder,
                  struct wl_buffer *buffer,
                  uint32_t time,
                  int32_t transform);
    void (*failed)(void *data,
                   struct lipstick_recorder *lipstick_recorder,
                   int32_t result,
                   struct wl_buffer *buffer);
    void (*cancelled)(void *data,
                      struct lipstick_recorder *lipstick_recorder,
                      struct wl_buffer *buffer);
};

static inline int
lipstick_recorder_add_listener(struct lipstick_recorder *recorder,
                               const struct lipstick_recorder_listener *listener,
                               void *data)
{
    return wl_proxy_add_listener((struct wl_proxy *)recorder,
                                 (void (**)(void))listener,
                                 data);
}

#define LIPSTICK_RECORDER_DESTROY 0
#define LIPSTICK_RECORDER_RECORD_FRAME 1
#define LIPSTICK_RECORDER_REPAINT 2

static inline void
lipstick_recorder_destroy(struct lipstick_recorder *recorder)
{
    wl_proxy_marshal((struct wl_proxy *)recorder, LIPSTICK_RECORDER_DESTROY);
    wl_proxy_destroy((struct wl_proxy *)recorder);
}

static inline void
lipstick_recorder_record_frame(struct lipstick_recorder *recorder,
                               struct wl_buffer *buffer)
{
    wl_proxy_marshal((struct wl_proxy *)recorder, LIPSTICK_RECORDER_RECORD_FRAME, buffer);
}

static inline void
lipstick_recorder_repaint(struct lipstick_recorder *recorder)
{
    wl_proxy_marshal((struct wl_proxy *)recorder, LIPSTICK_RECORDER_REPAINT);
}

#ifdef __cplusplus
}
#endif

#endif /* LIPSTICK_RECORDER_CLIENT_PROTOCOL_H */
