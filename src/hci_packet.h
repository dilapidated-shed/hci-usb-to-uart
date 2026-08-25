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
} hci_packet_type_t;

typedef struct {
    fifo_item_t item;
    hci_packet_type_t type;
    uint16_t len;
} hci_packet_buffer_t;

/**
 * @brief Generic HCI packet with an H4 pre-buffer and flexible payload.
 *
 * Allocate this packet in storage that reserves at least
 * HCI_PACKET_STORAGE_SIZE(payload_capacity) bytes. The pre-buffer is kept
 * immediately before the payload so an H4 packet can be sent as one DMA
 * block starting at pre_buffer.
 */
typedef struct {
    fifo_item_t item;
    hci_packet_type_t type;
    uint16_t len;
    uint8_t pre_buffer;
    uint8_t payload[];
} hci_packet_t;

/** @brief Number of bytes required for a packet with the given payload capacity. */
#define HCI_PACKET_STORAGE_SIZE(payload_capacity) (offsetof(hci_packet_t, payload) + (payload_capacity))

/**
 * @brief Declare aligned fixed-capacity backing storage for an hci_packet_t.
 *
 * Use HCI_PACKET_FROM_STORAGE(name) to obtain the packet pointer. The
 * storage declaration is intentionally separate from hci_packet_t so the
 * packet interface remains independent of its payload capacity.
 */
#if defined(__cplusplus)
#define HCI_PACKET_STORAGE(name, payload_capacity)                                                                     \
    alignas(hci_packet_t) uint8_t name[HCI_PACKET_STORAGE_SIZE(payload_capacity)]
#else
#define HCI_PACKET_STORAGE(name, payload_capacity)                                                                     \
    _Alignas(hci_packet_t) uint8_t name[HCI_PACKET_STORAGE_SIZE(payload_capacity)]
#endif

/** @brief Get an hci_packet_t pointer from HCI_PACKET_STORAGE backing storage. */
#define HCI_PACKET_FROM_STORAGE(storage) ((hci_packet_t *)(void *)(storage))

typedef struct {
    hci_packet_buffer_t packet;
    uint8_t pre_buffer;
    uint8_t payload[HCI_COMMAND_BUFFER_SIZE];
} hci_command_packet_t;

typedef struct {
    hci_packet_buffer_t packet;
    uint8_t pre_buffer;
    uint8_t payload[HCI_EVENT_BUFFER_SIZE];
} hci_event_packet_t;

typedef struct {
    hci_packet_buffer_t packet;
    uint8_t pre_buffer;
    uint8_t payload[HCI_ACL_BUFFER_SIZE];
} hci_acl_packet_t;

typedef struct {
    hci_packet_buffer_t packet;
    uint8_t pre_buffer;
    uint8_t payload[HCI_ISO_BUFFER_SIZE];
} hci_iso_packet_t;

typedef struct {
    hci_packet_buffer_t packet;
    uint8_t pre_buffer;
    uint8_t payload[HCI_SCO_BUFFER_SIZE];
} hci_sco_packet_t;

/**
 * @brief Get the payload storage for a packet buffer.
 *
 * This compatibility helper hides the current type-specific backing storage.
 * It will remain the access boundary while packet storage is migrated to the
 * flexible-array hci_packet_t representation.
 */
static inline uint8_t *hci_packet_payload(hci_packet_buffer_t *packet) {
    switch (packet->type) {
    case HCI_PACKET_COMMAND:
        return &((hci_command_packet_t *)packet)->payload[0];
    case HCI_PACKET_EVENT:
        return &((hci_event_packet_t *)packet)->payload[0];
    case HCI_PACKET_ACL:
        return &((hci_acl_packet_t *)packet)->payload[0];
    case HCI_PACKET_ISO:
        return &((hci_iso_packet_t *)packet)->payload[0];
    case HCI_PACKET_SCO:
        return &((hci_sco_packet_t *)packet)->payload[0];
    default:
        return NULL;
    }
}

/** @brief Get a read-only payload pointer for a packet buffer. */
static inline uint8_t const *hci_packet_payload_const(hci_packet_buffer_t const *packet) {
    switch (packet->type) {
    case HCI_PACKET_COMMAND:
        return &((hci_command_packet_t const *)packet)->payload[0];
    case HCI_PACKET_EVENT:
        return &((hci_event_packet_t const *)packet)->payload[0];
    case HCI_PACKET_ACL:
        return &((hci_acl_packet_t const *)packet)->payload[0];
    case HCI_PACKET_ISO:
        return &((hci_iso_packet_t const *)packet)->payload[0];
    case HCI_PACKET_SCO:
        return &((hci_sco_packet_t const *)packet)->payload[0];
    default:
        return NULL;
    }
}

/** @brief Get the H4 packet-indicator storage immediately before the payload. */
static inline uint8_t *hci_packet_pre_buffer(hci_packet_buffer_t *packet) {
    switch (packet->type) {
    case HCI_PACKET_COMMAND:
        return &((hci_command_packet_t *)packet)->pre_buffer;
    case HCI_PACKET_EVENT:
        return &((hci_event_packet_t *)packet)->pre_buffer;
    case HCI_PACKET_ACL:
        return &((hci_acl_packet_t *)packet)->pre_buffer;
    case HCI_PACKET_ISO:
        return &((hci_iso_packet_t *)packet)->pre_buffer;
    case HCI_PACKET_SCO:
        return &((hci_sco_packet_t *)packet)->pre_buffer;
    default:
        return NULL;
    }
}

/** @brief Get the payload capacity associated with a packet type. */
static inline uint16_t hci_packet_capacity_for_type(hci_packet_type_t type) {
    switch (type) {
    case HCI_PACKET_COMMAND:
        return HCI_COMMAND_BUFFER_SIZE;
    case HCI_PACKET_EVENT:
        return HCI_EVENT_BUFFER_SIZE;
    case HCI_PACKET_ACL:
        return HCI_ACL_BUFFER_SIZE;
    case HCI_PACKET_ISO:
        return HCI_ISO_BUFFER_SIZE;
    case HCI_PACKET_SCO:
        return HCI_SCO_BUFFER_SIZE;
    default:
        return 0;
    }
}

/** @brief Get the payload capacity associated with a legacy packet buffer. */
static inline uint16_t hci_packet_capacity(hci_packet_buffer_t const *packet) {
    return hci_packet_capacity_for_type(packet->type);
}

#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
_Static_assert(offsetof(hci_packet_t, payload) == offsetof(hci_packet_t, pre_buffer) + sizeof(uint8_t),
               "H4 pre-buffer must precede the payload");
_Static_assert(offsetof(hci_command_packet_t, payload) == offsetof(hci_command_packet_t, pre_buffer) + sizeof(uint8_t),
               "Command H4 pre-buffer must precede the payload");
_Static_assert(offsetof(hci_event_packet_t, payload) == offsetof(hci_event_packet_t, pre_buffer) + sizeof(uint8_t),
               "Event H4 pre-buffer must precede the payload");
_Static_assert(offsetof(hci_acl_packet_t, payload) == offsetof(hci_acl_packet_t, pre_buffer) + sizeof(uint8_t),
               "ACL H4 pre-buffer must precede the payload");
_Static_assert(offsetof(hci_iso_packet_t, payload) == offsetof(hci_iso_packet_t, pre_buffer) + sizeof(uint8_t),
               "ISO H4 pre-buffer must precede the payload");
_Static_assert(offsetof(hci_sco_packet_t, payload) == offsetof(hci_sco_packet_t, pre_buffer) + sizeof(uint8_t),
               "SCO H4 pre-buffer must precede the payload");
#endif

#if defined __cplusplus
}
#endif

#endif // HCI_PACKET_H
