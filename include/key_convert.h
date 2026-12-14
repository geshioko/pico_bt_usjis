// SPDX-License-Identifier: MIT

#pragma once

#include <stdint.h>

// US -> JIS conversion and key forwarding (shared by BT Classic and BLE).
//
// Both Bluetooth paths hand over the full keyboard state (modifier byte +
// pressed key codes); this module works out what changed and sends the
// matching USB HID key presses/releases.

// Forget all pressed keys and release everything on the USB side
void kc_reset(void);

// Process one keyboard input report.
//   modifiers: HID modifier bits (bit0 = Left Ctrl ... bit7 = Right GUI)
//   keys:      pressed key usage codes (0 entries are ignored)
void kc_process_report(uint8_t modifiers, const uint8_t* keys, int key_count);
