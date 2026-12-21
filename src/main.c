// SPDX-License-Identifier: MIT

// Unified Bluetooth HID bridge for Raspberry Pi Pico W (Pico SDK version)
//
// Bluetooth keyboard (BT Classic or BLE) -> layout conversion
// (none / US→JIS / JIS→US) -> USB HID
//
// Everything runs in one main loop (CYW43 "poll" architecture):
//   cyw43_arch_poll()  - BTstack / CYW43 events (calls into bt_host.c)
//   tud_task()         - TinyUSB device stack
//   usb_hid_task()     - sends queued keyboard / mouse reports
//   every 10 ms        - state timeouts, BOOTSEL, OLED
//   LED patterns

#include <stdio.h>

#include "app.h"
#include "bt_host.h"
#include "cdc_stdio.h"
#include "config.h"
#include "display.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"
#include "hardware/sync.h"
#include "key_convert.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "settings.h"
#include "tusb.h"
#include "usb_hid.h"

#define BLE_MAX_CONNECT_FAILURES 3

static connection_state_t connection_state = INIT;
static uint32_t state_start_time = 0;
static int ble_connect_failures = 0;

static uint32_t millis(void) {
    return to_ms_since_boot(get_absolute_time());
}

static const char* scan_mode_name(void) {
    switch (SCAN_MODE) {
        case SCAN_MODE_BT_CLASSIC:
            return "BT_Classic";
        case SCAN_MODE_BLE:
            return "BLE";
        default:
            return "Both";
    }
}

connection_state_t app_get_state(void) {
    return connection_state;
}

static void set_state(connection_state_t state) {
    connection_state = state;
    state_start_time = millis();
}

// =============================================================================
// LED (the Pico W LED is driven through the CYW43 chip, so writes are cached
// and only done from the main loop)
// =============================================================================

typedef struct {
    uint32_t timer;
    bool state;
    uint32_t pulse_end;  // end of the key activity pulse
    bool blinking;       // key activity pulse running
    int celebration_blinks;
    uint32_t celebration_timer;
} led_state_t;

static led_state_t led = {0, false, 0, false, 0, 0};
static bool led_wanted = false;
static bool led_actual = false;
static bool led_actual_valid = false;

static void led_write(bool on) {
    led_wanted = on;
}

static void led_flush(void) {
    if (led_actual_valid && led_actual == led_wanted) return;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led_wanted);
    led_actual = led_wanted;
    led_actual_valid = true;
}

/**
 * Initiates LED celebration blink pattern: count / 2 quick flashes
 * (e.g. 6 = 3 flashes for Classic; handled in handle_led_patterns()).
 */
static void celebration_blinks(int count) {
    led.celebration_blinks = count;
    led.celebration_timer = millis();
    led_write(true);
}

/**
 * Brief LED pulse to indicate keyboard activity (BLINK_MODE only): a flash
 * while the LED is off when connected, a brief off with LED_ON_WHEN_CONNECTED.
 * Also wakes the OLED.
 */
void led_activity(void) {
    display_wake();
    if (BLINK_MODE && led.celebration_blinks == 0 &&
        (connection_state == CLASSIC_CONNECTED || connection_state == BLE_CONNECTED)) {
        led_write(!LED_ON_WHEN_CONNECTED);
        led.blinking = true;
        led.pulse_end = millis() + LED_ACTIVITY_PULSE_MS;
    }
}

static void blink_every(uint32_t now, uint32_t period_ms) {
    if (now - led.timer >= period_ms) {
        led.state = !led.state;
        led_write(led.state);
        led.timer = now;
    }
}

/**
 * LED status patterns:
 *   celebration blinks on connection / BOOTSEL, brief pulse on activity,
 *   slow blink (scanning), fast blink (connecting), off (connected; on with
 *   LED_ON_WHEN_CONNECTED), very slow blink (failed/disconnected)
 */
static void handle_led_patterns(uint32_t now) {
    if (led.celebration_blinks > 0) {
        // Signed: celebration_blinks() may have read millis() after this loop's
        // `now` (BOOTSEL saves to flash first), which must not count as elapsed
        if ((int32_t)(now - led.celebration_timer) >= LED_CELEBRATION_BLINK_MS) {
            led.celebration_blinks--;
            // The last step is left to the state pattern below, so that no
            // short flash is shown when the LED is off in that state
            if (led.celebration_blinks > 0) led_write(led.celebration_blinks % 2 == 0);
            led.celebration_timer = now;
        }
        return;
    }

    // Key activity pulse: keep it until it ends, then the state pattern resumes
    if (led.blinking) {
        if ((int32_t)(now - led.pulse_end) < 0) return;
        led.blinking = false;
    }

    switch (connection_state) {
        case INIT:
        case SCANNING_CLASSIC:
        case SCANNING_BLE:
            blink_every(now, LED_SCAN_BLINK_MS);
            break;
        case RECONNECTING:
            led_write(now % LED_RECONNECT_PERIOD_MS < LED_RECONNECT_ON_MS);
            break;
        case CLASSIC_CONNECTING:
        case BLE_CONNECTING:
            blink_every(now, LED_CONNECT_BLINK_MS);
            break;
        case CLASSIC_CONNECTED:
        case BLE_CONNECTED:
            led_write(LED_ON_WHEN_CONNECTED);
            break;
        case BOTH_FAILED:
        case DISCONNECTED:
            blink_every(now, LED_FAILED_BLINK_MS);
            break;
    }
}

// =============================================================================
// Scan sequence
// =============================================================================

static void start_classic(void) {
    printf("\n=== BT CLASSIC SCAN ===\n");
    set_state(SCANNING_CLASSIC);
    bt_host_start_classic_scan();
}

static void start_ble(void) {
    set_state(SCANNING_BLE);
    bt_host_start_ble_scan();
    printf("(Put the BLE keyboard in pairing mode)\n");
}

static void fallback_to_ble(void) {
    printf("\n=== FALLING BACK TO BLE ===\n");
    ble_connect_failures = 0;
    start_ble();
}

// Pairing: look for a new keyboard
static void start_scan_sequence(void) {
    ble_connect_failures = 0;
    if (SCAN_MODE == SCAN_MODE_BLE) {
        start_ble();
    } else {
        start_classic();  // "BT_Classic" and "Both" start with Classic
    }
}

// Wait for the saved keyboard (page_keyboard: also try to connect to it, after boot)
static void start_reconnect(bool page_keyboard) {
    printf("\n=== WAITING FOR SAVED KEYBOARD ===\n");
    printf("(Hold BOOTSEL for %d s to pair a different keyboard)\n", BOOTSEL_LONG_PRESS_MS / 1000);
    set_state(RECONNECTING);
    bt_host_start_reconnect(page_keyboard);
}

static void enter_pairing_mode(void) {
    printf("\n=== PAIRING MODE ===\n");
    bt_host_forget_keyboard();
    if (!bt_host_ready()) {
        set_state(INIT);  // starts pairing as soon as Bluetooth is up (nothing is saved now)
        return;
    }
    printf("Put your Bluetooth keyboard in pairing mode now\n");
    start_scan_sequence();
}

// BLE gave up (scan timeout or too many failed connections)
static void ble_give_up(void) {
    bt_host_stop();
    if (SCAN_MODE == SCAN_MODE_BLE) {
        printf("BLE only mode, retrying...\n");
        ble_connect_failures = 0;
        start_ble();
    } else {
        printf("Restarting from Classic in %d s\n", RETRY_DELAY_MS / 1000);
        set_state(BOTH_FAILED);
    }
}

// Classic gave up (connection error or timeout)
static void classic_give_up(void) {
    if (SCAN_MODE == SCAN_MODE_BOTH) {
        printf("Trying BLE fallback...\n");
        fallback_to_ble();
    } else {
        printf("Retrying in %d s\n", RETRY_DELAY_MS / 1000);
        set_state(BOTH_FAILED);
    }
}

/**
 * Connection state timeouts and automatic fallback/retry logic.
 */
static void handle_state_timeouts(uint32_t now) {
    uint32_t elapsed = now - state_start_time;

    switch (connection_state) {
        case INIT:
            if (bt_host_ready()) {
                if (bt_host_saved_keyboard() != BT_KEYBOARD_NONE) {
                    start_reconnect(true);
                    break;
                }
                printf("No saved keyboard - put your Bluetooth keyboard in pairing mode now\n");
                switch (SCAN_MODE) {
                    case SCAN_MODE_BT_CLASSIC:
                        printf("BT Classic only mode\n");
                        break;
                    case SCAN_MODE_BLE:
                        printf("BLE only mode\n");
                        break;
                    default:
                        printf("Both protocols mode - trying Classic first\n");
                        break;
                }
                start_scan_sequence();
            }
            break;

        case SCANNING_CLASSIC:
            if (elapsed > CLASSIC_SCAN_TIMEOUT_MS) {
                if (SCAN_MODE == SCAN_MODE_BT_CLASSIC) {
                    printf("Classic scan timeout - BT Classic only mode, retrying...\n");
                    start_classic();
                } else {
                    printf("Classic scan timeout - falling back to BLE\n");
                    fallback_to_ble();
                }
            }
            break;

        case CLASSIC_CONNECTING:
            if (elapsed > CLASSIC_CONNECT_TIMEOUT_MS) {
                printf("Classic connection timeout\n");
                bt_host_stop();
                classic_give_up();
            }
            break;

        case SCANNING_BLE:
            if (elapsed > BLE_SCAN_TIMEOUT_MS) {
                printf("BLE scan timeout\n");
                ble_give_up();
            }
            break;

        case BLE_CONNECTING:
            if (elapsed > BLE_CONNECT_TIMEOUT_MS) {
                printf("BLE connection timeout\n");
                ble_give_up();
            }
            break;

        case DISCONNECTED:
            if (bt_host_saved_keyboard() != BT_KEYBOARD_NONE) {
                if (elapsed > RECONNECT_DELAY_MS) start_reconnect(false);
            } else if (elapsed > RETRY_DELAY_MS) {
                // the keyboard could not be saved: look for one again
                printf("Retrying scan sequence...\n");
                start_scan_sequence();
            }
            break;

        case BOTH_FAILED:
            if (elapsed > RETRY_DELAY_MS) {
                printf("Retrying scan sequence...\n");
                start_scan_sequence();
            }
            break;

        case RECONNECTING:  // waits until the keyboard is back (retries are done in bt_host.c)
        case CLASSIC_CONNECTED:
        case BLE_CONNECTED:
            break;
    }
}

// =============================================================================
// Callbacks from bt_host.c
// =============================================================================

void app_on_classic_keyboard_found(void) {
    set_state(CLASSIC_CONNECTING);
}

void app_on_classic_connected(void) {
    set_state(CLASSIC_CONNECTED);
    celebration_blinks(6);  // 3 blinks for Classic
}

void app_on_classic_connection_failed(uint8_t status) {
    (void)status;
    if (connection_state == CLASSIC_CONNECTING) classic_give_up();
}

void app_on_ble_keyboard_found(void) {
    set_state(BLE_CONNECTING);
}

void app_on_ble_connected(void) {
    printf("\n=== BLE DEVICE CONNECTED ===\n");
    printf("Ready to forward BLE input to USB.\n");
    printf("========================\n");
    ble_connect_failures = 0;
    set_state(BLE_CONNECTED);
    celebration_blinks(8);  // 4 blinks for BLE
}

void app_on_ble_connection_failed(void) {
    if (connection_state != BLE_CONNECTING) return;
    if (++ble_connect_failures >= BLE_MAX_CONNECT_FAILURES) {
        printf("BLE connection failed %d times\n", ble_connect_failures);
        ble_give_up();
    } else {
        start_ble();
    }
}

void app_on_disconnected(void) {
    if (bt_host_saved_keyboard() != BT_KEYBOARD_NONE) {
        printf("Disconnected - waiting for the keyboard to reconnect\n");
    } else {
        printf("Disconnected - rescanning in %d s (put the keyboard in pairing mode)\n", RETRY_DELAY_MS / 1000);
    }
    set_state(DISCONNECTED);
}

// =============================================================================
// BOOTSEL button
// =============================================================================

// Reads the BOOTSEL button (pico-examples/picoboard/button). Runs from RAM
// because flash is briefly unavailable while the QSPI CS pin is sampled.
static bool __no_inline_not_in_flash_func(get_bootsel_button)(void) {
    const uint CS_PIN_INDEX = 1;

    uint32_t flags = save_and_disable_interrupts();

    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl, GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);

    for (volatile int i = 0; i < 1000; ++i);

#if PICO_RP2040
#define CS_BIT (1u << 1)
#else
#define CS_BIT SIO_GPIO_HI_IN_QSPI_CSN_BITS
#endif
    bool button_state = !(sio_hw->gpio_hi_in & CS_BIT);

    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl, GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);

    restore_interrupts(flags);
    return button_state;
}

// Debounced BOOTSEL state: changes only after the raw reading has stayed the
// same for BOOTSEL_DEBOUNCE_MS.
static bool bootsel_debounced(uint32_t now) {
    static bool stable = false;
    static bool last_raw = false;
    static uint32_t raw_since = 0;

    bool raw = get_bootsel_button();
    if (raw != last_raw) {
        last_raw = raw;
        raw_since = now;
    } else if (raw != stable && now - raw_since >= BOOTSEL_DEBOUNCE_MS) {
        stable = raw;
    }
    return stable;
}

static bool bootsel_pressed = false;  // debounced
static uint32_t bootsel_press_start = 0;

uint32_t app_bootsel_held_ms(uint32_t now) {
    return bootsel_pressed ? now - bootsel_press_start : 0;
}

/**
 * BOOTSEL
 *   short press + release: next conversion mode (None -> US2JIS -> JIS2US -> None),
 *                          saved in flash; the LED blinks 1 / 2 / 3 times
 *   hold BOOTSEL_LONG_PRESS_MS: forget the saved keyboard and start pairing
 */
static void handle_bootsel_button(uint32_t now) {
    static bool long_press_handled = false;

    if (bootsel_debounced(now)) {
        if (!bootsel_pressed) {
            bootsel_pressed = true;
            long_press_handled = false;
            bootsel_press_start = now;
        } else if (!long_press_handled && now - bootsel_press_start >= BOOTSEL_LONG_PRESS_MS) {
            long_press_handled = true;
            printf("\nBOOTSEL held - forgetting the keyboard\n");
            enter_pairing_mode();
            celebration_blinks(10);  // 5 quick blinks: pairing mode, release the button
        }
        return;
    }
    if (!bootsel_pressed) return;
    bootsel_pressed = false;
    if (long_press_handled) return;

    kc_mode_t mode = (kc_mode_t)((kc_get_mode() + 1) % KC_MODE_COUNT);
    kc_set_mode(mode);  // releases all keys first
    settings_save_convert_mode(mode);
    printf("\nBOOTSEL pressed - conversion mode: %s\n", kc_mode_name(mode));
    celebration_blinks(2 * ((int)mode + 1));  // 1 / 2 / 3 blinks: None / US2JIS / JIS2US
}

// =============================================================================
// main
// =============================================================================

int main(void) {
    stdio_init_all();  // UART0 log
    usb_hid_init();    // USB CDC + HID
    cdc_stdio_init();  // printf -> USB CDC

    if (cyw43_arch_init()) {
        printf("CYW43 init failed\n");
        while (true) tud_task();
    }
    display_init();  // OLED (optional)
    led_write(false);
    led_flush();

    // Give the user time to open a serial monitor
    uint32_t boot = millis();
    while (millis() - boot < STARTUP_DELAY_MS) {
        tud_task();
        cyw43_arch_poll();
    }

    printf("=== UNIFIED BLUETOOTH HID BRIDGE (Pico SDK) ===\n");
    printf("Scan mode: %s\n", scan_mode_name());
    kc_set_mode(settings_load_convert_mode());  // flash storage is ready after cyw43_arch_init()
    printf("Conversion mode: %s (press BOOTSEL to change)\n", kc_mode_name(kc_get_mode()));

    // Start with LED on to show we're alive
    led.timer = millis();
    led.state = true;
    led_write(true);

    printf("Starting Bluetooth stack initialization...\n");
    bt_host_init();
    set_state(INIT);

    uint32_t last_tick = millis();
    while (true) {
        cyw43_arch_poll();
        tud_task();
        usb_hid_task();

        uint32_t now = millis();
        if (now - last_tick >= 10) {
            last_tick = now;
            handle_state_timeouts(now);
            handle_bootsel_button(now);
            display_task(now);
        }
        handle_led_patterns(now);
        led_flush();
    }
}
