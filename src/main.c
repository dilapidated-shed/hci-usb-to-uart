/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2019 Ha Thach (tinyusb.org)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

#include <stdio.h>
#include <stddef.h>

#include <pico/stdio.h>
#include <pico/time.h>

#include "bsp/board_api.h"
#include "hci_uart.h"
#include "hci_usb.h"

// Configuration

// Uncomment to enable HCI Dump via STDOUT
// #define ENABLE_HCI_DUMP

// X-Macros to provide storage and init buffers

// format: pool name, HCI type, payload capacity, number of buffers
#define HCI_UART_BUFFER                                                                                                \
    X(hci_uart_buffer_command, HCI_PACKET_COMMAND, HCI_COMMAND_BUFFER_SIZE, 2)                                         \
    X(hci_uart_buffer_acl, HCI_PACKET_ACL, HCI_ACL_BUFFER_SIZE, 2)                                                     \
    X(hci_uart_buffer_iso, HCI_PACKET_ISO, HCI_ISO_BUFFER_SIZE, 2)                                                     \
    X(hci_uart_buffer_sco, HCI_PACKET_SCO, HCI_SCO_BUFFER_SIZE, 2)
#define HCI_USB_BUFFER                                                                                                 \
    X(hci_usb_buffer_event, HCI_PACKET_EVENT, HCI_EVENT_BUFFER_SIZE, 2)                                                \
    X(hci_usb_buffer_acl, HCI_PACKET_ACL, HCI_ACL_BUFFER_SIZE, 2)                                                      \
    X(hci_usb_buffer_iso, HCI_PACKET_ISO, HCI_ISO_BUFFER_SIZE, 2)                                                      \
    X(hci_usb_buffer_sco, HCI_PACKET_SCO, HCI_SCO_BUFFER_SIZE, 2)

// UART RX buffer
#define X(name, hci_type, payload_capacity, count) static HCI_PACKET_STORAGE_ARRAY(name, payload_capacity, count);
HCI_UART_BUFFER
#undef X

// USB RX buffer
#define X(name, hci_type, payload_capacity, count) static HCI_PACKET_STORAGE_ARRAY(name, payload_capacity, count);
HCI_USB_BUFFER
#undef X

// This is bridge-owned rather than part of the USB event receive pool. It
// lets a disconnect notification be queued even if all USB event buffers are
// currently waiting for UART transmission to finish.
static HCI_PACKET_STORAGE(hci_hardware_error_event, HCI_EVENT_HEADER_SIZE + 1);

static bool hci_usb_has_sent_packet;
static bool hci_hardware_error_pending;
static bool hci_hardware_error_in_flight;

// helper
#ifdef ENABLE_HCI_DUMP
static void hci_bridge_dump_packet(const hci_packet_t *packet, bool incoming) {
    const uint8_t *payload = packet->payload;

    uint32_t const time_ms = to_ms_since_boot(get_absolute_time());
    uint32_t const seconds = time_ms / 1000u;
    uint32_t const minutes = seconds / 60u;
    uint32_t const hours = minutes / 60u;
    uint16_t const milliseconds = time_ms - (seconds * 1000u);
    uint16_t const display_seconds = seconds - (minutes * 60u);
    uint16_t const display_minutes = minutes - (hours * 60u);

    printf("[%02u:%02u:%02u.%03u] ", hours, display_minutes, display_seconds, milliseconds);
    switch (packet->type) {
        case HCI_PACKET_COMMAND:
            printf("CMD => ");
            break;
        case HCI_PACKET_EVENT:
            printf("EVT <= ");
            break;
        case HCI_PACKET_ACL:
            printf("ACL %s ", incoming ? "<=" : "=>");
            break;
        case HCI_PACKET_ISO:
            printf("ISO %s ", incoming ? "<=" : "=>");
            break;
        case HCI_PACKET_SCO:
            printf("SCO %s ", incoming ? "<=" : "=>");
            break;
        default:
            printf("HCI type %u %s ", packet->type, incoming ? "<=" : "=>");
            break;
    }

    if (payload == NULL) {
        printf("\r\n");
        return;
    }
    for (uint16_t i = 0; i < packet->len; i++) {
        printf("%02X ", payload[i]);
    }
    printf("\r\n");
}
#endif

// HCI USB logic
static void hci_uart_try_send_hardware_error(void) {
    if (!hci_hardware_error_pending || hci_hardware_error_in_flight) {
        return;
    }

    hci_packet_t *packet = HCI_PACKET_FROM_STORAGE(hci_hardware_error_event);
    packet->type = HCI_PACKET_EVENT;
    packet->capacity = HCI_EVENT_HEADER_SIZE + 1;
    packet->payload[0] = 0x10; // Hardware Error event
    packet->payload[1] = 1;
    packet->payload[2] = 0x00; // bridge-specific hardware error code
    packet->len = HCI_EVENT_HEADER_SIZE + 1;

    if (hci_uart_send_packet(packet)) {
        hci_hardware_error_pending = false;
        hci_hardware_error_in_flight = true;
    }
}

static void hci_bridge_patch_local_version_information(hci_packet_t *packet) {
    enum {
        HCI_EVENT_COMMAND_COMPLETE = 0x0e,
        HCI_OPCODE_READ_LOCAL_VERSION_INFORMATION = 0x1001,
        HCI_COMMAND_COMPLETE_STATUS_OFFSET = 5,
        HCI_COMMAND_COMPLETE_MANUFACTURER_OFFSET = 10,
        HCI_COMMAND_COMPLETE_LOCAL_VERSION_INFORMATION_SIZE = 12,
        HCI_MANUFACTURER_BLUEKITCHEN = 0x048f,
    };

    if (packet->type != HCI_PACKET_EVENT || packet->len < HCI_COMMAND_COMPLETE_MANUFACTURER_OFFSET + 2 ||
        packet->payload[0] != HCI_EVENT_COMMAND_COMPLETE ||
        packet->payload[1] < HCI_COMMAND_COMPLETE_LOCAL_VERSION_INFORMATION_SIZE ||
        packet->len < (uint16_t)packet->payload[1] + 2 || packet->payload[HCI_COMMAND_COMPLETE_STATUS_OFFSET] != 0 ||
        ((uint16_t)packet->payload[3] | ((uint16_t)packet->payload[4] << 8)) !=
            HCI_OPCODE_READ_LOCAL_VERSION_INFORMATION) {
        return;
    }

    packet->payload[HCI_COMMAND_COMPLETE_MANUFACTURER_OFFSET] =
        (uint8_t)(HCI_MANUFACTURER_BLUEKITCHEN & 0xffu);
    packet->payload[HCI_COMMAND_COMPLETE_MANUFACTURER_OFFSET + 1] =
        (uint8_t)(HCI_MANUFACTURER_BLUEKITCHEN >> 8);
}

static void hci_usb_controller_mounted(void *context) {
    (void)context;
    hci_usb_has_sent_packet = false;
    printf("Bluetooth controller mounted\r\n");
}

static void hci_usb_controller_unmounted(void *context) {
    (void)context;
    printf("Bluetooth controller unmounted\r\n");
    if (hci_usb_has_sent_packet) {
        hci_usb_has_sent_packet = false;
        hci_hardware_error_pending = true;
        hci_uart_try_send_hardware_error();
    }
}

static void hci_usb_packet_received(hci_packet_t *packet, void *context) {
    (void)context;
    hci_bridge_patch_local_version_information(packet);
#ifdef ENABLE_HCI_DUMP
    hci_bridge_dump_packet(packet, true);
#endif
    // forward to UART
    hci_uart_send_packet(packet);
}

static void hci_usb_packet_sent(hci_packet_t *packet, hci_usb_status_t status, void *context) {
    (void)context;
    if (status == HCI_USB_STATUS_SUCCESS) {
        hci_usb_has_sent_packet = true;
    }
    // free packet
    hci_uart_add_packet(packet);
}

static void hci_usb_add_receive_packets(void) {
#define X(name, hci_type, payload_capacity, count)                                                                     \
    for (int i = 0; i < count; i++) {                                                                                  \
        hci_packet_t *packet = HCI_PACKET_FROM_STORAGE(name[i]);                                                       \
        packet->type = hci_type;                                                                                       \
        packet->capacity = payload_capacity;                                                                           \
        hci_usb_add_packet(packet);                                                                                    \
    }
    HCI_USB_BUFFER
#undef X
}

static const hci_usb_callbacks_t hci_usb_callbacks = {
    .controller_mounted = hci_usb_controller_mounted,
    .controller_unmounted = hci_usb_controller_unmounted,
    .packet_received = hci_usb_packet_received,
    .packet_sent = hci_usb_packet_sent,
    .context = NULL,
};

// HCI UART logic
static void hci_uart_packet_received(hci_packet_t *packet, void *context) {
    (void)context;
#ifdef ENABLE_HCI_DUMP
    hci_bridge_dump_packet(packet, false);
#endif
    // forward to USB
    hci_usb_send_packet(packet);
}

static void hci_uart_packet_sent(hci_packet_t *packet, void *context) {
    (void)context;
    if (packet == HCI_PACKET_FROM_STORAGE(hci_hardware_error_event)) {
        hci_hardware_error_in_flight = false;
        hci_uart_try_send_hardware_error();
        return;
    }
    // free packet
    hci_usb_add_packet(packet);
}

static void hci_uart_add_receive_packets(void) {
#define X(name, hci_type, payload_capacity, count)                                                                     \
    for (int i = 0; i < count; i++) {                                                                                  \
        hci_packet_t *packet = HCI_PACKET_FROM_STORAGE(name[i]);                                                       \
        packet->type = hci_type;                                                                                       \
        packet->capacity = payload_capacity;                                                                           \
        hci_uart_add_packet(packet);                                                                                   \
    }
    HCI_UART_BUFFER
#undef X
}

static const hci_uart_callbacks_t hci_uart_callbacks = {
    .packet_received = hci_uart_packet_received,
    .packet_sent = hci_uart_packet_sent,
    .context = NULL,
};

// LED
static void led_blinking_task(void) {
    const uint32_t interval_ms = 1000;
    static uint32_t start_ms;
    static bool led_state;

    if (to_ms_since_boot(get_absolute_time()) - start_ms < interval_ms) {
        return;
    }
    start_ms += interval_ms;
    board_led_write(led_state);
    led_state = !led_state;
}

// Main
int main(void) {
    board_init();
    stdio_init_all();

    printf("HCI USB to UART bridge\n");

    hci_uart_init(&hci_uart_callbacks);
    hci_uart_add_receive_packets();
    hci_uart_dump_config();

    hci_usb_init(&hci_usb_callbacks);
    hci_usb_add_receive_packets();

    if (board_init_after_tusb) {
        board_init_after_tusb();
    }

    while (true) {
        hci_uart_task();
        hci_usb_task();
        led_blinking_task();
    }
}
