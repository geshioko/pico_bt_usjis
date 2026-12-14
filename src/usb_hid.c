// SPDX-License-Identifier: MIT

#include "usb_hid.h"

#include <string.h>

#include "pico/time.h"
#include "tusb.h"

// -----------------------------------------------------------------------------
// Report queue
// -----------------------------------------------------------------------------

typedef struct {
    uint8_t report_id;
    uint8_t len;
    uint8_t data[8];
    uint16_t delay_after_ms;  // minimum gap before the next report is sent
} queued_report_t;

#define REPORT_QUEUE_LEN 128

static queued_report_t queue[REPORT_QUEUE_LEN];
static uint16_t q_head = 0;
static uint16_t q_count = 0;
static uint64_t next_send_us = 0;
static uint64_t last_wakeup_us = 0;

// Persistent keyboard / mouse state (what the host currently sees)
static uint8_t kb_modifiers = 0;
static uint8_t kb_keys[6] = {0};
static uint8_t mouse_buttons = 0;

// Set when a state report could not be queued (queue full). Once the queue has
// drained, the current state is sent again so the host never keeps a stale
// "key down" / "button down".
static bool kb_resync_pending = false;
static bool mouse_resync_pending = false;

static queued_report_t* queue_tail(void) {
    if (q_count == 0) return NULL;
    return &queue[(q_head + q_count - 1) % REPORT_QUEUE_LEN];
}

static bool enqueue(uint8_t report_id, const uint8_t* data, uint8_t len) {
    if (q_count >= REPORT_QUEUE_LEN) return false;
    queued_report_t* r = &queue[(q_head + q_count) % REPORT_QUEUE_LEN];
    q_count++;
    r->delay_after_ms = 0;
    r->report_id = report_id;
    r->len = len;
    memcpy(r->data, data, len);
    return true;
}

static void queue_keyboard_report(void) {
    uint8_t data[8];
    data[0] = kb_modifiers;
    data[1] = 0;
    memcpy(&data[2], kb_keys, 6);
    if (!enqueue(REPORT_ID_KEYBOARD, data, sizeof(data))) kb_resync_pending = true;
}

static void queue_mouse_buttons_report(void) {
    uint8_t data[5] = {mouse_buttons, 0, 0, 0, 0};
    if (!enqueue(REPORT_ID_MOUSE, data, sizeof(data))) mouse_resync_pending = true;
}

// Drop queued reports; the current state is re-sent once the host is back
static void discard_queue(void) {
    q_count = 0;
    kb_resync_pending = true;
    mouse_resync_pending = true;
}

void usb_hid_init(void) {
    tud_init(0);
}

bool usb_hid_busy(void) {
    return q_count != 0;
}

void usb_hid_task(void) {
    if (q_count == 0) {
        if (!tud_mounted() || tud_suspended()) return;
        if (kb_resync_pending) {
            kb_resync_pending = false;
            queue_keyboard_report();
        }
        if (mouse_resync_pending) {
            mouse_resync_pending = false;
            queue_mouse_buttons_report();
        }
        if (q_count == 0) return;
    }

    if (!tud_mounted()) {
        discard_queue();  // nobody to send to; the persistent state is kept
        return;
    }

    uint64_t now = time_us_64();

    if (tud_suspended()) {
        // Host is asleep: try to wake it (like a real keyboard would)
        if (now - last_wakeup_us > 500 * 1000) {
            last_wakeup_us = now;
            if (!tud_remote_wakeup()) {
                discard_queue();  // remote wakeup not allowed by host
            }
        }
        return;
    }

    if (now < next_send_us) return;
    if (!tud_hid_ready()) return;

    queued_report_t* r = &queue[q_head];
    if (tud_hid_report(r->report_id, r->data, r->len)) {
        next_send_us = now + (uint64_t)r->delay_after_ms * 1000u;
        q_head = (q_head + 1) % REPORT_QUEUE_LEN;
        q_count--;
    }
}

// -----------------------------------------------------------------------------
// Keyboard
// -----------------------------------------------------------------------------

bool kb_press(uint8_t k) {
    if (k >= HID_KEYCODE_MODIFIER_MIN && k <= HID_KEYCODE_MODIFIER_MAX) {
        kb_modifiers |= (uint8_t)(1u << (k - HID_KEYCODE_MODIFIER_MIN));
        queue_keyboard_report();
        return true;
    }
    if (k == 0 || k > HID_KEYCODE_MODIFIER_MAX) return false;

    int free_slot = -1;
    bool present = false;
    for (int i = 0; i < 6; i++) {
        if (kb_keys[i] == k) present = true;
        if (kb_keys[i] == 0 && free_slot < 0) free_slot = i;
    }
    if (!present) {
        if (free_slot < 0) return false;  // 6 keys already down
        kb_keys[free_slot] = k;
    }
    queue_keyboard_report();
    return true;
}

void kb_release(uint8_t k) {
    if (k >= HID_KEYCODE_MODIFIER_MIN && k <= HID_KEYCODE_MODIFIER_MAX) {
        kb_modifiers &= (uint8_t)~(1u << (k - HID_KEYCODE_MODIFIER_MIN));
    } else if (k != 0) {
        for (int i = 0; i < 6; i++) {
            if (kb_keys[i] == k) kb_keys[i] = 0;
        }
    }
    queue_keyboard_report();
}

void kb_release_all(void) {
    kb_modifiers = 0;
    memset(kb_keys, 0, sizeof(kb_keys));
    queue_keyboard_report();
}

uint8_t kb_get_modifiers(void) {
    return kb_modifiers;
}

void kb_set_modifiers(uint8_t modifiers) {
    kb_modifiers = modifiers;
    queue_keyboard_report();
}

void kb_delay(uint32_t ms) {
    queued_report_t* tail = queue_tail();
    if (tail) {
        uint32_t d = tail->delay_after_ms + ms;
        tail->delay_after_ms = d > 0xFFFF ? 0xFFFF : (uint16_t)d;
    } else {
        uint64_t t = time_us_64() + (uint64_t)ms * 1000u;
        if (t > next_send_us) next_send_us = t;
    }
}

// -----------------------------------------------------------------------------
// Mouse (report layout of TUD_HID_REPORT_DESC_MOUSE: buttons, x, y, wheel, pan)
// -----------------------------------------------------------------------------

static int clamp8(int v) {
    return v > 127 ? 127 : (v < -127 ? -127 : v);
}

static void queue_mouse_report(int dx, int dy, int wheel) {
    // Merge with a not-yet-sent movement report when possible
    queued_report_t* tail = queue_tail();
    if (tail && tail->report_id == REPORT_ID_MOUSE && tail->data[0] == mouse_buttons && tail->delay_after_ms == 0) {
        int nx = (int8_t)tail->data[1] + dx;
        int ny = (int8_t)tail->data[2] + dy;
        int nw = (int8_t)tail->data[3] + wheel;
        if (nx == clamp8(nx) && ny == clamp8(ny) && nw == clamp8(nw)) {
            tail->data[1] = (uint8_t)(int8_t)nx;
            tail->data[2] = (uint8_t)(int8_t)ny;
            tail->data[3] = (uint8_t)(int8_t)nw;
            return;
        }
    }
    uint8_t data[5] = {mouse_buttons, (uint8_t)(int8_t)dx, (uint8_t)(int8_t)dy, (uint8_t)(int8_t)wheel, 0};
    enqueue(REPORT_ID_MOUSE, data, sizeof(data));  // movement is simply dropped if the queue is full
}

void mouse_move(int dx, int dy, int wheel) {
    // Split large movements into several reports instead of truncating them
    for (int i = 0; i < 8 && (dx || dy || wheel); i++) {
        int sx = clamp8(dx), sy = clamp8(dy), sw = clamp8(wheel);
        queue_mouse_report(sx, sy, sw);
        dx -= sx;
        dy -= sy;
        wheel -= sw;
    }
}

void mouse_set_buttons(uint8_t buttons) {
    if (buttons == mouse_buttons) return;
    mouse_buttons = buttons;
    queue_mouse_buttons_report();
}

void mouse_release_all(void) {
    mouse_set_buttons(0);
}

// -----------------------------------------------------------------------------
// TinyUSB HID callbacks
// -----------------------------------------------------------------------------

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t* buffer,
                               uint16_t reqlen) {
    (void)instance;
    (void)report_type;
    if (report_id == REPORT_ID_KEYBOARD && reqlen >= 8) {
        buffer[0] = kb_modifiers;
        buffer[1] = 0;
        memcpy(&buffer[2], kb_keys, 6);
        return 8;
    }
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const* buffer,
                           uint16_t bufsize) {
    // Keyboard LED output report (NumLock/CapsLock/...) - not used
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)bufsize;
}
