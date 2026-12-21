// SPDX-License-Identifier: MIT

#pragma once

#include <stdbool.h>
#include <stdint.h>

// Connection state of the application (main.c).
//   Pairing:   INIT -> SCANNING_CLASSIC / SCANNING_BLE -> *_CONNECTING -> *_CONNECTED
//   Reconnect: INIT / DISCONNECTED -> RECONNECTING -> *_CONNECTED
typedef enum {
    INIT,
    RECONNECTING,
    SCANNING_CLASSIC,
    CLASSIC_CONNECTING,
    CLASSIC_CONNECTED,
    SCANNING_BLE,
    BLE_CONNECTING,
    BLE_CONNECTED,
    BOTH_FAILED,
    DISCONNECTED
} connection_state_t;

connection_state_t app_get_state(void);

// Notifications from bt_host.c (all called from the main loop context)
void app_on_classic_keyboard_found(void);
void app_on_classic_connected(void);
void app_on_classic_connection_failed(uint8_t status);
void app_on_ble_keyboard_found(void);
void app_on_ble_connected(void);
void app_on_ble_connection_failed(void);
void app_on_disconnected(void);

// LED helpers
void led_activity(void);

// How long BOOTSEL has been held down (debounced), 0 while it is up
uint32_t app_bootsel_held_ms(uint32_t now);
