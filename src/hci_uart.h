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

/**
 * @title UART HCI Transport
 */

#ifndef HCI_UART_H
#define HCI_UART_H

#include <stdbool.h>

#include "hci_packet.h"

#if defined __cplusplus
extern "C" {
#endif

typedef void (*hci_uart_packet_received_callback_t)(hci_packet_buffer_t *packet,
                                                     void *context);
typedef void (*hci_uart_packet_sent_callback_t)(hci_packet_buffer_t *packet,
                                                 void *context);

typedef struct {
    hci_uart_packet_received_callback_t packet_received;
    hci_uart_packet_sent_callback_t packet_sent;
    void *context;
} hci_uart_callbacks_t;

/**
 * @brief Initialize the UART HCI transport.
 * @param callbacks Transport event callbacks. The callback structure must
 *        remain valid for the lifetime of the transport.
 */
void hci_uart_init(const hci_uart_callbacks_t *callbacks);

/**
 * @brief Provide an empty packet buffer for host-to-controller traffic.
 *
 * Ownership transfers to the UART HCI transport until it invokes
 * packet_received with the filled buffer. Supplying no more buffers pauses
 * reception after the current H4 packet.
 *
 * @param packet Empty packet buffer with its type set to Command, ACL, SCO,
 *        or ISO. The type selects the receive FIFO and packet-buffer capacity.
 */
void hci_uart_add_packet(hci_packet_buffer_t *packet);

/**
 * @brief Send a packet to the Bluetooth host.
 *
 * The transport writes the packet type as the H4 packet indicator before the
 * packet payload. When this function returns true, ownership transfers to the
 * UART HCI transport until it invokes packet_sent. A false return leaves
 * ownership with the caller.
 *
 * @param packet Packet buffer with a Command, Event, ACL, SCO, or ISO packet.
 * @return true if the transport accepted the packet, otherwise false.
 */
bool hci_uart_send_packet(hci_packet_buffer_t *packet);

/**
 * @brief Process UART HCI transport state.
 *
 * Call this function frequently from the main loop.
 */
void hci_uart_task(void);

#if defined __cplusplus
}
#endif

#endif  // HCI_UART_H
