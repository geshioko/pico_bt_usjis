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

#ifndef LED_ON_WHEN_CONNECTED
#define LED_ON_WHEN_CONNECTED 0  // 0 = LED off while connected, 1 = LED on while connected
#endif

#ifndef BLINK_MODE
#define BLINK_MODE 0  // 1 = brief LED pulse on every key press while connected
#endif

#ifndef SCAN_MODE
#define SCAN_MODE SCAN_MODE_BOTH  // SCAN_MODE_BT_CLASSIC / SCAN_MODE_BLE / SCAN_MODE_BOTH
#endif

// Conversion mode used until one is chosen with the BOOTSEL button (the chosen
// mode is saved in flash): KC_MODE_NONE / KC_MODE_US2JIS / KC_MODE_JIS2US
// (names from key_convert.h)
#ifndef DEFAULT_CONVERT_MODE
#define DEFAULT_CONVERT_MODE KC_MODE_NONE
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
// Short press: next conversion mode. Hold this long: forget the keyboard and start pairing.
#define BOOTSEL_LONG_PRESS_MS 3000
// A press or release counts only after the button reads the same for this long
// (ignores contact bounce and single-sample glitches; sampled every 10 ms)
#define BOOTSEL_DEBOUNCE_MS 30

// === LED timing ===
#define LED_CELEBRATION_BLINK_MS 150
#define LED_ACTIVITY_PULSE_MS 50  // BLINK_MODE: LED pulse length on a key press
#define LED_SCAN_BLINK_MS 1000
#define LED_CONNECT_BLINK_MS 250
#define LED_FAILED_BLINK_MS 2000
#define LED_RECONNECT_PERIOD_MS 1500  // waiting for the saved keyboard: short flash every 1.5 s
#define LED_RECONNECT_ON_MS 100

// === OLED status display (optional) ===
// SSD1306 128x64 on I2C (address 0x3C or 0x3D). It is looked for at boot;
// without one nothing changes. The I2C block follows from the pins
// (GP4/GP5 = I2C0).
#ifndef OLED_I2C_SDA_PIN
#define OLED_I2C_SDA_PIN 4
#endif
#ifndef OLED_I2C_SCL_PIN
#define OLED_I2C_SCL_PIN 5
#endif
#define OLED_I2C_BAUD 400000
#ifndef OLED_ROTATE_180
#define OLED_ROTATE_180 0  // 1 = turn the picture upside down
#endif
#define OLED_CONTRAST 0x40      // 0x00-0xFF (lower = dimmer, slower burn-in)
#define OLED_CONTRAST_DIM 0x01  // contrast while dimmed
// Burn-in protection. Activity = a key press or a change on the screen
// (mode, connection, USB). 0 = never.
#ifndef OLED_DIM_MS
#define OLED_DIM_MS 30000  // dim after this long without activity
#endif
#ifndef OLED_OFF_MS
#define OLED_OFF_MS 300000  // switch off after this long without activity (5 minutes)
#endif
#ifndef OLED_SHIFT_MS
#define OLED_SHIFT_MS 60000  // while on, move the picture by a pixel this often
#endif
#ifndef OLED_MODE_DRIFT_MS
#define OLED_MODE_DRIFT_MS 500  // while on, move the mode text (top) by a pixel this often
#endif
// Keyboard and USB connected this long: the details below the mode slide away
// and a typing graph is shown instead (0 = always show the details)
#ifndef OLED_INFO_HIDE_MS
#define OLED_INFO_HIDE_MS 10000
#endif
#ifndef OLED_WAVE_STEP_MS
#define OLED_WAVE_STEP_MS 150  // the typing graph moves by a pixel this often
#endif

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
