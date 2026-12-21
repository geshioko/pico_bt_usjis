// SPDX-License-Identifier: MIT

#include "settings.h"

#include <stdbool.h>
#include <stdio.h>

#include "btstack_tlv.h"
#include "config.h"

#define CONVERT_MODE_TAG 0x55324A4Du  // 'U2JM'
#define CONVERT_MODE_VERSION 1

typedef struct {
    uint8_t version;
    uint8_t mode;  // kc_mode_t
} saved_convert_mode_t;

static const btstack_tlv_t* tlv_get(void** context) {
    const btstack_tlv_t* tlv = NULL;
    btstack_tlv_get_instance(&tlv, context);
    return tlv;
}

// Reads the saved mode; false if there is none (or it is not valid)
static bool read_convert_mode(kc_mode_t* mode) {
    void* ctx;
    const btstack_tlv_t* tlv = tlv_get(&ctx);
    if (!tlv) return false;

    saved_convert_mode_t rec;
    if (tlv->get_tag(ctx, CONVERT_MODE_TAG, (uint8_t*)&rec, sizeof(rec)) != (int)sizeof(rec)) return false;
    if (rec.version != CONVERT_MODE_VERSION || rec.mode >= KC_MODE_COUNT) return false;
    *mode = (kc_mode_t)rec.mode;
    return true;
}

kc_mode_t settings_load_convert_mode(void) {
    kc_mode_t mode;
    return read_convert_mode(&mode) ? mode : DEFAULT_CONVERT_MODE;
}

void settings_save_convert_mode(kc_mode_t mode) {
    kc_mode_t saved;
    if (read_convert_mode(&saved) && saved == mode) return;

    void* ctx;
    const btstack_tlv_t* tlv = tlv_get(&ctx);
    saved_convert_mode_t rec = {CONVERT_MODE_VERSION, (uint8_t)mode};
    if (!tlv || tlv->store_tag(ctx, CONVERT_MODE_TAG, (const uint8_t*)&rec, sizeof(rec)) != 0) {
        printf("Could not save the conversion mode\n");
    }
}
