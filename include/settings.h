// SPDX-License-Identifier: MIT

#pragma once

#include "key_convert.h"

// Settings kept in flash (BTstack TLV storage, next to the pairing
// information). Usable once cyw43_arch_init() has run. Forgetting the
// keyboard (BOOTSEL hold) does not delete them.

// Conversion mode saved last; DEFAULT_CONVERT_MODE if none is saved
kc_mode_t settings_load_convert_mode(void);

// Save the conversion mode (flash is only written if it changed)
void settings_save_convert_mode(kc_mode_t mode);
