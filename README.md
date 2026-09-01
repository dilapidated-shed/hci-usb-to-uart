# HCI USB-to-UART bridge for RP2040

This firmware turns an RP2040 into a Bluetooth HCI transport bridge. It acts
as a USB host for one USB Bluetooth controller and exposes that controller as
an H4 UART transport for a host running BTstack or another HCI stack.

The bridge forwards HCI Command, Event, and ACL packets. UART0 uses pins
GP0–GP3, 3,000,000 baud, 8-N-1, and RTS/CTS hardware flow control. The pin
and UART configuration is in [`src/board.h`](src/board.h).

## Prerequisites

- Pico SDK, with `PICO_SDK_PATH` set to its checkout.
- CMake, Ninja, and the ARM GNU toolchain.
- An RP2040 board connected as a USB host to a USB Bluetooth controller.
- A UART connection between the RP2040 and the HCI host.

## Build

Configure and build the bridge:

```sh
cmake -S . -B build-pico -G Ninja -DPICO_BOARD=pico
cmake --build build-pico
```

The generated firmware is `build-pico/hci-usb-to-uart.uf2`. Put the RP2040
into BOOTSEL mode and copy this file to its USB mass-storage device, or use
your preferred debugger/programmer.

If the SDK is not already configured in the environment, pass its location at
configure time:

```sh
cmake -S . -B build-pico -G Ninja \
    -DPICO_SDK_PATH=/path/to/pico-sdk \
    -DPICO_BOARD=pico
```

## SCO support

SCO is not supported in this release. It uses USB isochronous endpoints, which
are not yet fully supported by TinyUSB v0.21 on the RP2040 USB host. The
bridge therefore only operates the controller's Event and ACL endpoints.

## Debug output

`ENABLE_HCI_DUMP` in [`src/main.c`](src/main.c) prints HCI packets to the
configured standard output. The firmware also reports Bluetooth-controller
mount/unmount events and its UART configuration at startup.
