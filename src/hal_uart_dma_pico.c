/*
 * Copyright (C) 2025 BlueKitchen GmbH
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

#include "hal_uart_dma.h"
#include "board.h"

#include <stdio.h>

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"

static int tx_dma_channel;
static dma_channel_config tx_dma_config;
static int rx_dma_channel;
static dma_channel_config rx_dma_config;

// handlers
static void dummy_handler(void) {}

static void (*rx_done_handler)(void) = dummy_handler;
static void (*tx_done_handler)(void) = dummy_handler;

static void hal_uart_dma_complete(void) {
    uint32_t const interrupts = dma_hw->intr;

    // TX IRQ
    if ((interrupts & (1u << tx_dma_channel)) != 0) {
        // clear IRQ
        dma_hw->ints0 = 1u << tx_dma_channel;
        tx_done_handler();
    }
    // RX IRQ
    if ((interrupts & (1u << rx_dma_channel)) != 0) {
        // clear IRQ
        dma_hw->ints0 = 1u << rx_dma_channel;
        rx_done_handler();
    }
}

static void hal_uart_dma_flush_rx(void) {
    printf("flush_rx\r\n");
    while (uart_is_readable(HAL_UART_ID)) {
        (void)uart_getc(HAL_UART_ID);
    }
}

static void hal_uart_dma_configure_uart_pins(void) {
    // note: UART_FUNCSEL_NUM differs based on pin number
    gpio_set_function(HAL_UART_TX_PIN, UART_FUNCSEL_NUM(HAL_UART_ID, HAL_UART_TX_PIN));
    gpio_set_function(HAL_UART_RX_PIN, UART_FUNCSEL_NUM(HAL_UART_ID, HAL_UART_RX_PIN));
    gpio_set_function(HAL_UART_CTS_PIN, UART_FUNCSEL_NUM(HAL_UART_ID, HAL_UART_CTS_PIN));
    gpio_set_function(HAL_UART_RTS_PIN, UART_FUNCSEL_NUM(HAL_UART_ID, HAL_UART_RTS_PIN));
}

void hal_uart_dma_init(void) {
    printf("hal_uart_dma_init\r\n");

    // Set up our UART with a basic baud rate.
    uart_init(HAL_UART_ID, HAL_UART_BAUD_RATE);

    // Activate UART control.
    hal_uart_dma_configure_uart_pins();

    // Set UART flow control CTS/RTS.
    uart_set_hw_flow(HAL_UART_ID, HAL_UART_FLOW_CONTROL, HAL_UART_FLOW_CONTROL);

    // Set our data format.
    uart_set_format(HAL_UART_ID, HAL_UART_DATA_BITS, HAL_UART_STOP_BITS, HAL_UART_PARITY);

    // Enable the UART FIFOs.
    uart_set_fifo_enabled(HAL_UART_ID, true);

    // Clear UART RX buffer.
    hal_uart_dma_flush_rx();

    // Configure TX DMA Channel.
    tx_dma_channel = dma_claim_unused_channel(true);
    tx_dma_config = dma_channel_get_default_config(tx_dma_channel);                // Default configs
    channel_config_set_transfer_data_size(&tx_dma_config, DMA_SIZE_8);             // 8-bit transfers
    channel_config_set_read_increment(&tx_dma_config, true);                       // yes read incrementing
    channel_config_set_write_increment(&tx_dma_config, false);                     // no write incrementing
    channel_config_set_dreq(&tx_dma_config, uart_get_dreq_num(HAL_UART_ID, true)); // triggered by UART TX requests
    dma_channel_set_write_addr(tx_dma_channel, &uart_get_hw(HAL_UART_ID)->dr, false);
    dma_channel_set_config(tx_dma_channel, &tx_dma_config, false);

    // Configure RX DMA Channel.
    rx_dma_channel = dma_claim_unused_channel(true);
    rx_dma_config = dma_channel_get_default_config(rx_dma_channel);                 // Default configs
    channel_config_set_transfer_data_size(&rx_dma_config, DMA_SIZE_8);              // 8-bit transfers
    channel_config_set_read_increment(&rx_dma_config, false);                       // no read incrementing
    channel_config_set_write_increment(&rx_dma_config, true);                       // yes write incrementing
    channel_config_set_dreq(&rx_dma_config, uart_get_dreq_num(HAL_UART_ID, false)); // triggered by UART RX requests
    dma_channel_set_read_addr(rx_dma_channel, &uart_get_hw(HAL_UART_ID)->dr, false);
    dma_channel_set_config(rx_dma_channel, &rx_dma_config, false);

    // Use IRQ 0 for UART DMA.
    dma_channel_set_irq0_enabled(tx_dma_channel, true);
    dma_channel_set_irq0_enabled(rx_dma_channel, true);
    irq_set_exclusive_handler(DMA_IRQ_0, hal_uart_dma_complete);
    irq_set_enabled(DMA_IRQ_0, true);
}

void hal_uart_dma_dump_config(void) {
    const char *uart_name = HAL_UART_ID == uart0 ? "uart0" : "uart1";
    printf("  UART: %s\r\n", uart_name);
    printf("  Baudrate: %lu\r\n", (unsigned long)HAL_UART_BAUD_RATE);
    printf("  Hardware flow control: %s\r\n", HAL_UART_FLOW_CONTROL ? "enabled" : "disabled");
    printf("  GPIO: TX %u, RX %u, CTS %u, RTS %u\r\n", HAL_UART_TX_PIN, HAL_UART_RX_PIN, HAL_UART_CTS_PIN,
           HAL_UART_RTS_PIN);
}

void hal_uart_dma_set_block_received(void (*callback)(void)) {
    rx_done_handler = callback != NULL ? callback : dummy_handler;
}

void hal_uart_dma_set_block_sent(void (*callback)(void)) {
    tx_done_handler = callback != NULL ? callback : dummy_handler;
}

int hal_uart_dma_set_baud(uint32_t baud) {
    printf("UART DMA set baud %lu\r\n", (unsigned long)baud);
    return (int)uart_set_baudrate(HAL_UART_ID, baud);
}

void hal_uart_dma_send_block(const uint8_t *buffer, uint16_t length) {
    // Set buffer and start.
    dma_channel_set_read_addr(tx_dma_channel, buffer, false);
    dma_channel_set_trans_count(tx_dma_channel, length, true);
}

void hal_uart_dma_receive_block(uint8_t *buffer, uint16_t length) {
    // Set buffer and start.
    dma_channel_set_write_addr(rx_dma_channel, buffer, false);
    dma_channel_set_trans_count(rx_dma_channel, length, true);
}
