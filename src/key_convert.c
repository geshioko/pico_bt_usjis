// SPDX-License-Identifier: MIT

#include "key_convert.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "usb_hid.h"

#define HID_KEY_SPACE 0x2C
#define HID_KEY_GRAVE 0x35  // Grave accent / Hankaku-Zenkaku on JIS keyboards
#define HID_KEY_ERROR_ROLLOVER 0x01

#define MAX_REPORT_KEYS 16

// US to JIS conversion table
typedef struct {
    uint8_t us_hid_key;    // US HID key code
    bool us_needs_shift;   // Whether Shift is needed in US layout
    uint8_t jis_hid_key;   // JIS HID key code
    bool jis_needs_shift;  // Whether Shift is needed in JIS layout
} key_conversion_t;

// Conversion table for US to JIS layout (symbol keys that differ)
// Format: {US_key, US_shift_state, JIS_key, JIS_shift_state}
static const key_conversion_t us_to_jis_map[] = {
    // Number row symbols (Shift pressed)
    {0x1F, true, 0x2F, false},  // Shift+2: @ → @ (JIS @ key without shift)
    {0x23, true, 0x2E, false},  // Shift+6: ^ → ^ (JIS ^ key without shift)
    {0x24, true, 0x23, true},   // Shift+7: & → Shift+6 (& on JIS)
    {0x25, true, 0x34, true},   // Shift+8: * → Shift+: (* on JIS)
    {0x26, true, 0x25, true},   // Shift+9: ( → Shift+8 (( on JIS)
    {0x27, true, 0x26, true},   // Shift+0: ) → Shift+9 () on JIS)

    // Minus and equals
    {0x2D, true, 0x87, true},   // Shift+-: _ → Shift+RO (_ on JIS)
    {0x2E, false, 0x2D, true},  // =: = → Shift+- (= on JIS)
    {0x2E, true, 0x33, true},   // Shift+=: + → Shift+; (+ on JIS)

    // Brackets
    {0x2F, false, 0x30, false},  // [: [ → ] key ([ on JIS)
    {0x2F, true, 0x30, true},    // Shift+[: { → Shift+] ({ on JIS)
    {0x30, false, 0x31, false},  // ]: ] → \ key (] on JIS)
    {0x30, true, 0x31, true},    // Shift+]: } → Shift+\ (} on JIS)

    // Backslash
    {0x31, false, 0x87, false},  // \: \ → RO key (\ on JIS)
    {0x31, true, 0x89, true},    // Shift+\: | → Shift+YEN (| on JIS)

    // Semicolon and quote
    {0x33, true, 0x34, false},  // Shift+;: : → : key without shift (: on JIS)
    {0x34, false, 0x24, true},  // ': ' → Shift+7 (' on JIS)
    {0x34, true, 0x1F, true},   // Shift+': " → Shift+2 (" on JIS)

    // Backtick
    {0x35, false, 0x2F, true},  // `: ` → Shift+@ (` on JIS)
    {0x35, true, 0x2E, true},   // Shift+`: ~ → Shift+^ (~ on JIS)
};

#define US_TO_JIS_MAP_SIZE (sizeof(us_to_jis_map) / sizeof(us_to_jis_map[0]))

typedef struct {
    uint8_t hid_key;      // Final HID key code to send
    bool requires_shift;  // Whether shift should be pressed for this key
} conversion_result_t;

// --- input side state ---
static uint8_t last_modifiers = 0;
static uint8_t last_keys[MAX_REPORT_KEYS];
static int last_key_count = 0;
static uint8_t phys_modifiers = 0;  // modifiers currently held on the Bluetooth keyboard

// --- per physical key ---
static bool key_is_down[256];
// HID code that is held on the USB side for this physical key (0 = nothing held:
// the key was sent as a tap, or it was the Space of Ctrl+Space).
// Releasing uses this, so a key is always released with the code it was pressed
// with even if Shift/Ctrl changed in between.
static uint8_t key_out[256];

/**
 * Checks if a HID key code should be subject to US→JIS conversion.
 * Only alphanumeric and symbol keys are convertible.
 */
static bool is_convertible_key(uint8_t hid_key) {
    return ((hid_key >= 0x04 && hid_key <= 0x1D) ||  // Letters A-Z
            (hid_key >= 0x1E && hid_key <= 0x27) ||  // Numbers 1-0
            (hid_key >= 0x2D && hid_key <= 0x38));   // Symbol keys (-, =, [, ], \, ;, ', `, ,, ., /)
}

/**
 * Convert US keyboard HID code to JIS equivalent.
 *
 * Example conversions:
 *   US '[' (0x2F, no shift) → JIS '[' (0x30, no shift)
 *   US '{' (0x2F, shift)    → JIS '{' (0x30, shift)
 *   US '_' (0x2D, shift)    → JIS '_' (0x87 RO, shift)
 *   US '|' (0x31, shift)    → JIS '|' (0x89 YEN, shift)
 */
static conversion_result_t convert_key_for_jis(uint8_t input_hid_key, bool shift_currently_pressed) {
    conversion_result_t result = {input_hid_key, shift_currently_pressed};

    if (!US_TO_JIS) return result;
    if (!is_convertible_key(input_hid_key)) return result;

    for (unsigned i = 0; i < US_TO_JIS_MAP_SIZE; i++) {
        if (us_to_jis_map[i].us_hid_key == input_hid_key && us_to_jis_map[i].us_needs_shift == shift_currently_pressed) {
            result.hid_key = us_to_jis_map[i].jis_hid_key;
            result.requires_shift = us_to_jis_map[i].jis_needs_shift;
            return result;
        }
    }
    return result;
}

/**
 * Ctrl+Space → Hankaku/Zenkaku (IME toggle).
 * Ctrl is released on the USB side while the grave key is tapped, then the
 * exact Ctrl keys that were held are pressed again.
 */
static void send_ime_toggle(void) {
    uint8_t saved_ctrl = kb_get_modifiers() & HID_MOD_CTRL_MASK;
    kb_set_modifiers(kb_get_modifiers() & (uint8_t)~HID_MOD_CTRL_MASK);
    kb_press(HID_KEY_GRAVE);
    kb_delay(IME_TOGGLE_HOLD_MS);
    kb_release(HID_KEY_GRAVE);
    kb_set_modifiers(kb_get_modifiers() | saved_ctrl);
    DBG("Ctrl+Space detected - sent IME toggle key\n");
}

/**
 * Send a converted key whose shift state differs from what the host currently
 * has: temporarily change Shift, tap the key, restore Shift.
 * (e.g. US '@' = Shift+2, but JIS '@' = no shift on the '@' key)
 */
static void send_with_shift_adjust(uint8_t hid_key, bool requires_shift) {
    uint8_t saved_shift = kb_get_modifiers() & HID_MOD_SHIFT_MASK;
    uint8_t others = kb_get_modifiers() & (uint8_t)~HID_MOD_SHIFT_MASK;

    kb_set_modifiers(others | (requires_shift ? HID_MOD_LSHIFT : 0));
    kb_delay(MODIFIER_SETTLE_DELAY_MS);

    // Tap-release to avoid missing key-up for shifted conversions (e.g. @)
    kb_press(hid_key);
    kb_delay(MODIFIER_SETTLE_DELAY_MS);
    kb_release(hid_key);
    kb_delay(MODIFIER_SETTLE_DELAY_MS);

    // Restore original shift state
    kb_set_modifiers((kb_get_modifiers() & (uint8_t)~HID_MOD_SHIFT_MASK) | saved_shift);
    kb_delay(MODIFIER_SETTLE_DELAY_MS);
}

static void key_pressed(uint8_t key) {
    if (key_is_down[key]) return;  // prevents duplicate events
    key_is_down[key] = true;
    key_out[key] = 0;

    bool ctrl = (phys_modifiers & HID_MOD_CTRL_MASK) != 0;
    bool shift = (phys_modifiers & HID_MOD_SHIFT_MASK) != 0;

    // Handle Ctrl+Space → IME toggle first
    if (key == HID_KEY_SPACE && ctrl) {
        send_ime_toggle();
        return;  // its release is swallowed (key_out == 0)
    }

    // If Ctrl is pressed, disable US->JIS conversion and send raw keys.
    // This keeps Shift+Ctrl+Number shortcuts working.
    if (ctrl) {
        if (kb_press(key)) key_out[key] = key;
        DBG("Key %02X DOWN (raw, Ctrl held)\n", key);
        return;
    }

    conversion_result_t conv = convert_key_for_jis(key, shift);
    bool host_shift = (kb_get_modifiers() & HID_MOD_SHIFT_MASK) != 0;

    if (conv.requires_shift == host_shift) {
        if (kb_press(conv.hid_key)) key_out[key] = conv.hid_key;
    } else {
        send_with_shift_adjust(conv.hid_key, conv.requires_shift);
    }
    DBG("Key %02X DOWN -> %02X%s\n", key, conv.hid_key, conv.requires_shift ? " +Shift" : "");
}

static void key_released(uint8_t key) {
    if (!key_is_down[key]) return;
    key_is_down[key] = false;
    if (key_out[key]) {
        kb_release(key_out[key]);
        key_out[key] = 0;
    }
    DBG("Key %02X UP\n", key);
}

static bool contains(const uint8_t* keys, int count, uint8_t key) {
    for (int i = 0; i < count; i++) {
        if (keys[i] == key) return true;
    }
    return false;
}

void kc_reset(void) {
    last_modifiers = 0;
    last_key_count = 0;
    phys_modifiers = 0;
    memset(key_is_down, 0, sizeof(key_is_down));
    memset(key_out, 0, sizeof(key_out));
    kb_release_all();
}

void kc_process_report(uint8_t modifiers, const uint8_t* keys, int key_count) {
    // Copy the valid key codes (drop empty slots and modifier usages)
    uint8_t new_keys[MAX_REPORT_KEYS];
    int new_count = 0;
    bool rollover_error = false;
    for (int i = 0; i < key_count; i++) {
        uint8_t k = keys[i];
        if (k == HID_KEY_ERROR_ROLLOVER) rollover_error = true;
        if (k < 0x04 || (k >= HID_KEYCODE_MODIFIER_MIN && k <= HID_KEYCODE_MODIFIER_MAX)) continue;
        if (new_count < MAX_REPORT_KEYS && !contains(new_keys, new_count, k)) new_keys[new_count++] = k;
    }

    // Modifiers first, so the host's Shift/Ctrl state is up to date when the
    // keys of the same report are converted.
    uint8_t changed = modifiers ^ last_modifiers;
    for (int bit = 0; bit < 8; bit++) {
        uint8_t mask = (uint8_t)(1u << bit);
        if (!(changed & mask)) continue;
        uint8_t code = (uint8_t)(HID_KEYCODE_MODIFIER_MIN + bit);
        if (modifiers & mask) {
            kb_press(code);
        } else {
            kb_release(code);
        }
    }
    last_modifiers = modifiers;
    phys_modifiers = modifiers;

    // "Too many keys pressed": keep the previous key state
    if (rollover_error) return;

    // Determine which keys were released (in last_keys but not in new_keys)
    for (int i = 0; i < last_key_count; i++) {
        if (!contains(new_keys, new_count, last_keys[i])) key_released(last_keys[i]);
    }

    // Determine which keys were newly pressed (in new_keys but not in last_keys)
    for (int i = 0; i < new_count; i++) {
        if (!contains(last_keys, last_key_count, new_keys[i])) key_pressed(new_keys[i]);
    }

    memcpy(last_keys, new_keys, (size_t)new_count);
    last_key_count = new_count;
}
