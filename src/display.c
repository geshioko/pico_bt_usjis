// SPDX-License-Identifier: MIT

// Status display on an SSD1306 128x64 OLED over I2C.
//
// The display is optional: display_init() looks for it at 0x3C and 0x3D, and
// when nothing answers the other functions return at once.
//
// display_task() draws the whole screen from the application state into a
// frame buffer, then sends one 8-pixel-high page (128 bytes, ~3 ms at
// 400 kHz) that differs from what the panel shows. Nothing is sent while the
// screen stays the same, and the main loop (Bluetooth, USB) never waits for
// more than one page.
//
// Screen (6x8 text cells, the mode in double size):
//   rows 0-1  conversion mode     (the yellow band of two-colour modules;
//                                  moves slowly from side to side)
//   row  3    connection state
//   row  4    what to do now
//   row  6    saved keyboard
//   row  7    USB
// While a passkey is being entered, rows 3-6 show the passkey instead.
// When the keyboard and USB have both been connected for OLED_INFO_HIDE_MS,
// these details slide away to the right and a typing graph takes their
// place: a new column on the left every OLED_WAVE_STEP_MS, as high as the
// recent typing is fast, flowing to the right. The details slide back as soon
// as something changes.
//
// BOOTSEL feedback, shown over the details / typing graph for a moment:
//   held for HOLD_BAR_DELAY_MS   a bar filling up until the long press
//   held for the long press      "Keyboard forgotten", "Release the button"
//   mode changed                 the mode band flashes inverted, and what the
//                                new mode is for is shown below it
//
// Burn-in protection: the display is dimmed after OLED_DIM_MS and switched
// off after OLED_OFF_MS without activity (a key press or a change on the
// screen), and while it is on the whole picture moves by a pixel every
// OLED_SHIFT_MS. The conversion mode, which is on the screen all the time,
// also moves from one edge to the other and back, a pixel every
// OLED_MODE_DRIFT_MS.

#include "display.h"

#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "bt_host.h"
#include "config.h"
#include "font5x7.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "key_convert.h"
#include "pico/time.h"
#include "tusb.h"

#define OLED_WIDTH 128
#define OLED_PAGES 8  // 64 rows, 8 rows per page

// GP0/GP1, GP4/GP5, GP8/GP9, ... are SDA/SCL of I2C0; GP2/GP3, GP6/GP7, ... of I2C1
_Static_assert(OLED_I2C_SDA_PIN % 2 == 0 && OLED_I2C_SCL_PIN % 4 == OLED_I2C_SDA_PIN % 4 + 1,
               "OLED_I2C_SDA_PIN / OLED_I2C_SCL_PIN must be the SDA / SCL pins of one I2C block");
#define OLED_I2C I2C_INSTANCE((OLED_I2C_SDA_PIN % 4) / 2)

#define OLED_I2C_TIMEOUT_US 20000  // per transfer (a page takes ~3 ms)
#define OLED_RETRY_MS 2000         // after an I2C error: set the display up again this often
#define OLED_POWER_UP_US 100000    // looked for no earlier than this after boot

static bool present;  // found at boot
static bool ready;    // set up and working (false after an I2C error, until set up again)
static uint8_t oled_addr;
static uint32_t retry_time;

static uint8_t fb[OLED_PAGES][OLED_WIDTH];     // screen being drawn
static uint8_t drawn[OLED_PAGES][OLED_WIDTH];  // last status screen (before the pixel shift)
static uint8_t shown[OLED_PAGES][OLED_WIDTH];  // what the panel shows

// Burn-in protection
typedef enum { PANEL_BRIGHT, PANEL_DIM, PANEL_OFF } panel_mode_t;
static panel_mode_t panel_mode;  // what the panel is set to
static uint32_t activity_time;
static bool key_pressed;  // display_wake() was called
static int shift_step;
static int mode_x;        // left edge of the conversion mode text
static int mode_dir = 1;  // +1: moving right, -1: moving left

// Picture offsets visited in turn, one pixel at a time (dx: right, dy: down).
// The screen leaves room for them: text lines are at most 20 characters
// (119 pixels) and the bottom row is empty.
static const uint8_t shift_dx[] = {0, 1, 2, 3, 3, 2, 1, 0};
static const uint8_t shift_dy[] = {0, 0, 0, 0, 1, 1, 1, 1};
#define SHIFT_STEPS (int)sizeof(shift_dx)
#define SHIFT_DX_MAX 3  // largest shift_dx

static bool passkey_active;
static uint32_t passkey_value;
static connection_state_t passkey_state;  // the passkey is dropped when the state changes

// Details / typing graph
#define SLIDE_STEP 16  // pixels per frame when the details slide away / back
static int info_x;     // left edge of the details: 0 = shown, OLED_WIDTH = slid away
static bool all_well;  // keyboard and USB connected
static uint32_t all_well_since;

// Typing graph. The level rises with every keyboard report and falls to half
// every WAVE_HALF_LIFE_MS, like the needle of a level meter.
#define WAVE_COLS (OLED_WIDTH - SHIFT_DX_MAX)  // room for the pixel shift
#define WAVE_TOP_ROW 24                         // first row below the mode (page 3)
#define WAVE_BOTTOM_ROW 62                      // the last row stays empty for the pixel shift
#define WAVE_MAX_HEIGHT (WAVE_BOTTOM_ROW - WAVE_TOP_ROW + 1)
#define WAVE_GAIN 512           // level added per keyboard report (1/256 pixel)
#define WAVE_HALF_LIFE_MS 600
#define WAVE_MAX_EVENTS 8       // reports counted per step (a mouse sends far more than a keyboard)
static uint32_t wave_decay;     // level kept per step (1/256), from WAVE_HALF_LIFE_MS
static uint8_t wave[WAVE_COLS];  // column heights, the newest first
static uint32_t wave_level;      // 1/256 pixel
static uint32_t wave_events;     // keyboard reports since the last step

// Animations, each stepped this often (0 = off)
enum { ANIM_DRIFT, ANIM_SHIFT, ANIM_WAVE, ANIM_COUNT };
static const uint32_t anim_period[ANIM_COUNT] = {OLED_MODE_DRIFT_MS, OLED_SHIFT_MS, OLED_WAVE_STEP_MS};
static uint32_t anim_time[ANIM_COUNT];
static bool frame_sent = true;  // the panel shows the whole frame buffer

// BOOTSEL feedback
#define HOLD_BAR_DELAY_MS 500   // held this long: the long press bar appears (not on short presses)
#define HOLD_BAR_WIDTH 101
#define PAIRING_BANNER_MS 2000  // shown this long after the long press button is released
#define MODE_INVERT_MS 1000     // the mode band is inverted this long after a change
#define MODE_BANNER_MS 2000     // what the new mode is for, shown this long
typedef enum { OVERLAY_NONE, OVERLAY_HOLD, OVERLAY_PAIRING, OVERLAY_MODE } overlay_t;
static int last_mode = -1;  // conversion mode seen last (-1: none yet)
static bool mode_changed;   // mode_changed_time is valid
static uint32_t mode_changed_time;
static bool pairing_banner;  // pairing_time is valid
static uint32_t pairing_time;  // the long press was last seen held

// =============================================================================
// SSD1306 over I2C
// =============================================================================

static bool oled_write(const uint8_t* buf, size_t len) {
    return i2c_write_timeout_us(OLED_I2C, oled_addr, buf, len, false, OLED_I2C_TIMEOUT_US) == (int)len;
}

static bool oled_commands(const uint8_t* cmds, size_t len) {
    uint8_t buf[32];
    if (len >= sizeof(buf)) return false;
    buf[0] = 0x00;  // control byte: commands follow
    memcpy(buf + 1, cmds, len);
    return oled_write(buf, len + 1);
}

// Write one page (8 rows x 128 columns) of the panel RAM
static bool oled_write_page(int page, const uint8_t* data) {
    const uint8_t cmds[] = {
        0x21, 0, OLED_WIDTH - 1,              // column range
        0x22, (uint8_t)page, (uint8_t)page,  // page range
    };
    if (!oled_commands(cmds, sizeof(cmds))) return false;

    uint8_t buf[OLED_WIDTH + 1];
    buf[0] = 0x40;  // control byte: display data follows
    memcpy(buf + 1, data, OLED_WIDTH);
    return oled_write(buf, sizeof(buf));
}

// Configure the controller, clear its RAM and switch the display on (blank)
static bool oled_setup(void) {
    static const uint8_t setup_cmds[] = {
        0xAE,        // display off
        0xD5, 0x80,  // clock divide ratio / oscillator frequency
        0xA8, 0x3F,  // multiplex ratio: 64 rows
        0xD3, 0x00,  // display offset 0
        0x40,        // start line 0
        0x8D, 0x14,  // charge pump on (the module runs from 3.3 V)
        0x20, 0x00,  // horizontal addressing mode
#if OLED_ROTATE_180
        0xA0, 0xC0,  // no segment remap, COM scan up: picture turned by 180 degrees
#else
        0xA1, 0xC8,  // segment remap, COM scan down: upright on most modules
#endif
        0xDA, 0x12,  // COM pins: alternative configuration (128x64)
        0x81, OLED_CONTRAST,
        0xD9, 0xF1,  // pre-charge period
        0xDB, 0x30,  // VCOMH deselect level
        0x2E,        // scrolling off
        0xA4,        // show the RAM contents
        0xA6,        // not inverted
    };
    static const uint8_t blank[OLED_WIDTH] = {0};
    static const uint8_t display_on = 0xAF;

    if (!oled_commands(setup_cmds, sizeof(setup_cmds))) return false;
    for (int page = 0; page < OLED_PAGES; page++) {
        if (!oled_write_page(page, blank)) return false;
    }
    memset(shown, 0, sizeof(shown));
    if (!oled_commands(&display_on, 1)) return false;
    panel_mode = PANEL_BRIGHT;
    return true;
}

static bool oled_set_mode(panel_mode_t mode) {
    static const uint8_t bright[] = {0x81, OLED_CONTRAST, 0xAF};
    static const uint8_t dim[] = {0x81, OLED_CONTRAST_DIM, 0xAF};
    static const uint8_t off[] = {0xAE};
    bool ok = mode == PANEL_BRIGHT ? oled_commands(bright, sizeof(bright))
              : mode == PANEL_DIM  ? oled_commands(dim, sizeof(dim))
                                   : oled_commands(off, sizeof(off));
    if (ok) panel_mode = mode;
    return ok;
}

// First page from `page` on that the panel does not show as in the frame
// buffer (OLED_PAGES if none)
static int next_changed_page(int page) {
    while (page < OLED_PAGES && memcmp(fb[page], shown[page], OLED_WIDTH) == 0) page++;
    return page;
}

// Send page `page` of the frame buffer if the panel does not show it yet.
// Returns false on an I2C error.
static bool send_page(int page) {
    if (memcmp(fb[page], shown[page], OLED_WIDTH) == 0) return true;
    if (!oled_write_page(page, fb[page])) return false;
    memcpy(shown[page], fb[page], OLED_WIDTH);
    return true;
}

// =============================================================================
// Drawing (text only, on 8-pixel page rows)
// =============================================================================

#define CHAR_ADVANCE (FONT5X7_WIDTH + 1)  // one blank column between characters

// Each bit doubled: an 8-row font column scaled to 16 rows
static uint16_t double_bits(uint8_t b) {
    uint16_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & (1u << i)) r |= (uint16_t)(3u << (2 * i));
    }
    return r;
}

// Draw `s` from pixel column x on text row `page` (0-7), clipped at the edges.
// scale 1: 6x8 cells; scale 2: 12x16 cells covering rows page and page + 1.
static void draw_text(int page, int x, const char* s, int scale) {
    for (; *s; s++) {
        char c = *s;
        if (c < FONT5X7_FIRST || c > FONT5X7_LAST) c = '?';
        const uint8_t* glyph = font5x7[c - FONT5X7_FIRST];

        for (int col = 0; col < FONT5X7_WIDTH; col++) {
            uint16_t bits = scale == 2 ? double_bits(glyph[col]) : glyph[col];
            for (int rep = 0; rep < scale; rep++, x++) {
                if (x < 0 || x >= OLED_WIDTH) continue;
                fb[page][x] |= (uint8_t)bits;
                if (scale == 2 && page + 1 < OLED_PAGES) fb[page + 1][x] |= (uint8_t)(bits >> 8);
            }
        }
        x += scale;
    }
}

static int text_width(const char* s, int scale) {
    int len = (int)strlen(s);
    return len > 0 ? (len * CHAR_ADVANCE - 1) * scale : 0;
}

static int centered_x(const char* s, int scale) {
    return (OLED_WIDTH - text_width(s, scale)) / 2;
}

static void draw_text_centered(int page, const char* s, int scale) {
    draw_text(page, centered_x(s, scale), s, scale);
}

// Move the whole frame buffer dx pixels right and dy pixels down
static void shift_frame(int dx, int dy) {
    if (dy > 0) {
        for (int x = 0; x < OLED_WIDTH; x++) {
            uint64_t column = 0;  // bit 0 = top row
            for (int page = 0; page < OLED_PAGES; page++) column |= (uint64_t)fb[page][x] << (8 * page);
            column <<= dy;
            for (int page = 0; page < OLED_PAGES; page++) fb[page][x] = (uint8_t)(column >> (8 * page));
        }
    }
    if (dx > 0) {
        for (int page = 0; page < OLED_PAGES; page++) {
            memmove(&fb[page][dx], &fb[page][0], (size_t)(OLED_WIDTH - dx));
            memset(&fb[page][0], 0, (size_t)dx);
        }
    }
}

// =============================================================================
// Status screen (each line at most 20 characters, see shift_dx)
// =============================================================================

static const char* state_text(connection_state_t state) {
    switch (state) {
        case INIT:
            return "Starting Bluetooth";
        case RECONNECTING:
            return "Waiting for keyboard";
        case SCANNING_CLASSIC:
            return "Searching (Classic)";
        case CLASSIC_CONNECTING:
            return "Connecting (Classic)";
        case CLASSIC_CONNECTED:
            return "Connected (Classic)";
        case SCANNING_BLE:
            return "Searching (BLE)";
        case BLE_CONNECTING:
            return "Connecting (BLE)";
        case BLE_CONNECTED:
            return "Connected (BLE)";
        case BOTH_FAILED:
            return "No keyboard found";
        case DISCONNECTED:
            return "Disconnected";
    }
    return "";
}

static const char* state_hint(connection_state_t state) {
    switch (state) {
        case RECONNECTING:
            return "Press a key on it";
        case SCANNING_CLASSIC:
        case SCANNING_BLE:
            return "Put KB in pair mode";
        case CLASSIC_CONNECTING:
            return "If asked: 0000+Enter";
        case BOTH_FAILED:
            return "Retrying soon";
        default:
            return "";
    }
}

static const char* saved_text(void) {
    switch (bt_host_saved_keyboard()) {
        case BT_KEYBOARD_CLASSIC:
            return "Paired: Classic";
        case BT_KEYBOARD_BLE:
            return "Paired: BLE";
        default:
            return "Paired: none";
    }
}

static const char* usb_text(void) {
    if (!tud_mounted()) return "USB: not connected";
    if (tud_suspended()) return "USB: suspended";
    return "USB: connected";
}

// Rows 3-7: connection details, or the passkey, from pixel column x
static void draw_info(connection_state_t state, int x) {
    if (passkey_active) {
        char digits[12];
        snprintf(digits, sizeof(digits), "%06lu", (unsigned long)passkey_value);
        static const char line1[] = "Type on the keyboard";
        static const char line2[] = "then press Enter";
        draw_text(3, x + centered_x(line1, 1), line1, 1);
        draw_text(4, x + centered_x(digits, 2), digits, 2);
        draw_text(6, x + centered_x(line2, 1), line2, 1);
        return;
    }
    draw_text(3, x, state_text(state), 1);
    draw_text(4, x, state_hint(state), 1);
    draw_text(6, x, saved_text(), 1);
    draw_text(7, x, usb_text(), 1);
}

// Typing graph: add the newest column
static void wave_step(void) {
    uint32_t events = wave_events < WAVE_MAX_EVENTS ? wave_events : WAVE_MAX_EVENTS;
    wave_events = 0;
    wave_level = wave_level * wave_decay / 256 + events * WAVE_GAIN;
    if (wave_level > WAVE_MAX_HEIGHT * 256) wave_level = WAVE_MAX_HEIGHT * 256;
    memmove(&wave[1], &wave[0], WAVE_COLS - 1);
    wave[0] = (uint8_t)((wave_level + 128) / 256);
}

// Typing graph from pixel column x0: bars standing on WAVE_BOTTOM_ROW, a solid
// top pixel over a checkerboard fill (half the pixels lit: less burn-in)
static void draw_wave(int x0) {
    for (int i = 0; i < WAVE_COLS; i++) {
        int x = x0 + i;
        if (x < 0 || x >= OLED_WIDTH || wave[i] == 0) continue;
        int top_row = WAVE_BOTTOM_ROW + 1 - wave[i];
        uint64_t bar = ((1ull << wave[i]) - 1) << top_row;  // bit n = row n
        uint64_t fill = (x & 1) ? 0xAAAAAAAAAAAAAAAAull : 0x5555555555555555ull;
        uint64_t bits = (bar & fill) | (1ull << top_row);
        for (int page = WAVE_TOP_ROW / 8; page < OLED_PAGES; page++) fb[page][x] |= (uint8_t)(bits >> (8 * page));
    }
}

// BOOTSEL held: a bar filling up until the long press
static void draw_hold_bar(uint32_t held) {
    draw_text_centered(3, "Hold for pairing", 1);
    const int x0 = (OLED_WIDTH - HOLD_BAR_WIDTH) / 2;
    const int inner = HOLD_BAR_WIDTH - 4;  // inside the frame, one pixel gap
    int fill = (int)((uint64_t)held * inner / BOOTSEL_LONG_PRESS_MS);
    if (fill > inner) fill = inner;
    for (int i = 0; i < HOLD_BAR_WIDTH; i++) {
        uint8_t column = 0x81;                                  // frame: top and bottom row
        if (i == 0 || i == HOLD_BAR_WIDTH - 1) column = 0xFF;   // frame: ends
        if (i >= 2 && i < 2 + fill) column |= 0x3C;             // filled part
        fb[5][x0 + i] = column;
    }
    draw_text_centered(7, "Release: next mode", 1);
}

static void draw_pairing_banner(bool held) {
    draw_text_centered(3, "Keyboard forgotten", 1);
    draw_text_centered(5, held ? "Release the button" : "Pairing mode", 1);
}

// What the new conversion mode is for
static void draw_mode_banner(kc_mode_t mode) {
    static const char* const lines[KC_MODE_COUNT][2] = {
        [KC_MODE_NONE] = {"No conversion", "keys sent unchanged"},
        [KC_MODE_US2JIS] = {"US keyboard ->", "PC set to JIS"},
        [KC_MODE_JIS2US] = {"JIS keyboard ->", "PC set to US"},
    };
    if (mode >= KC_MODE_COUNT) return;
    draw_text_centered(3, "Mode changed", 1);
    draw_text_centered(5, lines[mode][0], 1);
    draw_text_centered(6, lines[mode][1], 1);
}

// Advance the animations that are due
static void animate(uint32_t now, bool hide_info) {
    bool due[ANIM_COUNT];
    for (int i = 0; i < ANIM_COUNT; i++) {
        due[i] = anim_period[i] > 0 && now - anim_time[i] >= anim_period[i];
        if (due[i]) anim_time[i] = now;
    }
    if (due[ANIM_DRIFT]) mode_x += mode_dir;
    if (due[ANIM_SHIFT]) shift_step = (shift_step + 1) % SHIFT_STEPS;
    if (due[ANIM_WAVE]) wave_step();

    int target = hide_info ? OLED_WIDTH : 0;
    if (info_x > target) info_x = info_x - SLIDE_STEP > target ? info_x - SLIDE_STEP : target;
    if (info_x < target) info_x = info_x + SLIDE_STEP < target ? info_x + SLIDE_STEP : target;
}

// =============================================================================
// Public functions
// =============================================================================

void display_init(void) {
    wave_decay = (uint32_t)(256.0f * powf(0.5f, (float)OLED_WAVE_STEP_MS / WAVE_HALF_LIFE_MS) + 0.5f);

    // Modules answer only some time after power-up (usually long past here)
    sleep_until(from_us_since_boot(OLED_POWER_UP_US));

    i2c_init(OLED_I2C, OLED_I2C_BAUD);
    gpio_set_function(OLED_I2C_SDA_PIN, GPIO_FUNC_I2C);
    gpio_set_function(OLED_I2C_SCL_PIN, GPIO_FUNC_I2C);
    // Modules usually have their own pull-up resistors; these help only without them
    gpio_pull_up(OLED_I2C_SDA_PIN);
    gpio_pull_up(OLED_I2C_SCL_PIN);

    static const uint8_t addresses[] = {0x3C, 0x3D};
    static const uint8_t nop = 0xE3;
    for (size_t i = 0; i < sizeof(addresses) && !present; i++) {
        oled_addr = addresses[i];
        present = oled_commands(&nop, 1);
    }
    if (!present) {
        // Back to the reset state of the pins (no function, pull-down)
        i2c_deinit(OLED_I2C);
        gpio_deinit(OLED_I2C_SDA_PIN);
        gpio_deinit(OLED_I2C_SCL_PIN);
        gpio_pull_down(OLED_I2C_SDA_PIN);
        gpio_pull_down(OLED_I2C_SCL_PIN);
        return;
    }

    ready = oled_setup();
    if (!ready) return;  // display_task() tries again

    // Start-up screen, shown until the main loop starts
    memset(fb, 0, sizeof(fb));
    draw_text_centered(2, "pico_bt_usjis", 1);
    draw_text_centered(4, "Starting...", 1);
    for (int page = 0; page < OLED_PAGES && ready; page++) ready = send_page(page);
}

void display_task(uint32_t now) {
    static bool reported = false;
    if (!reported) {  // display_init() runs before a serial terminal can be open
        reported = true;
        if (present) {
            printf("OLED: SSD1306 at 0x%02X\n", oled_addr);
        } else {
            printf("OLED: no display on GP%d/GP%d\n", OLED_I2C_SDA_PIN, OLED_I2C_SCL_PIN);
        }
    }
    if (!present) return;

    if (!ready) {
        if (now - retry_time < OLED_RETRY_MS) return;
        retry_time = now;
        if (!oled_setup()) return;
        printf("OLED: display set up again\n");
        ready = true;
    }

    connection_state_t state = app_get_state();
    if (passkey_active && state != passkey_state) passkey_active = false;
    kc_mode_t kc_mode = kc_get_mode();
    const char* mode_name = kc_mode_name(kc_mode);
    uint32_t held = app_bootsel_held_ms(now);

    // Activity: a key press, or a change in what the screen says. That is
    // drawn here without any animation, so that the animations do not count.
    memset(fb, 0, sizeof(fb));
    draw_text_centered(0, mode_name, 2);
    draw_info(state, 0);
    if (memcmp(fb, drawn, sizeof(fb)) != 0) {
        memcpy(drawn, fb, sizeof(fb));
        activity_time = now;
    }
    if (key_pressed || held > 0) {
        key_pressed = false;
        activity_time = now;
    }

    // BOOTSEL feedback
    if (last_mode >= 0 && (int)kc_mode != last_mode) {
        mode_changed = true;
        mode_changed_time = now;
    }
    last_mode = (int)kc_mode;
    if (mode_changed && now - mode_changed_time >= MODE_BANNER_MS) mode_changed = false;
    if (held >= BOOTSEL_LONG_PRESS_MS) {
        pairing_banner = true;
        pairing_time = now;
    }
    if (pairing_banner && now - pairing_time >= PAIRING_BANNER_MS) pairing_banner = false;
    overlay_t overlay = OVERLAY_NONE;
    if (pairing_banner) {
        overlay = OVERLAY_PAIRING;
    } else if (held >= HOLD_BAR_DELAY_MS) {
        overlay = OVERLAY_HOLD;
    } else if (mode_changed) {
        overlay = OVERLAY_MODE;
    }

    // Burn-in protection: dim / switch off when idle
    uint32_t idle = now - activity_time;
    panel_mode_t mode = PANEL_BRIGHT;
    if (OLED_OFF_MS > 0 && idle >= OLED_OFF_MS) {
        mode = PANEL_OFF;
    } else if (OLED_DIM_MS > 0 && idle >= OLED_DIM_MS) {
        mode = PANEL_DIM;
    }
    bool ok = mode == panel_mode || oled_set_mode(mode);

    // All well for a while: the details make room for the typing graph
    bool well = (state == CLASSIC_CONNECTED || state == BLE_CONNECTED) && tud_mounted() && !tud_suspended() &&
                !passkey_active;
    if (well && !all_well) all_well_since = now;
    all_well = well;
    bool hide_info = OLED_INFO_HIDE_MS > 0 && well && now - all_well_since >= OLED_INFO_HIDE_MS;

    // Animations move on only while the panel is on, and only once the last
    // frame has been sent completely (no frame is shown half old, half new)
    if (panel_mode != PANEL_OFF && frame_sent) animate(now, hide_info);

    // The conversion mode goes back and forth between the edges. Room is left
    // on the right for the pixel shift.
    int max_x = OLED_WIDTH - text_width(mode_name, 2) - SHIFT_DX_MAX;
    if (max_x < 0) max_x = 0;
    if (mode_x >= max_x) {
        mode_x = max_x;
        mode_dir = -1;
    } else if (mode_x <= 0) {
        mode_x = 0;
        mode_dir = 1;
    }

    // The frame: mode, then BOOTSEL feedback or details and typing graph side
    // by side, pixel shift
    memset(fb, 0, sizeof(fb));
    draw_text(0, OLED_MODE_DRIFT_MS > 0 ? mode_x : centered_x(mode_name, 2), mode_name, 2);
    switch (overlay) {
        case OVERLAY_HOLD:
            draw_hold_bar(held);
            break;
        case OVERLAY_PAIRING:
            draw_pairing_banner(held > 0);
            break;
        case OVERLAY_MODE:
            draw_mode_banner(kc_mode);
            break;
        case OVERLAY_NONE:
            if (info_x < OLED_WIDTH) draw_info(state, info_x);
            if (info_x > 0) draw_wave(info_x - OLED_WIDTH);
            break;
    }
    shift_frame(shift_dx[shift_step], shift_dy[shift_step]);
    if (mode_changed && now - mode_changed_time < MODE_INVERT_MS) {
        for (int x = 0; x < OLED_WIDTH; x++) {
            fb[0][x] ^= 0xFF;
            fb[1][x] ^= 0xFF;
        }
    }

    // Send at most one page per call
    int page = next_changed_page(0);
    if (ok && page < OLED_PAGES) ok = send_page(page);
    frame_sent = ok && next_changed_page(page) == OLED_PAGES;
    if (!ok) {
        printf("OLED: I2C error - retrying every %d s\n", OLED_RETRY_MS / 1000);
        ready = false;
        retry_time = now;
    }
}

void display_wake(void) {
    key_pressed = true;
    wave_events++;
}

void display_show_passkey(uint32_t passkey) {
    passkey_value = passkey;
    passkey_state = app_get_state();
    passkey_active = true;
}
