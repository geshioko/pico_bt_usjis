// SPDX-License-Identifier: MIT

// stdio driver that sends printf() output to our own USB CDC interface.
// (pico_stdio_usb cannot be used because this firmware provides its own
//  composite CDC+HID descriptors.)
//
// Must not be called from inside TinyUSB callbacks (it may run tud_task()).

#include "cdc_stdio.h"

#include "pico/stdio/driver.h"
#include "pico/time.h"
#include "tusb.h"

#define CDC_WRITE_TIMEOUT_US 20000

static void cdc_out_chars(const char* buf, int len) {
    if (!tud_cdc_connected()) return;  // no terminal open: drop

    uint64_t deadline = time_us_64() + CDC_WRITE_TIMEOUT_US;
    int sent = 0;
    while (sent < len) {
        uint32_t n = tud_cdc_write(buf + sent, (uint32_t)(len - sent));
        sent += (int)n;
        if (sent < len) {
            if (time_us_64() > deadline) break;  // terminal stalled: drop the rest
            tud_cdc_write_flush();
            tud_task();
        }
    }
    tud_cdc_write_flush();
}

static void cdc_out_flush(void) {
    tud_cdc_write_flush();
}

static int cdc_in_chars(char* buf, int len) {
    if (!tud_cdc_available()) return PICO_ERROR_NO_DATA;
    return (int)tud_cdc_read(buf, (uint32_t)len);
}

static stdio_driver_t cdc_stdio_driver = {
    .out_chars = cdc_out_chars,
    .out_flush = cdc_out_flush,
    .in_chars = cdc_in_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = PICO_STDIO_DEFAULT_CRLF,
#endif
};

void cdc_stdio_init(void) {
    stdio_set_driver_enabled(&cdc_stdio_driver, true);
}
