// SPDX-License-Identifier: MIT

#include "bt_host.h"

#include <stdio.h>
#include <string.h>

#include "app.h"
#include "btstack.h"
#include "btstack_tlv.h"
#include "config.h"
#include "display.h"
#include "key_convert.h"
#include "usb_hid.h"

#define LOCAL_NAME "Pico USJIS 00:00:00:00:00:00"  // zeros are replaced by the BD_ADDR
#define BLE_GAP_DEVICE_NAME "Pico USJIS"
#define HID_L2CAP_MTU 48

static btstack_packet_callback_registration_t hci_event_callback_registration;
static btstack_packet_callback_registration_t sm_event_callback_registration;
static bool hci_working = false;

// Guard / retry timer of the reconnection (only one transport reconnects at a time)
static btstack_timer_source_t reconnect_timer;

// =============================================================================
// Saved keyboard (flash, BTstack TLV)
// =============================================================================

#define SAVED_KEYBOARD_TAG 0x55324A4Bu  // 'U2JK'
#define SAVED_KEYBOARD_VERSION 1

typedef struct {
    uint8_t version;
    uint8_t kind;       // bt_keyboard_kind_t
    uint8_t addr_type;  // BLE: identity address type
    uint8_t db_index;   // BLE: index in the LE device DB (LTK, IRK)
    bd_addr_t addr;     // Classic: BD_ADDR, BLE: identity address
} saved_keyboard_t;

static saved_keyboard_t saved;  // kind == BT_KEYBOARD_NONE when there is no saved keyboard
static bool saved_has_irk = false;

static const btstack_tlv_t* tlv_get(void** context) {
    const btstack_tlv_t* tlv = NULL;
    btstack_tlv_get_instance(&tlv, context);
    return tlv;
}

static void saved_load(void) {
    memset(&saved, 0, sizeof(saved));
    saved_has_irk = false;

    void* ctx;
    const btstack_tlv_t* tlv = tlv_get(&ctx);
    if (!tlv) return;

    saved_keyboard_t rec;
    if (tlv->get_tag(ctx, SAVED_KEYBOARD_TAG, (uint8_t*)&rec, sizeof(rec)) != (int)sizeof(rec)) return;
    if (rec.version != SAVED_KEYBOARD_VERSION) return;

    if (rec.kind == BT_KEYBOARD_BLE) {
        // Without the bonding information (LTK) the keyboard cannot be reconnected
        int addr_type = BD_ADDR_TYPE_UNKNOWN;
        bd_addr_t addr;
        sm_key_t irk;
        if (rec.db_index < le_device_db_max_count()) le_device_db_info(rec.db_index, &addr_type, addr, irk);
        if (addr_type != rec.addr_type || bd_addr_cmp(addr, rec.addr) != 0) {
            printf("Saved BLE keyboard has no bonding information - ignoring it\n");
            return;
        }
        for (int i = 0; i < 16; i++) {
            if (irk[i]) saved_has_irk = true;
        }
    } else if (rec.kind != BT_KEYBOARD_CLASSIC) {
        return;
    }
    saved = rec;
}

// Remember the connected keyboard (flash is only written if something changed)
static void saved_update(const saved_keyboard_t* rec) {
    if (memcmp(&saved, rec, sizeof(saved)) == 0) return;
    saved = *rec;

    void* ctx;
    const btstack_tlv_t* tlv = tlv_get(&ctx);
    if (tlv && tlv->store_tag(ctx, SAVED_KEYBOARD_TAG, (const uint8_t*)&saved, sizeof(saved)) == 0) {
        printf("Keyboard %s saved - it will be reconnected automatically\n", bd_addr_to_str(saved.addr));
    } else {
        printf("Could not save the keyboard\n");
    }
}

static void saved_clear(void) {
    memset(&saved, 0, sizeof(saved));
    saved_has_irk = false;
    void* ctx;
    const btstack_tlv_t* tlv = tlv_get(&ctx);
    if (tlv) tlv->delete_tag(ctx, SAVED_KEYBOARD_TAG);
}

static void delete_all_pairings(void) {
    gap_delete_all_link_keys();
    for (int i = 0; i < le_device_db_max_count(); i++) {
        int addr_type;
        bd_addr_t addr;
        le_device_db_info(i, &addr_type, addr, NULL);
        if (addr_type != BD_ADDR_TYPE_UNKNOWN) gap_delete_bonding((bd_addr_type_t)addr_type, addr);
    }
}

bt_keyboard_kind_t bt_host_saved_keyboard(void) {
    return (bt_keyboard_kind_t)saved.kind;
}

// =============================================================================
// BT Classic state
// =============================================================================

typedef enum {
    CL_IDLE,
    CL_SCANNING,      // pairing: inquiry
    CL_LISTENING,     // reconnect: waiting for the keyboard (page scan on)
    CL_W4_CONTROL,    // HID Control channel being opened (outgoing and/or incoming)
    CL_W4_INTERRUPT,  // Control open, HID Interrupt channel being opened
    CL_CONNECTED
} classic_phase_t;

typedef struct {
    bd_addr_t addr;
    uint32_t cod;
    int8_t rssi;
    char name[33];
} classic_device_t;

#define MAX_CLASSIC_DEVICES 16

static classic_phase_t classic_phase = CL_IDLE;
static bool classic_reconnect = false;  // reconnect mode (accept the saved keyboard only)
static int classic_page_attempts_left = 0;
static classic_device_t classic_devices[MAX_CLASSIC_DEVICES];
static int classic_device_count = 0;
static bd_addr_t classic_keyboard_addr;
static uint16_t classic_control_out_cid = 0;  // pending outgoing Control channel
static uint16_t classic_control_in_cid = 0;   // pending incoming Control channel
static uint16_t classic_interrupt_pending_cid = 0;
static uint16_t classic_control_cid = 0;  // open channels
static uint16_t classic_interrupt_cid = 0;

// =============================================================================
// BLE state
// =============================================================================

typedef enum {
    LE_IDLE,
    LE_SCANNING,  // pairing: scan for any HID device
    LE_WAITING,   // reconnect: scan for the saved keyboard
    LE_W4_CONNECTION,
    LE_W4_PAIRING,
    LE_W4_HIDS,
    LE_CONNECTED
} ble_phase_t;

static ble_phase_t ble_phase = LE_IDLE;
static bool ble_reconnect = false;  // reconnect mode (connect to the saved keyboard only)
static hci_con_handle_t le_handle = HCI_CON_HANDLE_INVALID;
static uint16_t hids_cid = 0;
static uint8_t hid_descriptor_storage[500];

// Resolvable private addresses that did not resolve to the saved keyboard
#define RPA_MISS_CACHE_SIZE 8
static bd_addr_t rpa_miss_cache[RPA_MISS_CACHE_SIZE];
static int rpa_miss_count = 0;
static int rpa_miss_next = 0;

static void l2cap_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size);
static void gatt_client_event_handler(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size);
static void ble_wait_for_keyboard(void);

static void reconnect_timer_start(uint32_t ms) {
    btstack_run_loop_remove_timer(&reconnect_timer);
    btstack_run_loop_set_timer(&reconnect_timer, ms);
    btstack_run_loop_add_timer(&reconnect_timer);
}

static void reconnect_timer_stop(void) {
    btstack_run_loop_remove_timer(&reconnect_timer);
}

// =============================================================================
// BT Classic
// =============================================================================

static void classic_add_inquiry_result(const uint8_t* packet) {
    bd_addr_t addr;
    gap_event_inquiry_result_get_bd_addr(packet, addr);

    // Sometimes we get multiple reports for the same address: update the entry
    classic_device_t* dev = NULL;
    for (int i = 0; i < classic_device_count; i++) {
        if (bd_addr_cmp(classic_devices[i].addr, addr) == 0) {
            dev = &classic_devices[i];
            break;
        }
    }
    if (!dev) {
        if (classic_device_count >= MAX_CLASSIC_DEVICES) return;
        dev = &classic_devices[classic_device_count++];
        memset(dev, 0, sizeof(*dev));
        bd_addr_copy(dev->addr, addr);
    }

    dev->cod = gap_event_inquiry_result_get_class_of_device(packet);
    dev->rssi = gap_event_inquiry_result_get_rssi_available(packet) ? (int8_t)gap_event_inquiry_result_get_rssi(packet)
                                                                    : -128;
    if (gap_event_inquiry_result_get_name_available(packet)) {
        int len = gap_event_inquiry_result_get_name_len(packet);
        if (len > (int)sizeof(dev->name) - 1) len = sizeof(dev->name) - 1;
        memcpy(dev->name, gap_event_inquiry_result_get_name(packet), (size_t)len);
        dev->name[len] = 0;
    }
}

static void classic_print_status(uint8_t status) {
    switch (status) {
        case ERROR_CODE_PAGE_TIMEOUT:
            printf("Page timeout\n");
            break;
        case ERROR_CODE_AUTHENTICATION_FAILURE:
            printf("Authentication failure\n");
            break;
        case ERROR_CODE_CONNECTION_TIMEOUT:
            printf("Connection timeout\n");
            break;
        default:
            printf("Error code 0x%02x\n", status);
            break;
    }
}

// Reconnect mode: wait for the keyboard again (and page it later if attempts are left)
static void classic_back_to_listening(void) {
    classic_phase = CL_LISTENING;
    classic_control_cid = 0;
    classic_interrupt_cid = 0;
    classic_interrupt_pending_cid = 0;
    if (classic_page_attempts_left > 0) {
        reconnect_timer_start(CLASSIC_RECONNECT_PAGE_INTERVAL_MS);
    } else {
        reconnect_timer_stop();
    }
}

// A connection attempt failed (the caller has closed what was open)
static void classic_attempt_failed(uint8_t status) {
    if (classic_reconnect) {
        printf("Classic reconnection attempt failed - ");
        classic_print_status(status);
        classic_back_to_listening();
        return;
    }
    classic_phase = CL_IDLE;
    printf("Classic connection failed with status 0x%02x - ", status);
    classic_print_status(status);
    app_on_classic_connection_failed(status);
}

// Opens the HID Control channel to classic_keyboard_addr; the Interrupt
// channel is created once the Control channel is open.
static uint8_t classic_open_control(void) {
    classic_phase = CL_W4_CONTROL;
    classic_control_cid = 0;
    classic_interrupt_cid = 0;
    classic_interrupt_pending_cid = 0;
    printf("Creating L2CAP Control channel...\n");
    return l2cap_create_channel(&l2cap_packet_handler, classic_keyboard_addr, BLUETOOTH_PSM_HID_CONTROL, HID_L2CAP_MTU,
                                &classic_control_out_cid);
}

static void classic_start_connection(void) {
    printf("=== STARTING CLASSIC HID CONNECTION ===\n");
    app_on_classic_keyboard_found();
    uint8_t status = classic_open_control();
    if (status != ERROR_CODE_SUCCESS) classic_attempt_failed(status);
}

// Reconnect mode: page the saved keyboard (for keyboards that wait for the host)
static void classic_page_keyboard(void) {
    classic_page_attempts_left--;
    printf("Paging saved keyboard %s...\n", bd_addr_to_str(classic_keyboard_addr));
    uint8_t status = classic_open_control();
    if (status != ERROR_CODE_SUCCESS) {
        classic_control_out_cid = 0;
        classic_attempt_failed(status);
    }
}

/**
 * Inquiry finished: list the devices and connect to the first HID keyboard
 * (major class 5 = Peripheral, minor class with the keyboard bit 0x10).
 */
static void classic_scan_complete(void) {
    classic_phase = CL_IDLE;
    printf("Classic scan completed. Found %d devices:\n", classic_device_count);

    if (classic_device_count == 0) {
        printf("No Classic devices found. Will retry after timeout.\n");
        return;
    }

    printf("Address           | RSSI | Class    | Name\n");
    printf("------------------|------|----------|------------------\n");

    for (int i = 0; i < classic_device_count; i++) {
        classic_device_t* dev = &classic_devices[i];
        uint8_t major_class = (dev->cod >> 8) & 0x1F;
        uint8_t minor_class = (dev->cod >> 2) & 0x3F;

        printf("%s | %4d | %08lx | %s", bd_addr_to_str(dev->addr), dev->rssi, (unsigned long)dev->cod, dev->name);

        if (major_class == 5 && (minor_class & 0x10)) {  // HID Keyboard
            printf(" [HID KEYBOARD] *** CONNECTING ***\n");
            printf("Found Classic HID keyboard: %s\n", dev->name);
            printf("Address: %s\n", bd_addr_to_str(dev->addr));
            bd_addr_copy(classic_keyboard_addr, dev->addr);
            classic_start_connection();
            return;  // we found our keyboard
        }

        switch (major_class) {
            case 1:
                printf(" [Computer]\n");
                break;
            case 2:
                printf(" [Phone]\n");
                break;
            case 3:
                printf(" [Network]\n");
                break;
            case 4:
                printf(" [Audio/Video]\n");
                break;
            case 5:
                printf(" [HID Device]\n");
                break;
            default:
                printf(" [Class:%d]\n", major_class);
                break;
        }
    }
    printf("No HID keyboards found in Classic scan.\n");
}

/**
 * Processes a Classic HID input report:
 *   byte 0: 0xA1 (DATA | Input), byte 1: report ID,
 *   byte 2: modifier flags, byte 3: reserved, bytes 4-9: key codes
 */
static void classic_process_report(const uint8_t* report, uint16_t length) {
    if (DEBUG_MODE) {
        printf("Classic HID Input Data (%d bytes): ", length);
        for (int i = 0; i < length; i++) printf("%02X ", report[i]);
        printf("\n");
    }
    // Only keyboard input reports (report ID 1, the Bluetooth HID boot keyboard ID).
    // Other reports (consumer keys, battery, vendor data) would otherwise be
    // misread as key codes.
    if (length < 10 || report[0] != 0xA1 || report[1] != 0x01) {
        DBG("Ignoring Classic HID report (len %d, id 0x%02X)\n", length, length > 1 ? report[1] : 0);
        return;
    }
    kc_process_report(report[2], &report[4], 6);
    led_activity();
}

static void classic_connected(void) {
    classic_phase = CL_CONNECTED;
    reconnect_timer_stop();
    printf("Classic HID Interrupt channel established\n");
    printf("*** CLASSIC HID CONNECTION COMPLETE ***\n");

    saved_keyboard_t rec = {SAVED_KEYBOARD_VERSION, BT_KEYBOARD_CLASSIC, BD_ADDR_TYPE_ACL, 0, {0}};
    bd_addr_copy(rec.addr, classic_keyboard_addr);
    saved_update(&rec);

    kc_reset();
    app_on_classic_connected();
}

// Reconnect mode: the saved keyboard opens the HID channels itself
static void classic_handle_incoming(const uint8_t* packet) {
    uint16_t cid = l2cap_event_incoming_connection_get_local_cid(packet);
    uint16_t psm = l2cap_event_incoming_connection_get_psm(packet);
    bd_addr_t addr;
    l2cap_event_incoming_connection_get_address(packet, addr);

    bool accept = classic_reconnect && saved.kind == BT_KEYBOARD_CLASSIC && bd_addr_cmp(addr, saved.addr) == 0;
    if (accept && psm == BLUETOOTH_PSM_HID_CONTROL) {
        accept = (classic_phase == CL_LISTENING || classic_phase == CL_W4_CONTROL) && classic_control_in_cid == 0;
        if (accept) {
            classic_control_in_cid = cid;
            classic_phase = CL_W4_CONTROL;
            reconnect_timer_stop();
        }
    } else if (accept && psm == BLUETOOTH_PSM_HID_INTERRUPT) {
        accept = classic_phase == CL_W4_INTERRUPT && classic_interrupt_pending_cid == 0;
        if (accept) classic_interrupt_pending_cid = cid;
    } else {
        accept = false;
    }

    if (accept) {
        printf("Saved keyboard %s is reconnecting (PSM 0x%04x)\n", bd_addr_to_str(addr), psm);
        l2cap_accept_connection(cid);
    } else {
        DBG("Declining L2CAP connection from %s (PSM 0x%04x)\n", bd_addr_to_str(addr), psm);
        l2cap_decline_connection(cid);
    }
}

static void classic_handle_channel_opened(const uint8_t* packet) {
    uint16_t cid = l2cap_event_channel_opened_get_local_cid(packet);
    uint16_t psm = l2cap_event_channel_opened_get_psm(packet);
    uint8_t status = l2cap_event_channel_opened_get_status(packet);
    bool incoming = l2cap_event_channel_opened_get_incoming(packet) != 0;

    bool was_control_attempt = cid != 0 && (cid == classic_control_out_cid || cid == classic_control_in_cid);
    bool was_interrupt_attempt = cid != 0 && cid == classic_interrupt_pending_cid;
    if (cid == classic_control_out_cid) classic_control_out_cid = 0;
    if (cid == classic_control_in_cid) classic_control_in_cid = 0;
    if (was_interrupt_attempt) classic_interrupt_pending_cid = 0;

    if (status) {
        // A channel that failed to open is already freed by BTstack
        if (classic_phase == CL_W4_CONTROL && was_control_attempt) {
            if (classic_control_out_cid || classic_control_in_cid) return;  // the other attempt is still running
            printf("Classic L2CAP connection failed, status 0x%02x\n", status);
            classic_attempt_failed(status);
        } else if (classic_phase == CL_W4_INTERRUPT && was_interrupt_attempt) {
            printf("Classic L2CAP connection failed, status 0x%02x\n", status);
            if (classic_control_cid) l2cap_disconnect(classic_control_cid);  // close the open Control channel
            classic_attempt_failed(status);
        }
        // otherwise: attempt was already abandoned (bt_host_stop() or a parallel attempt won)
        return;
    }

    printf("Classic L2CAP channel opened: CID=0x%04x, PSM=0x%04x%s\n", cid, psm, incoming ? " (incoming)" : "");

    if (psm == BLUETOOTH_PSM_HID_CONTROL && classic_phase == CL_W4_CONTROL && was_control_attempt) {
        classic_control_cid = cid;
        classic_phase = CL_W4_INTERRUPT;
        printf("Classic HID Control channel established\n");
        if (classic_reconnect) reconnect_timer_start(CLASSIC_RECONNECT_SETUP_TIMEOUT_MS);

        if (incoming) {
            printf("Waiting for the keyboard to open the Interrupt channel...\n");
            return;
        }
        printf("Creating L2CAP Interrupt channel...\n");
        status = l2cap_create_channel(&l2cap_packet_handler, classic_keyboard_addr, BLUETOOTH_PSM_HID_INTERRUPT,
                                      HID_L2CAP_MTU, &classic_interrupt_pending_cid);
        if (status != ERROR_CODE_SUCCESS) {
            classic_interrupt_pending_cid = 0;
            l2cap_disconnect(classic_control_cid);
            classic_attempt_failed(status);
        }
    } else if (psm == BLUETOOTH_PSM_HID_INTERRUPT && classic_phase == CL_W4_INTERRUPT && was_interrupt_attempt) {
        classic_interrupt_cid = cid;
        classic_connected();
    } else {
        // Channel we no longer want (after bt_host_stop(), or a parallel attempt won)
        l2cap_disconnect(cid);
    }
}

static void classic_handle_channel_closed(const uint8_t* packet) {
    uint16_t cid = l2cap_event_channel_closed_get_local_cid(packet);
    printf("Classic L2CAP channel closed: CID=0x%04x\n", cid);

    bool was_control = cid != 0 && cid == classic_control_cid;
    if (was_control) classic_control_cid = 0;
    if (cid != 0 && cid == classic_interrupt_cid) classic_interrupt_cid = 0;

    if (classic_phase == CL_CONNECTED) {
        // One channel gone means the HID link is unusable; close the other one too
        if (classic_control_cid) l2cap_disconnect(classic_control_cid);
        if (classic_interrupt_cid) l2cap_disconnect(classic_interrupt_cid);
        classic_control_cid = 0;
        classic_interrupt_cid = 0;
        classic_phase = CL_IDLE;
        classic_reconnect = false;
        printf("Classic HID connection lost.\n");
        kc_reset();
        app_on_disconnected();
    } else if (classic_phase == CL_W4_INTERRUPT && was_control) {
        // Keyboard went away before the Interrupt channel was open
        classic_attempt_failed(ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION);
    }
}

static void l2cap_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size) {
    if (packet_type == L2CAP_DATA_PACKET) {
        if (classic_phase == CL_CONNECTED && channel == classic_interrupt_cid) {
            classic_process_report(packet, size);
        }
        return;
    }
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case L2CAP_EVENT_INCOMING_CONNECTION:
            classic_handle_incoming(packet);
            break;
        case L2CAP_EVENT_CHANNEL_OPENED:
            classic_handle_channel_opened(packet);
            break;
        case L2CAP_EVENT_CHANNEL_CLOSED:
            classic_handle_channel_closed(packet);
            break;
        default:
            break;
    }
}

void bt_host_start_classic_scan(void) {
    bt_host_stop();
    printf("Scanning for BT Classic devices...\n");
    classic_device_count = 0;
    classic_phase = CL_SCANNING;
    gap_inquiry_start((CLASSIC_INQUIRY_TIME_MS + 1279) / 1280);
}

static void classic_start_reconnect(bool page_keyboard) {
    bd_addr_copy(classic_keyboard_addr, saved.addr);
    classic_reconnect = true;
    gap_connectable_control(1);  // page scan, so that the keyboard can connect to us
    printf("Waiting for Classic keyboard %s - press a key on it to reconnect\n", bd_addr_to_str(saved.addr));

    classic_page_attempts_left = page_keyboard ? CLASSIC_RECONNECT_PAGE_ATTEMPTS : 0;
    if (classic_page_attempts_left > 0) {
        classic_phase = CL_LISTENING;
        classic_page_keyboard();
    } else {
        classic_back_to_listening();
    }
}

// =============================================================================
// BLE (HID over GATT)
// =============================================================================

static void ble_get_name(const uint8_t* ad_data, uint8_t ad_len, char* name, size_t name_size) {
    name[0] = 0;
    ad_context_t context;
    for (ad_iterator_init(&context, ad_len, ad_data); ad_iterator_has_more(&context); ad_iterator_next(&context)) {
        uint8_t type = ad_iterator_get_data_type(&context);
        if (type == BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME || type == BLUETOOTH_DATA_TYPE_SHORTENED_LOCAL_NAME) {
            size_t len = ad_iterator_get_data_len(&context);
            if (len > name_size - 1) len = name_size - 1;
            memcpy(name, ad_iterator_get_data(&context), len);
            name[len] = 0;
            if (type == BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME) return;
        }
    }
}

static bool ble_connect(bd_addr_t addr, bd_addr_type_t addr_type) {
    gap_stop_scan();
    ble_phase = LE_W4_CONNECTION;
    uint8_t status = gap_connect(addr, addr_type);
    if (status != ERROR_CODE_SUCCESS) {
        printf("BLE connect request failed, status 0x%02x\n", status);
        ble_phase = LE_IDLE;
        return false;
    }
    return true;
}

// Pairing: connect to the first device advertising the HID service
static void ble_handle_advertisement(const uint8_t* packet) {
    uint8_t ad_len = gap_event_advertising_report_get_data_length(packet);
    const uint8_t* ad_data = gap_event_advertising_report_get_data(packet);
    if (!ad_data_contains_uuid16(ad_len, ad_data, ORG_BLUETOOTH_SERVICE_HUMAN_INTERFACE_DEVICE)) return;

    bd_addr_t addr;
    gap_event_advertising_report_get_address(packet, addr);
    bd_addr_type_t addr_type = (bd_addr_type_t)gap_event_advertising_report_get_address_type(packet);
    char name[33];
    ble_get_name(ad_data, ad_len, name, sizeof(name));

    printf("Found BLE HID device: %s (%s) RSSI %d - connecting...\n", bd_addr_to_str(addr), name[0] ? name : "no name",
           (int8_t)gap_event_advertising_report_get_rssi(packet));

    app_on_ble_keyboard_found();
    if (!ble_connect(addr, addr_type)) app_on_ble_connection_failed();
}

static void ble_reconnect_to(bd_addr_t addr, bd_addr_type_t addr_type) {
    printf("Saved BLE keyboard is advertising (%s) - reconnecting...\n", bd_addr_to_str(addr));
    if (ble_connect(addr, addr_type)) {
        reconnect_timer_start(BLE_RECONNECT_CONNECT_TIMEOUT_MS);
    } else {
        ble_wait_for_keyboard();
    }
}

static bool rpa_miss_cached(const bd_addr_t addr) {
    for (int i = 0; i < rpa_miss_count; i++) {
        if (bd_addr_cmp(rpa_miss_cache[i], addr) == 0) return true;
    }
    return false;
}

static void rpa_miss_add(const bd_addr_t addr) {
    if (rpa_miss_cached(addr)) return;
    bd_addr_copy(rpa_miss_cache[rpa_miss_next], addr);
    rpa_miss_next = (rpa_miss_next + 1) % RPA_MISS_CACHE_SIZE;
    if (rpa_miss_count < RPA_MISS_CACHE_SIZE) rpa_miss_count++;
}

// Reconnect mode: connect when the saved keyboard advertises
static void ble_handle_reconnect_advertisement(const uint8_t* packet) {
    // Only connectable advertisements: ADV_IND (0) and ADV_DIRECT_IND (1)
    if (gap_event_advertising_report_get_advertising_event_type(packet) > 1) return;

    bd_addr_t addr;
    gap_event_advertising_report_get_address(packet, addr);
    bd_addr_type_t addr_type = (bd_addr_type_t)gap_event_advertising_report_get_address_type(packet);

    if (addr_type == saved.addr_type && bd_addr_cmp(addr, saved.addr) == 0) {
        ble_reconnect_to(addr, addr_type);
        return;
    }

    // Resolvable private address (top bits 01): check it against the keyboard's IRK
    if (saved_has_irk && addr_type == BD_ADDR_TYPE_LE_RANDOM && (addr[0] & 0xC0) == 0x40 && !rpa_miss_cached(addr)) {
        sm_address_resolution_lookup(addr_type, addr);  // -> SM_EVENT_IDENTITY_RESOLVING_*
    }
}

static void ble_connect_hid_service(void) {
    printf("Search for HID service...\n");
    ble_phase = LE_W4_HIDS;
    uint8_t status = hids_client_connect(le_handle, gatt_client_event_handler, HID_PROTOCOL_MODE_REPORT, &hids_cid);
    if (status != ERROR_CODE_SUCCESS) {
        printf("HID service client connect failed, status 0x%02x\n", status);
        gap_disconnect(le_handle);
    }
}

static void ble_save_keyboard(void) {
    int index = sm_le_device_index(le_handle);
    int addr_type = BD_ADDR_TYPE_UNKNOWN;
    bd_addr_t addr;
    sm_key_t irk;
    if (index >= 0) le_device_db_info(index, &addr_type, addr, irk);
    if (index < 0 || index > 255 || addr_type == BD_ADDR_TYPE_UNKNOWN) {
        printf("Keyboard did not bond - it cannot be reconnected automatically\n");
        return;
    }

    saved_keyboard_t rec = {SAVED_KEYBOARD_VERSION, BT_KEYBOARD_BLE, (uint8_t)addr_type, (uint8_t)index, {0}};
    bd_addr_copy(rec.addr, addr);
    saved_update(&rec);

    saved_has_irk = false;
    for (int i = 0; i < 16; i++) {
        if (irk[i]) saved_has_irk = true;
    }
}

/**
 * Parses a HID-over-GATT input report with the device's report map and
 * forwards keyboard / mouse data.
 */
static void ble_handle_report(uint8_t service_index, const uint8_t* report, uint16_t report_len) {
    btstack_hid_parser_t parser;
    btstack_hid_parser_init(&parser, hids_client_descriptor_storage_get_descriptor_data(hids_cid, service_index),
                            hids_client_descriptor_storage_get_descriptor_len(hids_cid, service_index),
                            HID_REPORT_TYPE_INPUT, report, report_len);

    bool has_keyboard = false, has_buttons = false, has_motion = false;
    uint8_t modifiers = 0;
    uint8_t keys[16];
    int key_count = 0;
    uint8_t buttons = 0;
    int dx = 0, dy = 0, wheel = 0;

    while (btstack_hid_parser_has_more(&parser)) {
        uint16_t usage_page;
        uint16_t usage;
        int32_t value;
        btstack_hid_parser_get_field(&parser, &usage_page, &usage, &value);

        switch (usage_page) {
            case 0x07:  // Keyboard/Keypad
                has_keyboard = true;
                if (usage >= HID_KEYCODE_MODIFIER_MIN && usage <= HID_KEYCODE_MODIFIER_MAX) {
                    if (value) modifiers |= (uint8_t)(1u << (usage - HID_KEYCODE_MODIFIER_MIN));
                } else if (value && usage != 0 && usage <= 0xFF && key_count < (int)sizeof(keys)) {
                    keys[key_count++] = (uint8_t)usage;
                }
                break;
            case 0x01:  // Generic Desktop
                if (usage == 0x30) {
                    dx = value;
                    has_motion = true;
                } else if (usage == 0x31) {
                    dy = value;
                    has_motion = true;
                } else if (usage == 0x38) {
                    wheel = value;
                    has_motion = true;
                }
                break;
            case 0x09:  // Buttons
                has_buttons = true;
                if (value && usage >= 1 && usage <= 8) buttons |= (uint8_t)(1u << (usage - 1));
                break;
            default:
                break;
        }
    }

    if (has_keyboard) {
        if (DEBUG_MODE) {
            printf("BLE Keyboard: mod %02X keys", modifiers);
            for (int i = 0; i < key_count; i++) printf(" %02X", keys[i]);
            printf("\n");
        }
        kc_process_report(modifiers, keys, key_count);
        led_activity();
    }
    if (has_buttons) {
        DBG("BLE Mouse: buttons %02X\n", buttons);
        mouse_set_buttons(buttons);
    }
    if (has_motion && (dx || dy || wheel)) {
        DBG("BLE Mouse: X:%d  Y:%d  Wheel:%d\n", dx, dy, wheel);
        mouse_move(dx, dy, wheel);
    }
    if (has_buttons || has_motion) led_activity();
}

static void gatt_client_event_handler(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;
    if (hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META) return;

    switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
        case GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED: {
            uint8_t status = gattservice_subevent_hid_service_connected_get_status(packet);
            if (ble_phase != LE_W4_HIDS) break;
            if (status != ERROR_CODE_SUCCESS) {
                printf("HID service client connection failed, status 0x%02x\n", status);
                gap_disconnect(le_handle);
                break;
            }
            printf("HID service client connected, found %d services\n",
                   gattservice_subevent_hid_service_connected_get_num_instances(packet));
            ble_phase = LE_CONNECTED;
            reconnect_timer_stop();
            ble_save_keyboard();
            kc_reset();
            mouse_release_all();
            app_on_ble_connected();
        } break;

        case GATTSERVICE_SUBEVENT_HID_REPORT:
            if (ble_phase != LE_CONNECTED) break;
            ble_handle_report(gattservice_subevent_hid_report_get_service_index(packet),
                              gattservice_subevent_hid_report_get_report(packet),
                              gattservice_subevent_hid_report_get_report_len(packet));
            break;

        default:
            break;
    }
}

static void sm_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    bd_addr_t addr;

    switch (hci_event_packet_get_type(packet)) {
        case SM_EVENT_JUST_WORKS_REQUEST:
            DBG("Just works requested\n");
            sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
            break;
        case SM_EVENT_NUMERIC_COMPARISON_REQUEST:
            DBG("Confirming numeric comparison: %lu\n",
                (unsigned long)sm_event_numeric_comparison_request_get_passkey(packet));
            sm_numeric_comparison_confirm(sm_event_numeric_comparison_request_get_handle(packet));
            break;
        case SM_EVENT_PASSKEY_DISPLAY_NUMBER:
            printf("Passkey: %06lu - type it on the keyboard and press Enter\n",
                   (unsigned long)sm_event_passkey_display_number_get_passkey(packet));
            display_show_passkey(sm_event_passkey_display_number_get_passkey(packet));
            break;
        case SM_EVENT_PAIRING_COMPLETE:
            if (ble_phase != LE_W4_PAIRING) break;
            switch (sm_event_pairing_complete_get_status(packet)) {
                case ERROR_CODE_SUCCESS:
                    printf("Pairing complete, success\n");
                    ble_connect_hid_service();
                    break;
                case ERROR_CODE_CONNECTION_TIMEOUT:
                    printf("Pairing failed, timeout\n");
                    gap_disconnect(le_handle);
                    break;
                case ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION:
                    printf("Pairing failed, disconnected\n");
                    break;
                case ERROR_CODE_AUTHENTICATION_FAILURE:
                    printf("Pairing failed, reason = %u\n", sm_event_pairing_complete_get_reason(packet));
                    gap_disconnect(le_handle);
                    break;
                default:
                    printf("Pairing failed, status 0x%02x\n", sm_event_pairing_complete_get_status(packet));
                    gap_disconnect(le_handle);
                    break;
            }
            break;
        case SM_EVENT_REENCRYPTION_COMPLETE:
            if (ble_phase != LE_W4_PAIRING) break;
            if (sm_event_reencryption_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
                printf("Re-encryption complete, success\n");
                ble_connect_hid_service();
            } else {
                printf("Re-encryption failed, status 0x%02x\n", sm_event_reencryption_complete_get_status(packet));
                if (ble_reconnect) {
                    printf("(If the keyboard was paired with another device, hold BOOTSEL to pair again)\n");
                }
                gap_disconnect(le_handle);
            }
            break;
        case SM_EVENT_IDENTITY_RESOLVING_SUCCEEDED:
            // Result of sm_address_resolution_lookup() in reconnect mode
            if (ble_phase != LE_WAITING) break;
            if (sm_event_identity_resolving_succeeded_get_index(packet) != saved.db_index) break;
            sm_event_identity_resolving_succeeded_get_address(packet, addr);
            ble_reconnect_to(addr, (bd_addr_type_t)sm_event_identity_resolving_succeeded_get_addr_type(packet));
            break;
        case SM_EVENT_IDENTITY_RESOLVING_FAILED:
            if (ble_phase != LE_WAITING) break;
            sm_event_identity_resolving_failed_get_address(packet, addr);
            rpa_miss_add(addr);
            break;
        default:
            break;
    }
}

static void ble_handle_connection_complete(const uint8_t* packet) {
    uint8_t status = gap_subevent_le_connection_complete_get_status(packet);
    hci_con_handle_t handle = gap_subevent_le_connection_complete_get_connection_handle(packet);

    if (ble_phase != LE_W4_CONNECTION) {
        // e.g. the connection completed right after we cancelled it
        if (status == ERROR_CODE_SUCCESS) gap_disconnect(handle);
        return;
    }
    if (status != ERROR_CODE_SUCCESS) {
        printf("BLE connection failed, status 0x%02x\n", status);
        ble_phase = LE_IDLE;
        if (ble_reconnect) {
            ble_wait_for_keyboard();
        } else {
            app_on_ble_connection_failed();
        }
        return;
    }

    le_handle = handle;
    ble_phase = LE_W4_PAIRING;
    if (ble_reconnect) reconnect_timer_start(BLE_RECONNECT_SETUP_TIMEOUT_MS);
    printf("BLE connected (handle 0x%04x), %s...\n", handle, ble_reconnect ? "encrypting" : "pairing");
    sm_request_pairing(le_handle);  // uses the stored keys if the keyboard is bonded
}

static void ble_handle_disconnection(hci_con_handle_t handle) {
    if (handle != le_handle) return;
    le_handle = HCI_CON_HANDLE_INVALID;
    hids_cid = 0;

    ble_phase_t prev = ble_phase;
    ble_phase = LE_IDLE;

    if (prev == LE_CONNECTED) {
        printf("BLE HID connection lost.\n");
        ble_reconnect = false;
        kc_reset();
        mouse_release_all();
        app_on_disconnected();
    } else if (prev == LE_W4_PAIRING || prev == LE_W4_HIDS) {
        printf("BLE connection closed before HID service was ready.\n");
        if (ble_reconnect) {
            ble_wait_for_keyboard();
        } else {
            app_on_ble_connection_failed();
        }
    }
}

void bt_host_start_ble_scan(void) {
    bt_host_stop();
    // A keyboard in pairing mode has usually forgotten us, so stale keys
    // would only make the pairing fail.
    delete_all_pairings();
    printf("Scanning for BLE HID devices...\n");
    ble_phase = LE_SCANNING;
    gap_set_scan_params(1, 75, 50, 0);  // active scan, so HID UUIDs in scan responses are seen too
    gap_start_scan();
}

// Reconnect mode: (re)start scanning for the saved keyboard
static void ble_wait_for_keyboard(void) {
    reconnect_timer_stop();
    ble_phase = LE_WAITING;
    rpa_miss_count = 0;
    rpa_miss_next = 0;
    gap_set_scan_params(0, 96, 48, 0);  // passive scan, 60 ms interval / 30 ms window
    gap_start_scan();
}

static void ble_start_reconnect(void) {
    ble_reconnect = true;
    printf("Waiting for BLE keyboard %s - press a key on it to reconnect\n", bd_addr_to_str(saved.addr));
    ble_wait_for_keyboard();
}

// =============================================================================
// Common
// =============================================================================

static void reconnect_timer_handler(btstack_timer_source_t* ts) {
    (void)ts;
    if (classic_reconnect) {
        if (classic_phase == CL_LISTENING && classic_page_attempts_left > 0) {
            classic_page_keyboard();
        } else if (classic_phase == CL_W4_INTERRUPT) {
            printf("Classic keyboard did not open the Interrupt channel\n");
            if (classic_control_cid) l2cap_disconnect(classic_control_cid);
            classic_back_to_listening();
        }
    }
    if (ble_reconnect) {
        if (ble_phase == LE_W4_CONNECTION) {
            printf("BLE reconnection timeout\n");
            gap_connect_cancel();
            ble_wait_for_keyboard();
        } else if (ble_phase == LE_W4_PAIRING || ble_phase == LE_W4_HIDS) {
            printf("BLE reconnection timeout\n");
            gap_disconnect(le_handle);  // -> ble_handle_disconnection() -> wait again
        }
    }
}

static void hci_event_handler(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    bd_addr_t addr;

    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            hci_working = (btstack_event_state_get_state(packet) == HCI_STATE_WORKING);
            if (hci_working) {
                gap_local_bd_addr(addr);
                printf("BTstack ready, local address %s\n", bd_addr_to_str(addr));
            }
            break;

        case HCI_EVENT_PIN_CODE_REQUEST:
            // Legacy pairing: type 0000 + Enter on the keyboard if it asks for a PIN
            hci_event_pin_code_request_get_bd_addr(packet, addr);
            printf("PIN code request from %s - using 0000\n", bd_addr_to_str(addr));
            gap_pin_code_response(addr, "0000");
            break;

        case HCI_EVENT_USER_PASSKEY_NOTIFICATION:
            printf("Passkey: %06lu - type it on the keyboard and press Enter\n",
                   (unsigned long)hci_event_user_passkey_notification_get_numeric_value(packet));
            display_show_passkey(hci_event_user_passkey_notification_get_numeric_value(packet));
            break;

        case GAP_EVENT_INQUIRY_RESULT:
            if (classic_phase == CL_SCANNING) classic_add_inquiry_result(packet);
            break;

        case GAP_EVENT_INQUIRY_COMPLETE:
            if (classic_phase == CL_SCANNING) classic_scan_complete();
            break;

        case GAP_EVENT_ADVERTISING_REPORT:
            if (ble_phase == LE_SCANNING) {
                ble_handle_advertisement(packet);
            } else if (ble_phase == LE_WAITING) {
                ble_handle_reconnect_advertisement(packet);
            }
            break;

        case HCI_EVENT_META_GAP:
            if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE) {
                ble_handle_connection_complete(packet);
            }
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            ble_handle_disconnection(hci_event_disconnection_complete_get_connection_handle(packet));
            break;

        default:
            break;
    }
}

void bt_host_init(void) {
    l2cap_init();

    // HID Control / Interrupt services, so that a paired Classic keyboard can
    // reconnect by itself. Connections are only accepted in reconnect mode.
    l2cap_register_service(&l2cap_packet_handler, BLUETOOTH_PSM_HID_CONTROL, HID_L2CAP_MTU, LEVEL_2);
    l2cap_register_service(&l2cap_packet_handler, BLUETOOTH_PSM_HID_INTERRUPT, HID_L2CAP_MTU, LEVEL_2);
    gap_connectable_control(0);  // register_service turned page scan on; only wanted while reconnecting

    // Security Manager: no display/keyboard on our side -> "Just Works" pairing
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_BONDING);

    gatt_client_init();
    hids_client_init(hid_descriptor_storage, sizeof(hid_descriptor_storage));

    // Minimal GATT server (GAP device name) for keyboards that query it
    static const char gap_name[] = BLE_GAP_DEVICE_NAME;
    att_db_util_init();
    att_db_util_add_service_uuid16(ORG_BLUETOOTH_SERVICE_GENERIC_ACCESS);
    att_db_util_add_characteristic_uuid16(ORG_BLUETOOTH_CHARACTERISTIC_GAP_DEVICE_NAME, ATT_PROPERTY_READ,
                                          ATT_SECURITY_NONE, ATT_SECURITY_NONE, (uint8_t*)gap_name,
                                          (uint16_t)strlen(gap_name));
    att_server_init(att_db_util_get_address(), NULL, NULL);

    // Classic: allow sniff mode requests by HID device and support role switch
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_SNIFF_MODE | LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
    hci_set_master_slave_policy(HCI_ROLE_MASTER);
    hci_set_inquiry_mode(INQUIRY_MODE_RSSI_AND_EIR);
    gap_set_local_name(LOCAL_NAME);

    hci_event_callback_registration.callback = &hci_event_handler;
    hci_add_event_handler(&hci_event_callback_registration);

    sm_event_callback_registration.callback = &sm_packet_handler;
    sm_add_event_handler(&sm_event_callback_registration);

    btstack_run_loop_set_timer_handler(&reconnect_timer, &reconnect_timer_handler);

    // The TLV storage is set up by cyw43_arch_init()
    saved_load();
    if (saved.kind != BT_KEYBOARD_NONE) {
        printf("Saved keyboard: %s (%s)\n", bd_addr_to_str(saved.addr),
               saved.kind == BT_KEYBOARD_CLASSIC ? "BT Classic" : "BLE");
    } else {
        printf("No saved keyboard\n");
    }

    hci_power_control(HCI_POWER_ON);
    printf("Bluetooth power ON\n");
}

bool bt_host_ready(void) {
    return hci_working;
}

void bt_host_start_reconnect(bool page_keyboard) {
    bt_host_stop();
    switch (saved.kind) {
        case BT_KEYBOARD_CLASSIC:
            classic_start_reconnect(page_keyboard);
            break;
        case BT_KEYBOARD_BLE:
            ble_start_reconnect();
            break;
        default:
            break;
    }
}

void bt_host_stop(void) {
    reconnect_timer_stop();

    // Nothing will report the release of keys held on a link we drop here
    if (classic_phase == CL_CONNECTED || ble_phase == LE_CONNECTED) {
        kc_reset();
        mouse_release_all();
    }

    // Classic (channels still being opened are closed when their OPENED event arrives)
    switch (classic_phase) {
        case CL_SCANNING:
            gap_inquiry_stop();
            break;
        case CL_W4_INTERRUPT:
        case CL_CONNECTED:
            if (classic_interrupt_cid) l2cap_disconnect(classic_interrupt_cid);
            if (classic_control_cid) l2cap_disconnect(classic_control_cid);
            break;
        default:
            break;
    }
    classic_phase = CL_IDLE;
    classic_reconnect = false;
    classic_page_attempts_left = 0;
    classic_control_out_cid = 0;
    classic_control_in_cid = 0;
    classic_interrupt_pending_cid = 0;
    classic_control_cid = 0;
    classic_interrupt_cid = 0;
    gap_connectable_control(0);

    // BLE
    if (ble_phase == LE_SCANNING || ble_phase == LE_WAITING) gap_stop_scan();
    if (ble_phase == LE_W4_CONNECTION) gap_connect_cancel();
    ble_phase = LE_IDLE;
    ble_reconnect = false;
    if (le_handle != HCI_CON_HANDLE_INVALID) gap_disconnect(le_handle);
}

void bt_host_forget_keyboard(void) {
    bt_host_stop();
    saved_clear();
    delete_all_pairings();
    printf("Saved keyboard and pairing information deleted\n");
}
