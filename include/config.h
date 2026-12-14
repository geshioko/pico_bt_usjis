// SPDX-License-Identifier: MIT

#pragma once

// =============================================================================
// User configuration
// Each value can also be overridden from CMake with target_compile_definitions.
// =============================================================================

#define SCAN_MODE_BT_CLASSIC 0
#define SCAN_MODE_BLE 1
#define SCAN_MODE_BOTH 2

#ifndef DEBUG_MODE
#define DEBUG_MODE 0  // 1 = verbose serial log (key events, raw reports)
#endif

#ifndef BLINK_MODE
#define BLINK_MODE 1  // 0 = solid LED while connected (no keypress blinks)
#endif

#ifndef SCAN_MODE
#define SCAN_MODE SCAN_MODE_BOTH  // SCAN_MODE_BT_CLASSIC / SCAN_MODE_BLE / SCAN_MODE_BOTH
#endif

#ifndef US_TO_JIS
#define US_TO_JIS 1  // 1 = convert US keyboard layout to JIS
#endif

// === USB identity ===
// 0xCafe is the TinyUSB test VID. Change it if you have your own VID/PID.
#ifndef USB_VID
#define USB_VID 0xCafe
#endif
#ifndef USB_PID
#define USB_PID 0x4A15
#endif

// === Timing ===
#define STARTUP_DELAY_MS 3000          // time to open a serial monitor
#define CLASSIC_SCAN_TIMEOUT_MS 10000  // 10 seconds
#define CLASSIC_INQUIRY_TIME_MS 5000   // inquiry length
#define CLASSIC_CONNECT_TIMEOUT_MS 30000
#define BLE_SCAN_TIMEOUT_MS 15000  // 15 seconds
#define BLE_CONNECT_TIMEOUT_MS 30000
#define RETRY_DELAY_MS 5000  // BOTH_FAILED / DISCONNECTED -> restart scan

// === Reconnection of the saved keyboard ===
#define RECONNECT_DELAY_MS 1000                   // disconnect -> start waiting for the keyboard
#define CLASSIC_RECONNECT_PAGE_ATTEMPTS 3         // after boot: page the keyboard this many times
#define CLASSIC_RECONNECT_PAGE_INTERVAL_MS 10000  // pause between page attempts
#define CLASSIC_RECONNECT_SETUP_TIMEOUT_MS 15000  // Control channel open, Interrupt channel missing
#define BLE_RECONNECT_CONNECT_TIMEOUT_MS 10000    // advertisement seen -> connection established
#define BLE_RECONNECT_SETUP_TIMEOUT_MS 30000      // connected -> HID service ready

// === BOOTSEL button ===
// Short press: reboot. Hold this long: forget the keyboard and start pairing.
#define BOOTSEL_LONG_PRESS_MS 3000

// === LED timing ===
#define LED_CELEBRATION_BLINK_MS 150
#define LED_ACTIVITY_OFF_MS 50
#define LED_SCAN_BLINK_MS 1000
#define LED_CONNECT_BLINK_MS 250
#define LED_FAILED_BLINK_MS 2000
#define LED_RECONNECT_PERIOD_MS 1500  // waiting for the saved keyboard: short flash every 1.5 s
#define LED_RECONNECT_ON_MS 100

// Small delay to stabilize modifier transitions on Windows
#define MODIFIER_SETTLE_DELAY_MS 5
// How long the Hankaku/Zenkaku key is held for Ctrl+Space
#define IME_TOGGLE_HOLD_MS 20

#if DEBUG_MODE
#define DBG(...) printf(__VA_ARGS__)
#else
#define DBG(...) \
    do {         \
    } while (0)
#endif
