// SPDX-License-Identifier: MIT

#pragma once

#include <stdint.h>

// Layout conversion (US -> JIS / JIS -> US) and key forwarding (shared by
// BT Classic and BLE).
//
// Both Bluetooth paths hand over the full keyboard state (modifier byte +
// pressed key codes); this module works out what changed and sends the
// matching USB HID key presses/releases.

// Conversion mode. A BOOTSEL short press steps through them in this order.
typedef enum {
    KC_MODE_NONE,    // key codes are sent unchanged
    KC_MODE_US2JIS,  // US keyboard on a computer set to the JIS layout
    KC_MODE_JIS2US,  // JIS keyboard on a computer set to the US layout
    KC_MODE_COUNT
} kc_mode_t;

// Change the conversion mode. All keys are released first, so that no key
// pressed with the old mapping stays held.
void kc_set_mode(kc_mode_t mode);
kc_mode_t kc_get_mode(void);
const char* kc_mode_name(kc_mode_t mode);

// Forget all pressed keys and release everything on the USB side
void kc_reset(void);

// Process one keyboard input report.
//   modifiers: HID modifier bits (bit0 = Left Ctrl ... bit7 = Right GUI)
//   keys:      pressed key usage codes (0 entries are ignored)
void kc_process_report(uint8_t modifiers, const uint8_t* keys, int key_count);
