// SPDX-License-Identifier: MIT

#pragma once

#include <stdint.h>

// Optional status display: SSD1306 128x64 OLED on I2C (pins in config.h).
// Without a display every function returns at once and nothing else changes.

// Look for the display and show a start-up screen (once, at boot)
void display_init(void);

// Redraw the status and send what changed to the display. Call every 10 ms
// from the main loop: it sends at most one 128-byte page (~3 ms) per call.
void display_task(uint32_t now);

// A key was pressed on the keyboard: brighten the display / switch it back on
// (burn-in protection)
void display_wake(void);

// Show a pairing passkey that has to be typed on the keyboard
// (shown until the connection state changes)
void display_show_passkey(uint32_t passkey);
