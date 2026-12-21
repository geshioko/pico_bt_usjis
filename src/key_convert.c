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

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

// Conversion table entry: in_key (with in_shift) on the Bluetooth keyboard is
// sent to the computer as out_key (with out_shift). out_key 0 = send nothing.
typedef struct {
    uint8_t in_key;
    bool in_shift;
    uint8_t out_key;
    bool out_shift;
} key_conversion_t;

// US keyboard -> computer set to the JIS layout (symbol keys that differ)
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

// JIS keyboard -> computer set to the US layout (symbol keys that differ)
// Format: {JIS_key, JIS_shift_state, US_key, US_shift_state}
// The Hankaku/Zenkaku key (0x35) and the Henkan/Muhenkan/Kana keys are sent unchanged.
static const key_conversion_t jis_to_us_map[] = {
    // Number row symbols (Shift pressed)
    {0x1F, true, 0x34, true},   // Shift+2: " → Shift+' (" on US)
    {0x23, true, 0x24, true},   // Shift+6: & → Shift+7 (& on US)
    {0x24, true, 0x34, false},  // Shift+7: ' → ' key without shift (' on US)
    {0x25, true, 0x26, true},   // Shift+8: ( → Shift+9 (( on US)
    {0x26, true, 0x27, true},   // Shift+9: ) → Shift+0 () on US)
    {0x27, true, 0x00, false},  // Shift+0: types nothing on JIS → send nothing

    // Minus and caret
    {0x2D, true, 0x2E, false},  // Shift+-: = → = key without shift (= on US)
    {0x2E, false, 0x23, true},  // ^: ^ → Shift+6 (^ on US)
    {0x2E, true, 0x35, true},   // Shift+^: ~ → Shift+` (~ on US)

    // Yen
    {0x89, false, 0x31, false},  // YEN: ¥ → \ key (no ¥ on US)
    {0x89, true, 0x31, true},    // Shift+YEN: | → Shift+\ (| on US)

    // At and brackets
    {0x2F, false, 0x1F, true},   // @: @ → Shift+2 (@ on US)
    {0x2F, true, 0x35, false},   // Shift+@: ` → ` key without shift (` on US)
    {0x30, false, 0x2F, false},  // [: [ → [ key ([ on US)
    {0x30, true, 0x2F, true},    // Shift+[: { → Shift+[ ({ on US)
    {0x32, false, 0x30, false},  // ]: ] → ] key (] on US)
    {0x32, true, 0x30, true},    // Shift+]: } → Shift+] (} on US)
    {0x31, false, 0x30, false},  // ] on keyboards that send 0x31 for it
    {0x31, true, 0x30, true},    // } on keyboards that send 0x31 for it

    // Semicolon and colon
    {0x33, true, 0x2E, true},   // Shift+;: + → Shift+= (+ on US)
    {0x34, false, 0x33, true},  // :: : → Shift+; (: on US)
    {0x34, true, 0x25, true},   // Shift+:: * → Shift+8 (* on US)

    // RO
    {0x87, false, 0x31, false},  // RO: \ → \ key (\ on US)
    {0x87, true, 0x2D, true},    // Shift+RO: _ → Shift+- (_ on US)
};

typedef struct {
    uint8_t hid_key;      // Final HID key code to send (0 = nothing)
    bool requires_shift;  // Whether shift should be pressed for this key
} conversion_result_t;

static kc_mode_t mode = KC_MODE_NONE;

// --- input side state ---
static uint8_t last_modifiers = 0;
static uint8_t last_keys[MAX_REPORT_KEYS];
static int last_key_count = 0;
static uint8_t phys_modifiers = 0;  // modifiers currently held on the Bluetooth keyboard

// --- per physical key ---
static bool key_is_down[256];
// HID code that is held on the USB side for this physical key (0 = nothing held:
// it was the Space of Ctrl+Space, it sends nothing, or it was already released
// on the USB side: mode change, another key took its code, a modifier changed
// what it stands for). Releasing uses this, so a key is always released with
// the code it was pressed with even if Shift/Ctrl changed in between.
static uint8_t key_out[256];

// Key held with a Shift state that differs from the keyboard's (e.g. US2JIS
// '@': Shift+2 on the keyboard, the JIS @ key without Shift on the USB side).
// The USB side keeps that Shift state while the key is held, so the computer's
// key repeat types the right character. It ends when the key is released,
// another key is pressed (the computer repeats only the last key anyway) or a
// modifier changes. 0 = none.
static uint8_t shifted_key = 0;

/**
 * Convert a key (with the current Shift state) for the active mode.
 * Keys that are not in the mode's table are sent unchanged.
 *
 * Example conversions:
 *   US2JIS: US '[' (0x2F, no shift)  → JIS '[' (0x30, no shift)
 *           US '_' (0x2D, shift)     → JIS '_' (0x87 RO, shift)
 *   JIS2US: JIS '@' (0x2F, no shift) → US '@' (0x1F, shift)
 *           JIS '|' (0x89, shift)    → US '|' (0x31, shift)
 */
static conversion_result_t convert_key(uint8_t input_hid_key, bool shift_currently_pressed) {
    conversion_result_t result = {input_hid_key, shift_currently_pressed};

    const key_conversion_t* map;
    size_t map_size;
    switch (mode) {
        case KC_MODE_US2JIS:
            map = us_to_jis_map;
            map_size = ARRAY_SIZE(us_to_jis_map);
            break;
        case KC_MODE_JIS2US:
            map = jis_to_us_map;
            map_size = ARRAY_SIZE(jis_to_us_map);
            break;
        default:
            return result;
    }

    for (size_t i = 0; i < map_size; i++) {
        if (map[i].in_key == input_hid_key && map[i].in_shift == shift_currently_pressed) {
            result.hid_key = map[i].out_key;
            result.requires_shift = map[i].out_shift;
            return result;
        }
    }
    return result;
}

/**
 * Two keys can be sent with the same USB code (e.g. JIS2US: '2' -> 0x1F and
 * '@' -> Shift+0x1F). If another key still holds hid_key on the USB side,
 * release it first, so that the computer sees a new key press instead of a
 * key that is already down. The other key's own release then sends nothing.
 */
static void release_if_held(uint8_t hid_key) {
    for (int k = 0; k < 256; k++) {
        if (key_out[k] == hid_key) {
            kb_release(hid_key);
            key_out[k] = 0;
        }
    }
}

/**
 * Ctrl+Space → Hankaku/Zenkaku (IME toggle).
 * Ctrl is released on the USB side while the grave key is tapped, then the
 * exact Ctrl keys that were held are pressed again.
 */
static void send_ime_toggle(void) {
    release_if_held(HID_KEY_GRAVE);  // e.g. Ctrl+` still held: the tap must be a new key press

    uint8_t saved_ctrl = kb_get_modifiers() & HID_MOD_CTRL_MASK;
    kb_set_modifiers(kb_get_modifiers() & (uint8_t)~HID_MOD_CTRL_MASK);
    kb_press(HID_KEY_GRAVE);
    kb_delay(IME_TOGGLE_HOLD_MS);
    kb_release(HID_KEY_GRAVE);
    kb_set_modifiers(kb_get_modifiers() | saved_ctrl);
    DBG("Ctrl+Space detected - sent IME toggle key\n");
}

// Give the USB side these modifiers, with a short gap before and after the
// change (Windows needs it between a modifier change and a key press)
static void set_host_modifiers(uint8_t modifiers) {
    if (kb_get_modifiers() == modifiers) return;
    kb_delay(MODIFIER_SETTLE_DELAY_MS);
    kb_set_modifiers(modifiers);
    kb_delay(MODIFIER_SETTLE_DELAY_MS);
}

// Release the key held with a changed Shift. The USB modifiers are left as
// they are: the caller sets the ones it needs next.
static void release_shifted_key(void) {
    if (!shifted_key) return;
    kb_release(key_out[shifted_key]);
    key_out[shifted_key] = 0;
    shifted_key = 0;
}

// What a key sends with these modifiers: the key unchanged while Ctrl is held
// (shortcuts keep their physical key), otherwise the converted key.
// hid_key 0 = nothing is held (Ctrl+Space in US2JIS is a tap of the IME key).
static conversion_result_t key_target(uint8_t key, uint8_t modifiers) {
    bool ctrl = (modifiers & HID_MOD_CTRL_MASK) != 0;
    bool shift = (modifiers & HID_MOD_SHIFT_MASK) != 0;
    if (ctrl && mode == KC_MODE_US2JIS && key == HID_KEY_SPACE) return (conversion_result_t){0, false};
    if (ctrl) return (conversion_result_t){key, shift};
    return convert_key(key, shift);
}

/**
 * After a modifier change: a held key that now stands for something else
 * (e.g. JIS2US: '2' held, then Shift: '"' instead of '2') is released on the
 * USB side, so that the computer does not repeat the wrong character. Keys
 * that stay the same (e.g. 'a' -> 'A') keep repeating.
 */
static void release_changed_keys(uint8_t modifiers) {
    bool shift = (modifiers & HID_MOD_SHIFT_MASK) != 0;
    for (int i = 0; i < last_key_count; i++) {
        uint8_t k = last_keys[i];
        if (!key_out[k]) continue;
        conversion_result_t t = key_target(k, modifiers);
        if (t.hid_key != key_out[k] || t.requires_shift != shift) {
            kb_release(key_out[k]);
            key_out[k] = 0;
            DBG("Key %02X released on USB (modifiers changed)\n", k);
        }
    }
}

static void key_pressed(uint8_t key) {
    if (key_is_down[key]) return;  // prevents duplicate events
    key_is_down[key] = true;
    key_out[key] = 0;

    // The computer repeats only the last key pressed: a key held with a
    // changed Shift is released now (its own release then sends nothing)
    release_shifted_key();

    bool ctrl = (phys_modifiers & HID_MOD_CTRL_MASK) != 0;
    bool shift = (phys_modifiers & HID_MOD_SHIFT_MASK) != 0;

    // Handle Ctrl+Space → IME toggle first (US2JIS only: a US keyboard has no
    // Hankaku/Zenkaku key; in the other modes Ctrl+Space is sent unchanged)
    if (mode == KC_MODE_US2JIS && key == HID_KEY_SPACE && ctrl) {
        set_host_modifiers(phys_modifiers);
        send_ime_toggle();
        return;  // its release is swallowed (key_out == 0)
    }

    // While Ctrl is held the key is sent unchanged (keeps Shift+Ctrl+Number
    // shortcuts working), otherwise it is converted
    conversion_result_t conv = key_target(key, phys_modifiers);
    if (conv.hid_key == 0) {
        set_host_modifiers(phys_modifiers);
        DBG("Key %02X DOWN -> nothing\n", key);
        return;  // key_out stays 0, so its release sends nothing either
    }
    release_if_held(conv.hid_key);

    if (conv.requires_shift == shift) {
        set_host_modifiers(phys_modifiers);
        if (kb_press(conv.hid_key)) key_out[key] = conv.hid_key;
    } else {
        // Hold the key with the Shift state it needs
        // (e.g. US '@' = Shift+2, but JIS '@' = the @ key without Shift)
        uint8_t others = phys_modifiers & (uint8_t)~HID_MOD_SHIFT_MASK;
        set_host_modifiers(others | (conv.requires_shift ? HID_MOD_LSHIFT : 0));
        if (kb_press(conv.hid_key)) {
            key_out[key] = conv.hid_key;
            shifted_key = key;
        } else {
            set_host_modifiers(phys_modifiers);  // 6 keys already down: nothing is held
        }
    }
    DBG("Key %02X DOWN -> %02X%s%s\n", key, conv.hid_key, conv.requires_shift ? " +Shift" : "", ctrl ? " (Ctrl held)" : "");
}

static void key_released(uint8_t key) {
    if (!key_is_down[key]) return;
    key_is_down[key] = false;
    if (key == shifted_key) {
        release_shifted_key();
        set_host_modifiers(phys_modifiers);  // back to the keyboard's Shift state
    } else if (key_out[key]) {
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
    shifted_key = 0;
    kb_release_all();
}

void kc_set_mode(kc_mode_t new_mode) {
    if (new_mode >= KC_MODE_COUNT) new_mode = KC_MODE_NONE;

    // Release every key on the USB side, so that no key pressed with the old
    // mapping stays held. Keys still held on the keyboard stay marked as down
    // with nothing held on the USB side: the next report does not type them
    // again, and their release sends nothing. Held modifiers stay held.
    memset(key_out, 0, sizeof(key_out));
    shifted_key = 0;
    kb_release_all();
    if (phys_modifiers) kb_set_modifiers(phys_modifiers);  // also undoes a changed Shift

    mode = new_mode;
}

kc_mode_t kc_get_mode(void) {
    return mode;
}

const char* kc_mode_name(kc_mode_t m) {
    switch (m) {
        case KC_MODE_US2JIS:
            return "US2JIS";
        case KC_MODE_JIS2US:
            return "JIS2US";
        default:
            return "None";
    }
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
    if (changed) {
        // A key held with a changed Shift ends here, and held keys that now
        // stand for something else are released (before the new modifiers
        // reach the computer, so it never repeats a wrong character)
        bool had_shifted_key = shifted_key != 0;
        release_shifted_key();
        release_changed_keys(modifiers);

        if (had_shifted_key) {
            set_host_modifiers(modifiers);  // the USB side's Shift differed from the keyboard's
        } else {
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
