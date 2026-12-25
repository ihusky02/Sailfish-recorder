/* Generated from protocol/lipstick-recorder.xml (MIT License, Jolla Ltd.) */
#include <stdlib.h>
#include <stdint.h>
#include <wayland-util.h>

extern const struct wl_interface lipstick_recorder_interface;
extern const struct wl_interface wl_buffer_interface;
extern const struct wl_interface wl_output_interface;

static const struct wl_interface *lipstick_recorder_types[] = {
    NULL,
    NULL,
    NULL,
    NULL,
    &lipstick_recorder_interface,
    &wl_output_interface,
    &wl_buffer_interface,
    &wl_buffer_interface,
    NULL,
    NULL,
    NULL,
    &wl_buffer_interface,
};

static const struct wl_message lipstick_recorder_manager_requests[] = {
    { "create_recorder", "no", lipstick_recorder_types + 4 },
};

const struct wl_interface lipstick_recorder_manager_interface = {
    "lipstick_recorder_manager", 1,
    1, lipstick_recorder_manager_requests,
    0, NULL,
};

static const struct wl_message lipstick_recorder_requests[] = {
    { "destroy", "", lipstick_recorder_types + 0 },
    { "record_frame", "o", lipstick_recorder_types + 6 },
    { "repaint", "", lipstick_recorder_types + 0 },
};

static const struct wl_message lipstick_recorder_events[] = {
    { "setup", "iiii", lipstick_recorder_types + 0 },
    { "frame", "oui", lipstick_recorder_types + 7 },
    { "failed", "io", lipstick_recorder_types + 10 },
    { "cancelled", "o", lipstick_recorder_types + 6 },
};

const struct wl_interface lipstick_recorder_interface = {
    "lipstick_recorder", 1,
    3, lipstick_recorder_requests,
    4, lipstick_recorder_events,
};
