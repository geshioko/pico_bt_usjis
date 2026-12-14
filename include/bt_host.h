// SPDX-License-Identifier: MIT

#pragma once

#include <stdbool.h>

// Bluetooth host side: finds a keyboard over BT Classic or BLE and feeds its
// input reports into key_convert / usb_hid. Results are reported through the
// app_on_*() callbacks in app.h. Everything runs from the main loop.

// The keyboard paired last is remembered in flash (BTstack TLV storage, next
// to the link keys / LE bonding information) so that it can reconnect.
typedef enum { BT_KEYBOARD_NONE, BT_KEYBOARD_CLASSIC, BT_KEYBOARD_BLE } bt_keyboard_kind_t;

// Initialise BTstack (L2CAP, SM, GATT client, HIDS client), load the saved
// keyboard and power on
void bt_host_init(void);

// true once the HCI is up and working
bool bt_host_ready(void);

// Kind of the saved (paired) keyboard, BT_KEYBOARD_NONE if there is none
bt_keyboard_kind_t bt_host_saved_keyboard(void);

// Stop everything and forget the saved keyboard and all pairing information
void bt_host_forget_keyboard(void);

// Pairing: start an inquiry; the first HID keyboard found is connected to.
void bt_host_start_classic_scan(void);

// Pairing: start an LE scan; the first device advertising the HID service is connected to.
void bt_host_start_ble_scan(void);

// Wait for the saved keyboard to come back (it is accepted only, no other
// device). Runs until the keyboard is connected (app_on_*_connected) or
// bt_host_stop() is called; failed attempts are retried internally.
//   Classic: accept the keyboard's own reconnection; with page_keyboard the
//            keyboard is also paged a few times (useful after a reboot).
//   BLE:     scan for its advertisements and connect.
void bt_host_start_reconnect(bool page_keyboard);

// Stop scanning / cancel connection attempts / disconnect.
// No app_on_*() callback is made for anything stopped here.
void bt_host_stop(void);
