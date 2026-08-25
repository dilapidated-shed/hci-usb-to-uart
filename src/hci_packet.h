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
 * @title HCI Packet
 */

#ifndef HCI_PACKET_H
#define HCI_PACKET_H

#include <stddef.h>
#include <stdint.h>

#include "fifo.h"

#if defined __cplusplus
extern "C" {
#endif

#define HCI_COMMAND_HEADER_SIZE 3
#define HCI_EVENT_HEADER_SIZE 2
#define HCI_ACL_HEADER_SIZE 4
#define HCI_ISO_HEADER_SIZE 4
#define HCI_SCO_HEADER_SIZE 3

#define HCI_COMMAND_BUFFER_SIZE (HCI_COMMAND_HEADER_SIZE + 255)
#define HCI_EVENT_BUFFER_SIZE (HCI_EVENT_HEADER_SIZE + 255)

#define HCI_ACL_PAYLOAD_SIZE 1021
#define HCI_ACL_BUFFER_SIZE (HCI_ACL_HEADER_SIZE + HCI_ACL_PAYLOAD_SIZE)

#define HCI_ISO_PAYLOAD_SIZE 310
#define HCI_ISO_BUFFER_SIZE (HCI_ISO_HEADER_SIZE + HCI_ISO_PAYLOAD_SIZE)

#define HCI_SCO_BUFFER_SIZE (HCI_SCO_HEADER_SIZE + 255)

typedef enum {
    HCI_PACKET_COMMAND = 0x01,
    HCI_PACKET_ACL = 0x02,
    HCI_PACKET_SCO = 0x03,
    HCI_PACKET_EVENT = 0x04,
    HCI_PACKET_ISO = 0x05,
    HCI_PACKET_TYPE_COUNT = HCI_PACKET_ISO + 1,
} hci_packet_type_t;

/**
 * @brief Generic HCI packet with an H4 pre-buffer and flexible payload.
 *
 * Allocate this packet in storage that reserves at least
 * HCI_PACKET_STORAGE_SIZE(payload_capacity) bytes. The pre-buffer is kept
 * immediately before the payload so an H4 packet can be sent as one DMA
 * block starting at pre_buffer. Initialize capacity with the payload capacity
 * of the backing storage before providing the packet to a transport.
 */
typedef struct {
    fifo_item_t item;
    hci_packet_type_t type;
    uint16_t len;
    uint16_t capacity;
    uint8_t pre_buffer;
    uint8_t payload[];
} hci_packet_t;

/**
 * @brief Fixed-size prefix used only to align hci_packet_t backing storage.
 *
 * Its members match the non-flexible portion of hci_packet_t. A union that
 * includes this type is therefore aligned suitably for an hci_packet_t
 * without requiring C11's _Alignas.
 */
typedef struct {
    fifo_item_t item;
    hci_packet_type_t type;
    uint16_t len;
    uint16_t capacity;
    uint8_t pre_buffer;
} hci_packet_storage_alignment_t;

/** @brief Number of bytes required for a packet with the given payload capacity. */
#define HCI_PACKET_STORAGE_SIZE(payload_capacity) (offsetof(hci_packet_t, payload) + (payload_capacity))

/**
 * @brief Declare fixed-capacity backing storage for an hci_packet_t.
 *
 * Use HCI_PACKET_FROM_STORAGE(name) to obtain the packet pointer. The
 * storage declaration is intentionally separate from hci_packet_t so the
 * packet interface remains independent of its payload capacity.
 */
#define HCI_PACKET_STORAGE(name, payload_capacity)                                                                     \
    union {                                                                                                            \
        hci_packet_storage_alignment_t alignment;                                                                      \
        uint8_t bytes[HCI_PACKET_STORAGE_SIZE(payload_capacity)];                                                      \
    } name

/** @brief Declare a fixed-capacity array of hci_packet_t backing storage. */
#define HCI_PACKET_STORAGE_ARRAY(name, payload_capacity, count)                                                        \
    union {                                                                                                            \
        hci_packet_storage_alignment_t alignment;                                                                      \
        uint8_t bytes[HCI_PACKET_STORAGE_SIZE(payload_capacity)];                                                      \
    } name[count]

/** @brief Get an hci_packet_t pointer from HCI_PACKET_STORAGE backing storage. */
#define HCI_PACKET_FROM_STORAGE(storage) ((hci_packet_t *)(void *)(storage).bytes)

/** @brief Get the HCI header size associated with a packet type. */
uint8_t hci_packet_header_size_for_type(hci_packet_type_t type);

#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
_Static_assert(offsetof(hci_packet_t, payload) == offsetof(hci_packet_t, pre_buffer) + sizeof(uint8_t),
               "H4 pre-buffer must precede the payload");
#endif

#if defined __cplusplus
}
#endif

#endif // HCI_PACKET_H
