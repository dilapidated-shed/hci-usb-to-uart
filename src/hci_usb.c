/*
 * Copyright (C) 2026 BlueKitchen GmbH
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. Neither the name of the copyright holders nor the names of
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 * 4. Any redistribution, use, or modification is done solely for
 *    personal benefit and not for any commercial purpose or for
 *    monetary gain.
 *
 * THIS SOFTWARE IS PROVIDED BY BLUEKITCHEN GMBH AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
 * FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL BLUEKITCHEN
 * GMBH OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS
 * OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED
 * AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
 * THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 * Please inquire about commercial licensing options at
 * contact@bluekitchen-gmbh.com
 *
 */

#include "hci_usb.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "bsp/board_api.h"
#include "tusb.h"

#define HCI_USB_INVALID_ADDRESS 0xff
#define HCI_USB_CLASS 0xe0
#define HCI_USB_SUBCLASS 0x01
#define HCI_USB_PROTOCOL 0x01

// usb controller info
typedef struct {
    uint8_t event_in_addr;
    uint8_t acl_in_addr;
    uint8_t acl_out_addr;
    uint8_t hci_interface_number;
    tusb_desc_endpoint_t event_in_desc;
    tusb_desc_endpoint_t acl_in_desc;
    tusb_desc_endpoint_t acl_out_desc;
} hci_usb_controller_t;

// per packet type re-assembly
typedef struct {
    hci_packet_t *packet;
    uint16_t expected_len;
} hci_usb_packet_collect_t;

// higher-layer callbacks
static hci_usb_callbacks_t const *hci_usb_callbacks;

// USB Device Descriptor
static tusb_desc_device_t hci_usb_device_descriptor;
static uint8_t hci_usb_configuration_descriptor[CFG_TUH_ENUMERATION_BUFSIZE];

// active usb controller info
static hci_usb_controller_t hci_usb_controller;
static uint8_t hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
static uint8_t hci_usb_daddr = HCI_USB_INVALID_ADDRESS;
static bool hci_usb_initialized;
static bool hci_usb_controller_active;

// Receive buffer pools, indexed by HCI packet type.
static fifo_t hci_usb_rx_fifos[HCI_PACKET_TYPE_COUNT];

// Send buffer queue
static fifo_t hci_usb_tx_fifo;

// Active transfers
static hci_packet_t *hci_usb_event_rx_packet;
static hci_packet_t *hci_usb_acl_rx_packet;
static hci_packet_t *hci_usb_tx_packet;

// USB event and ACL transfers can be split into multiple USB transactions. Retain the first
// receive buffer until its HCI header-defined payload has been collected.
static hci_usb_packet_collect_t hci_usb_event_collect;
static hci_usb_packet_collect_t hci_usb_acl_collect;

static void hci_usb_kick(void);

//--------------------------------------------------------------------+
// Helper
//--------------------------------------------------------------------+

static void hci_usb_dump_controller_interface(void) {
    printf("HCI USB configuration:\n");
    printf("  Command: 0x00\n");
    printf("  Event:   0x%02x (transfer size %u)\n", hci_usb_controller.event_in_addr, tu_edpt_packet_size(&hci_usb_controller.event_in_desc));
    printf("  ACL Out: 0x%02x (transfer size %u)\n", hci_usb_controller.acl_out_addr,  tu_edpt_packet_size(&hci_usb_controller.acl_out_desc));
    printf("  ACL  In: 0x%02x (transfer size %u)\n", hci_usb_controller.acl_in_addr,   tu_edpt_packet_size(&hci_usb_controller.acl_in_desc));
}

//--------------------------------------------------------------------+
// Configuration Descriptor
//--------------------------------------------------------------------+

static void hci_usb_find_endpoints(tusb_desc_configuration_t const *configuration) {
    uint8_t const *descriptor_end = (uint8_t const *)configuration + tu_le16toh(configuration->wTotalLength);
    uint8_t const *descriptor = tu_desc_next(configuration);
    uint8_t interface_number = HCI_USB_INVALID_ADDRESS;
    bool hci_interface = false;

    // Reset endpoint information before parsing the configuration.
    memset(&hci_usb_controller, 0, sizeof(hci_usb_controller));
    hci_usb_controller.hci_interface_number = HCI_USB_INVALID_ADDRESS;

    // Parse each interface and its endpoints.
    while (descriptor < descriptor_end) {
        uint8_t const descriptor_length = tu_desc_len(descriptor);
        if (descriptor_length == 0) {
            break;
        }

        switch (tu_desc_type(descriptor)) {
            case TUSB_DESC_INTERFACE: {
                tusb_desc_interface_t const *interface = (tusb_desc_interface_t const *)descriptor;
                interface_number = interface->bInterfaceNumber;
                hci_interface = interface->bAlternateSetting == 0 && interface->bInterfaceClass == HCI_USB_CLASS &&
                                interface->bInterfaceSubClass == HCI_USB_SUBCLASS &&
                                interface->bInterfaceProtocol == HCI_USB_PROTOCOL;
                if (hci_interface) {
                    hci_usb_controller.hci_interface_number = interface_number;
                }
                break;
            }

            case TUSB_DESC_ENDPOINT: {
                tusb_desc_endpoint_t const *endpoint = (tusb_desc_endpoint_t const *)descriptor;
                if (!hci_interface || interface_number != hci_usb_controller.hci_interface_number) {
                    break;
                }

                // Interrupt IN carries HCI Events.
                if (tu_edpt_dir(endpoint->bEndpointAddress) == TUSB_DIR_IN &&
                    endpoint->bmAttributes.xfer == TUSB_XFER_INTERRUPT) {
                    hci_usb_controller.event_in_addr = endpoint->bEndpointAddress;
                    hci_usb_controller.event_in_desc = *endpoint;
                    // Bulk IN carries HCI ACL data from the controller.
                } else if (tu_edpt_dir(endpoint->bEndpointAddress) == TUSB_DIR_IN &&
                           endpoint->bmAttributes.xfer == TUSB_XFER_BULK) {
                    hci_usb_controller.acl_in_addr = endpoint->bEndpointAddress;
                    hci_usb_controller.acl_in_desc = *endpoint;
                    // Bulk OUT carries HCI ACL data to the controller.
                } else if (tu_edpt_dir(endpoint->bEndpointAddress) == TUSB_DIR_OUT &&
                           endpoint->bmAttributes.xfer == TUSB_XFER_BULK) {
                    hci_usb_controller.acl_out_addr = endpoint->bEndpointAddress;
                    hci_usb_controller.acl_out_desc = *endpoint;
                }
                break;
            }

            default:
                break;
        }
        descriptor = tu_desc_next(descriptor);
    }
}

static bool hci_usb_controller_usable(void) {
    return hci_usb_controller.hci_interface_number != HCI_USB_INVALID_ADDRESS &&
           hci_usb_controller.event_in_addr != 0 && hci_usb_controller.acl_in_addr != 0 &&
           hci_usb_controller.acl_out_addr != 0;
}

static void hci_usb_handle_device_descriptor(tuh_xfer_t *xfer) {
    if (xfer->result != XFER_RESULT_SUCCESS) {
        hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
        return;
    }

    // Get the fixed-size configuration header first; wTotalLength gives the
    // full descriptor size.
    tusb_desc_configuration_t configuration_header;
    if (tuh_descriptor_get_configuration_sync(xfer->daddr, 0, &configuration_header, sizeof(configuration_header)) !=
        XFER_RESULT_SUCCESS) {
        hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
        return;
    }

    uint16_t const configuration_length = tu_le16toh(configuration_header.wTotalLength);
    if (configuration_length < sizeof(configuration_header) ||
        configuration_length > sizeof(hci_usb_configuration_descriptor) ||
        tuh_descriptor_get_configuration_sync(xfer->daddr, 0, hci_usb_configuration_descriptor, configuration_length) !=
            XFER_RESULT_SUCCESS) {
        hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
        return;
    }

    // Fetch only the validated full descriptor length, then detect Bluetooth
    // endpoints belonging to the Bluetooth HCI interface.
    hci_usb_find_endpoints((tusb_desc_configuration_t const *)hci_usb_configuration_descriptor);
    if (!hci_usb_controller_usable() || !tuh_edpt_open(xfer->daddr, &hci_usb_controller.event_in_desc) ||
        !tuh_edpt_open(xfer->daddr, &hci_usb_controller.acl_in_desc) ||
        !tuh_edpt_open(xfer->daddr, &hci_usb_controller.acl_out_desc)) {
        hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
        return;
    }

    // Opened Event and ACL endpoints are now ready for packet buffers.
    hci_usb_daddr = xfer->daddr;
    hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
    hci_usb_controller_active = true;
    hci_usb_callbacks->controller_mounted(hci_usb_callbacks->context);
    hci_usb_kick();

    // Dump config
    hci_usb_dump_controller_interface();
}

//--------------------------------------------------------------------+
// Packet re-assembly
//--------------------------------------------------------------------+

static uint16_t hci_usb_packet_expected_len(hci_packet_type_t type, uint8_t const *header) {
    switch (type) {
        case HCI_PACKET_EVENT:
            return HCI_EVENT_HEADER_SIZE + header[1];
        case HCI_PACKET_ACL:
            return HCI_ACL_HEADER_SIZE + header[2] + ((uint16_t)header[3] << 8);
        default:
            return 0;
    }
}

static void hci_usb_packet_collect_reset(hci_usb_packet_collect_t *collect, hci_packet_type_t type) {
    if (collect->packet != NULL) {
        collect->packet->len = 0;
        fifo_enqueue(&hci_usb_rx_fifos[type], &collect->packet->item);
        collect->packet = NULL;
    }
    collect->expected_len = 0;
}

// Returns true when packet has been retained for collection or passed to packet_received.
// Otherwise, the caller must return packet to its receive pool.
static bool hci_usb_packet_collect_transfer(hci_usb_packet_collect_t *collect, hci_packet_type_t type,
                                            hci_packet_t *packet, uint16_t transfer_len) {
    uint16_t const header_size = hci_packet_header_size_for_type(type);
    hci_packet_t *collect_packet = collect->packet;

    if (collect_packet == NULL) {
        if (transfer_len < header_size) {
            packet->len = transfer_len;
            collect->packet = packet;
            return true;
        }

        uint16_t const expected_len = hci_usb_packet_expected_len(type, packet->payload);
        if (expected_len > packet->capacity) {
            printf("HCI USB: HCI type %u length %u exceeds buffer capacity %u\r\n", type, expected_len,
                   packet->capacity);
            return false;
        }
        if (transfer_len > expected_len) {
            printf("HCI USB: HCI type %u transfer contains more than one packet\r\n", type);
            return false;
        }
        if (transfer_len == expected_len) {
            packet->len = expected_len;
            hci_usb_callbacks->packet_received(packet, hci_usb_callbacks->context);
            return true;
        }

        packet->len = transfer_len;
        collect->packet = packet;
        collect->expected_len = expected_len;
        return true;
    }

    uint16_t offset = 0;
    if (collect_packet->len < header_size) {
        uint16_t const header_bytes_needed = header_size - collect_packet->len;
        uint16_t const bytes_to_copy = header_bytes_needed < transfer_len ? header_bytes_needed : transfer_len;
        memcpy(&collect_packet->payload[collect_packet->len], packet->payload, bytes_to_copy);
        collect_packet->len += bytes_to_copy;
        offset = bytes_to_copy;

        if (collect_packet->len < header_size) {
            return false;
        }

        collect->expected_len = hci_usb_packet_expected_len(type, collect_packet->payload);
        if (collect->expected_len > collect_packet->capacity) {
            printf("HCI USB: HCI type %u length %u exceeds buffer capacity %u\r\n", type, collect->expected_len,
                   collect_packet->capacity);
            hci_usb_packet_collect_reset(collect, type);
            return false;
        }
    }

    uint16_t const bytes_needed = collect->expected_len - collect_packet->len;
    uint16_t const bytes_available = transfer_len - offset;
    if (bytes_available > bytes_needed) {
        printf("HCI USB: HCI type %u transfer contains more than one packet\r\n", type);
        hci_usb_packet_collect_reset(collect, type);
        return false;
    }

    memcpy(&collect_packet->payload[collect_packet->len], &packet->payload[offset], bytes_available);
    collect_packet->len += bytes_available;
    if (collect_packet->len != collect->expected_len) {
        return false;
    }

    collect->packet = NULL;
    collect->expected_len = 0;
    hci_usb_callbacks->packet_received(collect_packet, hci_usb_callbacks->context);
    return false;
}

static void hci_usb_packet_in_transfer_complete(tuh_xfer_t *xfer, hci_packet_type_t type,
                                                hci_usb_packet_collect_t *collect, hci_packet_t **active_packet) {
    hci_packet_t *packet = (hci_packet_t *)xfer->user_data;
    *active_packet = NULL;

    if (xfer->result == XFER_RESULT_SUCCESS && xfer->actual_len != 0 &&
        hci_usb_packet_collect_transfer(collect, type, packet, (uint16_t)xfer->actual_len)) {
        hci_usb_kick();
        return;
    }
    if (xfer->result != XFER_RESULT_SUCCESS) {
        hci_usb_packet_collect_reset(collect, type);
    }

    packet->len = 0;
    fifo_enqueue(&hci_usb_rx_fifos[type], &packet->item);
    hci_usb_kick();
}

static void hci_usb_event_transfer_complete(tuh_xfer_t *xfer) {
    hci_usb_packet_in_transfer_complete(xfer, HCI_PACKET_EVENT, &hci_usb_event_collect, &hci_usb_event_rx_packet);
}

static void hci_usb_acl_in_transfer_complete(tuh_xfer_t *xfer) {
    hci_usb_packet_in_transfer_complete(xfer, HCI_PACKET_ACL, &hci_usb_acl_collect, &hci_usb_acl_rx_packet);
}

static void hci_usb_tx_transfer_complete(tuh_xfer_t *xfer) {
    hci_packet_t *packet = (hci_packet_t *)xfer->user_data;
    hci_usb_tx_packet = NULL;
    hci_usb_status_t status = xfer->result == XFER_RESULT_SUCCESS ? HCI_USB_STATUS_SUCCESS : HCI_USB_STATUS_FAILED;
    hci_usb_callbacks->packet_sent(packet, status, hci_usb_callbacks->context);
    hci_usb_kick();
}

// start incoming transfer for endpoint and packet
static bool hci_usb_start_transfer_rx(uint8_t endpoint_addr, hci_packet_t * packet) {
    uint16_t buffer_len = packet->capacity - packet->len;
    tuh_xfer_t xfer = {
        .daddr = hci_usb_daddr,
        .ep_addr = endpoint_addr,
        .buflen = buffer_len,
        .buffer = &packet->payload[packet->len],
        .complete_cb = hci_usb_event_transfer_complete,
        .user_data = (uintptr_t)packet,
    };
    return tuh_edpt_xfer(&xfer);
}

// start next incoming event transfer if controller ready, no outgoing transfer active and packet buffer available
static void hci_usb_kick_event_rx(void) {
    if (hci_usb_event_rx_packet != NULL) {
        return;
    }
    hci_packet_t *packet = (hci_packet_t *)fifo_dequeue(&hci_usb_rx_fifos[HCI_PACKET_EVENT]);
    if (packet == NULL) {
        return;
    }
    hci_usb_event_rx_packet = packet;
    if (!hci_usb_start_transfer_rx(hci_usb_controller.event_in_addr, packet)) {
        // submit transfer failed, return packet to queue
        hci_usb_event_rx_packet = NULL;
        fifo_enqueue(&hci_usb_rx_fifos[HCI_PACKET_EVENT], &packet->item);
    }
}

// start next incoming acl transfer if controller ready, no outgoing transfer active and packet buffer available
static void hci_usb_kick_acl_rx(void) {
    if (hci_usb_acl_rx_packet != NULL) {
        return;
    }
    hci_packet_t *packet = (hci_packet_t *)fifo_dequeue(&hci_usb_rx_fifos[HCI_PACKET_ACL]);
    if (packet == NULL) {
        return;
    }
    hci_usb_acl_rx_packet = packet;
    if (!hci_usb_start_transfer_rx(hci_usb_controller.acl_in_addr, packet)) {
        // submit transfer failed, return packet to queue
        hci_usb_acl_rx_packet = NULL;
        fifo_enqueue(&hci_usb_rx_fifos[HCI_PACKET_ACL], &packet->item);
    }
}

// start next outgoing transfer if no outgoing transfer active and next packet ready
static void hci_usb_kick_tx(void) {
    if (hci_usb_tx_packet != NULL) {
        return;
    }

    hci_packet_t *packet = (hci_packet_t *)fifo_dequeue(&hci_usb_tx_fifo);
    if (packet == NULL) {
        return;
    }

    hci_usb_tx_packet = packet;
    switch (packet->type) {
        case HCI_PACKET_COMMAND: {
            static tusb_control_request_t request;
            request.bmRequestType_bit.recipient = TUSB_REQ_RCPT_INTERFACE;
            request.bmRequestType_bit.type = TUSB_REQ_TYPE_CLASS;
            request.bmRequestType_bit.direction = TUSB_DIR_OUT;
            request.bRequest = 0;
            request.wValue = 0;
            request.wIndex = hci_usb_controller.hci_interface_number;
            request.wLength = packet->len;

            tuh_xfer_t xfer = {
                .daddr = hci_usb_daddr,
                .ep_addr = 0,
                .setup = &request,
                .buffer = packet->payload,
                .complete_cb = hci_usb_tx_transfer_complete,
                .user_data = (uintptr_t)packet,
            };
            if (tuh_control_xfer(&xfer)) {
                return;
            }
            break;
        }

        case HCI_PACKET_ACL: {
            tuh_xfer_t xfer = {
                .daddr = hci_usb_daddr,
                .ep_addr = hci_usb_controller.acl_out_addr,
                .buflen = packet->len,
                .buffer = packet->payload,
                .complete_cb = hci_usb_tx_transfer_complete,
                .user_data = (uintptr_t)packet,
            };
            if (tuh_edpt_xfer(&xfer)) {
                return;
            }
            break;
        }

        default:
            break;
    }

    hci_usb_tx_packet = NULL;
    hci_usb_status_t status = HCI_USB_STATUS_FAILED;
    hci_usb_callbacks->packet_sent(packet, status, hci_usb_callbacks->context);
}

// start new incoming and outgoing transfers
static void hci_usb_kick(void) {
    if (!hci_usb_controller_active) {
        return;
    }

    hci_usb_kick_event_rx();
    hci_usb_kick_acl_rx();
    hci_usb_kick_tx();
}

void hci_usb_init(const hci_usb_callbacks_t *callbacks) {
    hci_usb_initialized = false;
    if (callbacks == NULL || callbacks->controller_mounted == NULL || callbacks->controller_unmounted == NULL ||
        callbacks->packet_received == NULL || callbacks->packet_sent == NULL) {
        printf("HCI USB callbacks are incomplete\r\n");
        return;
    }

    hci_usb_callbacks = callbacks;
    hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
    hci_usb_daddr = HCI_USB_INVALID_ADDRESS;
    hci_usb_controller_active = false;

    for (uint8_t type = HCI_PACKET_COMMAND; type < HCI_PACKET_TYPE_COUNT; type++) {
        fifo_init(&hci_usb_rx_fifos[type]);
    }
    fifo_init(&hci_usb_tx_fifo);

    hci_usb_event_rx_packet = NULL;
    hci_usb_acl_rx_packet = NULL;
    hci_usb_tx_packet = NULL;
    hci_usb_packet_collect_reset(&hci_usb_event_collect, HCI_PACKET_EVENT);
    hci_usb_packet_collect_reset(&hci_usb_acl_collect, HCI_PACKET_ACL);

    tusb_rhport_init_t const rh_init = {
        .role = TUSB_ROLE_HOST,
        .speed = TUH_OPT_HIGH_SPEED ? TUSB_SPEED_HIGH : TUSB_SPEED_FULL,
    };
    if (!tusb_init(BOARD_TUH_RHPORT, &rh_init)) {
        printf("Failed to initialize USB host\r\n");
        return;
    }
    hci_usb_initialized = true;
}

void hci_usb_add_packet(hci_packet_t *packet) {
    if (!hci_usb_initialized || packet == NULL || packet->capacity == 0) {
        return;
    }
    hci_packet_type_t type = packet->type;
    if (type < HCI_PACKET_ACL || type >= HCI_PACKET_TYPE_COUNT) {
        return;
    }

    packet->len = 0;
    fifo_enqueue(&hci_usb_rx_fifos[type], &packet->item);
    hci_usb_kick();
}

bool hci_usb_send_packet(hci_packet_t *packet) {
    if (!hci_usb_initialized || !hci_usb_controller_active || packet == NULL || packet->capacity == 0 ||
        packet->len > packet->capacity) {
        return false;
    }

    switch (packet->type) {
        case HCI_PACKET_COMMAND:
        case HCI_PACKET_ACL:
            break;
        case HCI_PACKET_EVENT:
        case HCI_PACKET_ISO:
        case HCI_PACKET_SCO:
        default:
            return false;
    }

    fifo_enqueue(&hci_usb_tx_fifo, &packet->item);
    hci_usb_kick();
    return true;
}

void hci_usb_task(void) {
    if (!hci_usb_initialized) {
        return;
    }
    // TinyUSB host task.
    tuh_task();

    // Try to restart transfer that failed earlier unexpectedly
    hci_usb_kick();
}

// Invoked when a device is mounted (configured).
void tuh_mount_cb(uint8_t daddr) {
    if (!hci_usb_initialized) {
        return;
    }
    if (hci_usb_controller_active || hci_usb_candidate_daddr != HCI_USB_INVALID_ADDRESS) {
        return;
    }

    // Get the device descriptor before requesting the configuration.
    hci_usb_candidate_daddr = daddr;
    if (!tuh_descriptor_get_device(daddr, &hci_usb_device_descriptor, sizeof(hci_usb_device_descriptor),
                                   hci_usb_handle_device_descriptor, 0)) {
        hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
    }
}

// Invoked when a device is unmounted (bus reset or unplugged).
void tuh_umount_cb(uint8_t daddr) {
    if (daddr == hci_usb_candidate_daddr) {
        hci_usb_candidate_daddr = HCI_USB_INVALID_ADDRESS;
    }
    if (daddr != hci_usb_daddr) {
        return;
    }

    hci_usb_controller_active = false;
    hci_usb_daddr = HCI_USB_INVALID_ADDRESS;
    hci_usb_packet_collect_reset(&hci_usb_event_collect, HCI_PACKET_EVENT);
    hci_usb_packet_collect_reset(&hci_usb_acl_collect, HCI_PACKET_ACL);

    if (hci_usb_event_rx_packet != NULL) {
        fifo_enqueue(&hci_usb_rx_fifos[HCI_PACKET_EVENT], &hci_usb_event_rx_packet->item);
        hci_usb_event_rx_packet = NULL;
    }
    if (hci_usb_acl_rx_packet != NULL) {
        fifo_enqueue(&hci_usb_rx_fifos[HCI_PACKET_ACL], &hci_usb_acl_rx_packet->item);
        hci_usb_acl_rx_packet = NULL;
    }
    if (hci_usb_tx_packet != NULL) {
        hci_packet_t *packet = hci_usb_tx_packet;
        hci_usb_status_t status = HCI_USB_STATUS_CANCELLED;
        hci_usb_callbacks->packet_sent(packet, status, hci_usb_callbacks->context);
        hci_usb_tx_packet = NULL;
    }
    hci_packet_t *packet;
    while ((packet = (hci_packet_t *)fifo_dequeue(&hci_usb_tx_fifo)) != NULL) {
        hci_usb_status_t status = HCI_USB_STATUS_CANCELLED;
        hci_usb_callbacks->packet_sent(packet, status, hci_usb_callbacks->context);
    }

    hci_usb_callbacks->controller_unmounted(hci_usb_callbacks->context);
}
