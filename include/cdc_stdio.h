// SPDX-License-Identifier: MIT

#pragma once

// Route printf() to the USB CDC interface (call after usb_hid_init()).
void cdc_stdio_init(void);
