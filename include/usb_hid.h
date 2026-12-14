// SPDX-License-Identifier: MIT

#pragma once

// USB HID keyboard + mouse output.
//
// Every press/release call updates a persistent report and queues a snapshot
// of it; usb_hid_task() sends the queued reports one by one whenever the HID
// endpoint is free. kb_delay() inserts a pause between two key operations
// without blocking Bluetooth or USB processing.

#include <stdbool.h>
#include <stdint.h>

#define REPORT_ID_KEYBOARD 1
#define REPORT_ID_MOUSE 2

#define HID_MOD_LCTRL 0x01
#define HID_MOD_LSHIFT 0x02
#define HID_MOD_LALT 0x04
#define HID_MOD_LGUI 0x08
#define HID_MOD_RCTRL 0x10
#define HID_MOD_RSHIFT 0x20
#define HID_MOD_RALT 0x40
#define HID_MOD_RGUI 0x80
#define HID_MOD_CTRL_MASK (HID_MOD_LCTRL | HID_MOD_RCTRL)
#define HID_MOD_SHIFT_MASK (HID_MOD_LSHIFT | HID_MOD_RSHIFT)

#define HID_KEYCODE_MODIFIER_MIN 0xE0  // Left Ctrl
#define HID_KEYCODE_MODIFIER_MAX 0xE7  // Right GUI

void usb_hid_init(void);
void usb_hid_task(void);
// true while the queue still has reports to send
bool usb_hid_busy(void);

// Keyboard (raw HID usage codes, 0xE0-0xE7 = modifiers)
bool kb_press(uint8_t hid_key);
void kb_release(uint8_t hid_key);
void kb_release_all(void);
uint8_t kb_get_modifiers(void);
void kb_set_modifiers(uint8_t modifiers);  // replace the whole modifier byte
void kb_delay(uint32_t ms);                // gap before the next queued report

// Mouse
void mouse_move(int dx, int dy, int wheel);
void mouse_set_buttons(uint8_t buttons);
void mouse_release_all(void);
