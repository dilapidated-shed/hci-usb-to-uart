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

#include "bsp/board_api.h"
#include "hal_uart_dma.h"
#include "hci_usb.h"

static const uint8_t hello_world[] = "hello world\n\r";
static hci_command_packet_t hci_reset_packet;
static hci_command_packet_t hci_read_local_name_packet;
static hci_event_packet_t hci_event_packet;
static bool hci_reset_complete;

#define HCI_EVENT_COMMAND_COMPLETE   0x0e
#define HCI_RESET_OPCODE             0x0c03
#define HCI_READ_LOCAL_NAME_OPCODE   0x0c14

static bool hci_event_is_command_complete(const hci_event_packet_t *hci_event,
                                          uint16_t opcode)
{
    return hci_event->packet.len >= 6 &&
           hci_event->payload[0] == HCI_EVENT_COMMAND_COMPLETE &&
           hci_event->payload[3] == (uint8_t) opcode &&
           hci_event->payload[4] == (uint8_t) (opcode >> 8);
}

static void hci_usb_controller_mounted(void *context)
{
    (void) context;
    printf("Bluetooth controller mounted\r\n");

    hci_event_packet.packet.type = HCI_PACKET_EVENT;
    hci_usb_add_packet(&hci_event_packet.packet);

    hci_reset_complete = false;
    hci_reset_packet.packet.type = HCI_PACKET_COMMAND;
    hci_reset_packet.packet.len = 3;
    hci_reset_packet.payload[0] = 0x03;
    hci_reset_packet.payload[1] = 0x0c;
    hci_reset_packet.payload[2] = 0x00;
    if (!hci_usb_send_packet(&hci_reset_packet.packet)) {
        printf("Failed to queue HCI Reset\r\n");
    }
}

static void hci_usb_controller_unmounted(void *context)
{
    (void) context;
    printf("Bluetooth controller unmounted\r\n");
}

static void hci_usb_packet_received(hci_packet_buffer_t *packet, void *context)
{
    (void) context;

    hci_event_packet_t *hci_event = (hci_event_packet_t *) packet;
    printf("HCI Event:");
    for (uint16_t i = 0; i < packet->len; i++) {
        if ((i % 16) == 0) {
            printf("\r\n  ");
        }
        printf("%02X ", hci_event->payload[i]);
    }
    printf("\r\n");

    if (!hci_reset_complete &&
        hci_event_is_command_complete(hci_event, HCI_RESET_OPCODE)) {
        hci_reset_complete = true;
        if (hci_event->payload[5] != 0) {
            printf("HCI Reset completed with status 0x%02X\r\n", hci_event->payload[5]);
        } else {
            printf("Sending HCI Read Local Name\r\n");
            hci_read_local_name_packet.packet.type = HCI_PACKET_COMMAND;
            hci_read_local_name_packet.packet.len = 3;
            hci_read_local_name_packet.payload[0] = 0x14;
            hci_read_local_name_packet.payload[1] = 0x0c;
            hci_read_local_name_packet.payload[2] = 0x00;
            if (!hci_usb_send_packet(&hci_read_local_name_packet.packet)) {
                printf("Failed to queue HCI Read Local Name\r\n");
            }
        }
    }

    hci_usb_add_packet(packet);
}

static void hci_usb_packet_sent(hci_packet_buffer_t *packet, hci_usb_status_t status,
                                void *context)
{
    (void) context;

    if (packet == &hci_reset_packet.packet) {
        printf("HCI Reset transfer %s\r\n",
               status == HCI_USB_STATUS_SUCCESS ? "completed" : "failed");
    } else if (packet == &hci_read_local_name_packet.packet) {
        printf("HCI Read Local Name transfer %s\r\n",
               status == HCI_USB_STATUS_SUCCESS ? "completed" : "failed");
    }
}

static const hci_usb_callbacks_t hci_usb_callbacks = {
    .controller_mounted = hci_usb_controller_mounted,
    .controller_unmounted = hci_usb_controller_unmounted,
    .packet_received = hci_usb_packet_received,
    .packet_sent = hci_usb_packet_sent,
    .context = NULL,
};

static void led_blinking_task(void)
{
    const uint32_t interval_ms = 1000;
    static uint32_t start_ms;
    static bool led_state;

    if (board_millis() - start_ms < interval_ms) {
        return;
    }
    start_ms += interval_ms;
    board_led_write(led_state);
    led_state = !led_state;
}

int main(void)
{
    board_init();
    stdio_init_all();

    printf("HCI USB to UART bridge\r\n");
    hal_uart_dma_init();
    hal_uart_dma_send_block(hello_world, sizeof(hello_world) - 1);

    hci_usb_init(&hci_usb_callbacks);

    if (board_init_after_tusb) {
        board_init_after_tusb();
    }

    while (true) {
        hci_usb_task();
        led_blinking_task();
    }
}
