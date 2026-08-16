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

/*
 * HCI Transport API implementation for the H4 protocol over UART.
 *
 * The H4 parser is based on BTstack's hci_transport_h4.c. It reads the packet
 * type first, then takes a matching packet buffer from the corresponding FIFO
 * before receiving the HCI header and payload.
 */

#include "hci_uart.h"

#include <stddef.h>
#include <stdio.h>

#include "fifo.h"
#include "hal_uart_dma.h"

typedef enum {
    HCI_UART_RX_W4_PACKET_TYPE,
    HCI_UART_RX_W4_HEADER,
    HCI_UART_RX_W4_PACKET_BUFFER,
    HCI_UART_RX_W4_PAYLOAD,
} hci_uart_rx_state_t;

typedef enum {
    HCI_UART_TX_IDLE,
    HCI_UART_TX_W4_PACKET_SENT,
} hci_uart_tx_state_t;

static hci_uart_callbacks_t const *hci_uart_callbacks;
static bool hci_uart_initialized;

// Receive packet pools, selected by the H4 packet type.
static fifo_t hci_uart_command_rx_fifo;
static fifo_t hci_uart_acl_rx_fifo;
static fifo_t hci_uart_iso_rx_fifo;
static fifo_t hci_uart_sco_rx_fifo;

// Send packets share one FIFO to preserve their order.
static fifo_t hci_uart_tx_fifo;

// H4 parser for incoming packets
static hci_uart_rx_state_t hci_uart_rx_state;
static hci_packet_buffer_t *hci_uart_rx_packet;
static uint8_t hci_uart_rx_type;
static uint16_t hci_uart_rx_header_size;
static uint8_t hci_uart_rx_header[HCI_ACL_HEADER_SIZE];
static volatile bool hci_uart_rx_block_received;
static bool hci_uart_rx_active;

// Transmit logic
static hci_uart_tx_state_t hci_uart_tx_state;
static hci_packet_buffer_t *hci_uart_tx_packet;
static volatile bool hci_uart_tx_block_sent;

static void hci_uart_kick(void);

static fifo_t *hci_uart_rx_fifo_for_type(hci_packet_type_t type)
{
    switch (type) {
        case HCI_PACKET_COMMAND:
            return &hci_uart_command_rx_fifo;
        case HCI_PACKET_ACL:
            return &hci_uart_acl_rx_fifo;
        case HCI_PACKET_ISO:
            return &hci_uart_iso_rx_fifo;
        case HCI_PACKET_SCO:
            return &hci_uart_sco_rx_fifo;
        default:
            return NULL;
    }
}

static uint8_t *hci_uart_packet_payload(hci_packet_buffer_t *packet)
{
    switch (packet->type) {
        case HCI_PACKET_COMMAND:
            return &((hci_command_packet_t *) packet)->payload[0];
        case HCI_PACKET_EVENT:
            return &((hci_event_packet_t *) packet)->payload[0];
        case HCI_PACKET_ACL:
            return &((hci_acl_packet_t *) packet)->payload[0];
        case HCI_PACKET_ISO:
            return &((hci_iso_packet_t *) packet)->payload[0];
        case HCI_PACKET_SCO:
            return &((hci_sco_packet_t *) packet)->payload[0];
        default:
            return NULL;
    }
}

static uint16_t hci_uart_header_size_for_type(hci_packet_type_t type)
{
    switch (type) {
        case HCI_PACKET_COMMAND:
            return HCI_COMMAND_HEADER_SIZE;
        case HCI_PACKET_ACL:
            return HCI_ACL_HEADER_SIZE;
        case HCI_PACKET_ISO:
            return HCI_ISO_HEADER_SIZE;
        case HCI_PACKET_SCO:
            return HCI_SCO_HEADER_SIZE;
        default:
            return 0;
    }
}

static uint16_t hci_uart_payload_size(hci_packet_buffer_t *packet)
{
    uint8_t const *payload = hci_uart_rx_header;

    switch (packet->type) {
        case HCI_PACKET_COMMAND:
            return payload[2];
        case HCI_PACKET_ACL:
            return (uint16_t) payload[2] | ((uint16_t) payload[3] << 8);
        case HCI_PACKET_ISO:
            return ((uint16_t) payload[2] | ((uint16_t) payload[3] << 8)) & 0x3fffu;
        case HCI_PACKET_SCO:
            return payload[2];
        default:
            return 0;
    }
}

static bool hci_uart_payload_size_valid(hci_packet_buffer_t *packet, uint16_t payload_size)
{
    switch (packet->type) {
        case HCI_PACKET_COMMAND:
            return payload_size <= HCI_COMMAND_BUFFER_SIZE - HCI_COMMAND_HEADER_SIZE;
        case HCI_PACKET_ACL:
            return payload_size <= HCI_ACL_BUFFER_SIZE - HCI_ACL_HEADER_SIZE;
        case HCI_PACKET_ISO:
            return payload_size <= HCI_ISO_BUFFER_SIZE - HCI_ISO_HEADER_SIZE;
        case HCI_PACKET_SCO:
            return payload_size <= HCI_SCO_BUFFER_SIZE - HCI_SCO_HEADER_SIZE;
        default:
            return false;
    }
}

static void hci_uart_block_received(void)
{
    hci_uart_rx_block_received = true;
}

static void hci_uart_block_sent(void)
{
    hci_uart_tx_block_sent = true;
}

static void hci_uart_reset_rx_state(void)
{
    hci_uart_rx_state = HCI_UART_RX_W4_PACKET_TYPE;
    hci_uart_rx_packet = NULL;
    hci_uart_rx_header_size = 0;
}

static void hci_uart_deliver_rx_packet(void)
{
    hci_packet_buffer_t *packet = hci_uart_rx_packet;
    packet->len = hci_uart_rx_header_size + hci_uart_payload_size(packet);
    hci_uart_reset_rx_state();
    hci_uart_callbacks->packet_received(packet, hci_uart_callbacks->context);
}

static void hci_uart_prepare_rx_packet(void)
{
    fifo_t *fifo = hci_uart_rx_fifo_for_type((hci_packet_type_t) hci_uart_rx_type);
    hci_uart_rx_packet = (hci_packet_buffer_t *) fifo_dequeue(fifo);
    if (hci_uart_rx_packet == NULL) {
        return;
    }

    uint8_t *payload = hci_uart_packet_payload(hci_uart_rx_packet);
    for (uint16_t i = 0; i < hci_uart_rx_header_size; i++) {
        payload[i] = hci_uart_rx_header[i];
    }

    uint16_t const payload_size = hci_uart_payload_size(hci_uart_rx_packet);
    if (!hci_uart_payload_size_valid(hci_uart_rx_packet, payload_size)) {
        printf("HCI UART: invalid H4 payload length %u\r\n", payload_size);
        fifo_enqueue(fifo, &hci_uart_rx_packet->item);
        hci_uart_reset_rx_state();
        return;
    }

    hci_uart_rx_state = HCI_UART_RX_W4_PAYLOAD;
    if (payload_size == 0) {
        hci_uart_deliver_rx_packet();
    }
}

static void hci_uart_kick_rx(void)
{
    if (hci_uart_rx_active) {
        return;
    }

    switch (hci_uart_rx_state) {
        case HCI_UART_RX_W4_PACKET_TYPE:
            hci_uart_rx_active = true;
            hal_uart_dma_receive_block(&hci_uart_rx_type, sizeof(hci_uart_rx_type));
            break;

        case HCI_UART_RX_W4_HEADER:
            hci_uart_rx_active = true;
            hal_uart_dma_receive_block(hci_uart_rx_header, hci_uart_rx_header_size);
            break;

        case HCI_UART_RX_W4_PAYLOAD: {
            uint8_t *payload = hci_uart_packet_payload(hci_uart_rx_packet);
            hci_uart_rx_active = true;
            hal_uart_dma_receive_block(&payload[hci_uart_rx_header_size],
                                       hci_uart_payload_size(hci_uart_rx_packet));
            break;
        }

        default:
            break;
    }
}

static void hci_uart_kick_tx(void)
{
    if (hci_uart_tx_state != HCI_UART_TX_IDLE) {
        return;
    }

    hci_uart_tx_packet = (hci_packet_buffer_t *) fifo_dequeue(&hci_uart_tx_fifo);
    if (hci_uart_tx_packet == NULL) {
        return;
    }

    hci_uart_tx_state = HCI_UART_TX_W4_PACKET_SENT;
    switch (hci_uart_tx_packet->type) {
        case HCI_PACKET_COMMAND: {
            hci_command_packet_t *hci_command = (hci_command_packet_t *) hci_uart_tx_packet;
            hci_command->pre_buffer = HCI_PACKET_COMMAND;
            hal_uart_dma_send_block(&hci_command->pre_buffer, hci_command->packet.len + 1);
            return;
        }

        case HCI_PACKET_EVENT: {
            hci_event_packet_t *hci_event = (hci_event_packet_t *) hci_uart_tx_packet;
            hci_event->pre_buffer = HCI_PACKET_EVENT;
            hal_uart_dma_send_block(&hci_event->pre_buffer, hci_event->packet.len + 1);
            return;
        }

        case HCI_PACKET_ACL: {
            hci_acl_packet_t *hci_acl = (hci_acl_packet_t *) hci_uart_tx_packet;
            hci_acl->pre_buffer = HCI_PACKET_ACL;
            hal_uart_dma_send_block(&hci_acl->pre_buffer, hci_acl->packet.len + 1);
            return;
        }

        case HCI_PACKET_ISO: {
            hci_iso_packet_t *hci_iso = (hci_iso_packet_t *) hci_uart_tx_packet;
            hci_iso->pre_buffer = HCI_PACKET_ISO;
            hal_uart_dma_send_block(&hci_iso->pre_buffer, hci_iso->packet.len + 1);
            return;
        }

        case HCI_PACKET_SCO: {
            hci_sco_packet_t *hci_sco = (hci_sco_packet_t *) hci_uart_tx_packet;
            hci_sco->pre_buffer = HCI_PACKET_SCO;
            hal_uart_dma_send_block(&hci_sco->pre_buffer, hci_sco->packet.len + 1);
            return;
        }

        default:
            hci_uart_tx_packet = NULL;
            hci_uart_tx_state = HCI_UART_TX_IDLE;
            return;
    }
}

static void hci_uart_kick(void)
{
    hci_uart_kick_rx();
    hci_uart_kick_tx();
}

static void hci_uart_handle_rx_block(void)
{
    hci_uart_rx_active = false;

    switch (hci_uart_rx_state) {
        case HCI_UART_RX_W4_PACKET_TYPE: {
            fifo_t *fifo = hci_uart_rx_fifo_for_type((hci_packet_type_t) hci_uart_rx_type);
            if (fifo == NULL) {
                printf("HCI UART: invalid H4 packet type 0x%02x\r\n", hci_uart_rx_type);
                break;
            }

            hci_uart_rx_header_size = hci_uart_header_size_for_type((hci_packet_type_t) hci_uart_rx_type);
            hci_uart_rx_state = HCI_UART_RX_W4_HEADER;
            return;
        }

        case HCI_UART_RX_W4_HEADER:
            hci_uart_rx_state = HCI_UART_RX_W4_PACKET_BUFFER;
            hci_uart_prepare_rx_packet();
            return;

        case HCI_UART_RX_W4_PAYLOAD:
            hci_uart_deliver_rx_packet();
            return;

        default:
            break;
    }

    hci_uart_reset_rx_state();
}

static void hci_uart_handle_tx_block(void)
{
    switch (hci_uart_tx_state) {
        case HCI_UART_TX_W4_PACKET_SENT: {
            hci_packet_buffer_t *packet = hci_uart_tx_packet;
            hci_uart_tx_packet = NULL;
            hci_uart_tx_state = HCI_UART_TX_IDLE;
            hci_uart_callbacks->packet_sent(packet, hci_uart_callbacks->context);
            return;
        }

        default:
            break;
    }
}

void hci_uart_init(const hci_uart_callbacks_t *callbacks)
{
    if (callbacks == NULL || callbacks->packet_received == NULL ||
        callbacks->packet_sent == NULL) {
        printf("HCI UART: all callbacks must be set\r\n");
        return;
    }

    hci_uart_callbacks = callbacks;
    hci_uart_initialized = true;
    fifo_init(&hci_uart_command_rx_fifo);
    fifo_init(&hci_uart_acl_rx_fifo);
    fifo_init(&hci_uart_iso_rx_fifo);
    fifo_init(&hci_uart_sco_rx_fifo);
    fifo_init(&hci_uart_tx_fifo);
    hci_uart_reset_rx_state();
    hci_uart_rx_block_received = false;
    hci_uart_rx_active = false;
    hci_uart_tx_state = HCI_UART_TX_IDLE;
    hci_uart_tx_packet = NULL;
    hci_uart_tx_block_sent = false;

    hal_uart_dma_init();
    hal_uart_dma_set_block_received(hci_uart_block_received);
    hal_uart_dma_set_block_sent(hci_uart_block_sent);
    hci_uart_kick();
}

void hci_uart_add_packet(hci_packet_buffer_t *packet)
{
    if (!hci_uart_initialized || packet == NULL) {
        return;
    }

    fifo_t *fifo = hci_uart_rx_fifo_for_type(packet->type);
    if (fifo == NULL) {
        return;
    }

    packet->len = 0;
    fifo_enqueue(fifo, &packet->item);

    // A header may already have been received while its FIFO was empty.
    if (hci_uart_rx_state == HCI_UART_RX_W4_PACKET_BUFFER && hci_uart_rx_packet == NULL &&
        packet->type == (hci_packet_type_t) hci_uart_rx_type) {
        hci_uart_prepare_rx_packet();
    }
    hci_uart_kick();
}

bool hci_uart_send_packet(hci_packet_buffer_t *packet)
{
    if (!hci_uart_initialized || packet == NULL ||
        hci_uart_packet_payload(packet) == NULL) {
        return false;
    }

    fifo_enqueue(&hci_uart_tx_fifo, &packet->item);
    hci_uart_kick();
    return true;
}

void hci_uart_task(void)
{
    if (!hci_uart_initialized) {
        return;
    }

    if (hci_uart_rx_block_received) {
        hci_uart_rx_block_received = false;
        hci_uart_handle_rx_block();
    }
    if (hci_uart_tx_block_sent) {
        hci_uart_tx_block_sent = false;
        hci_uart_handle_tx_block();
    }
    hci_uart_kick();
}
