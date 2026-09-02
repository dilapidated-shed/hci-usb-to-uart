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

### TinyUSB version and RP2040 USB-host patch

For reliable unplug/re-plug handling, use TinyUSB **v0.21.0** at commit
`dae3f9a366bfcddbf9dcf1b48d7500286a849539` and apply
[`patches/tinyusb-0.21.0-rp2040-host-unplug-replug.patch`](patches/tinyusb-0.21.0-rp2040-host-unplug-replug.patch)
to that TinyUSB checkout:

```sh
git -C /path/to/tinyusb checkout 0.21.0
git -C /path/to/tinyusb apply /path/to/hci-usb-to-uart/patches/tinyusb-0.21.0-rp2040-host-unplug-replug.patch
cmake -S . -B build-pico -G Ninja -DPICO_BOARD=pico \
    -DPICO_TINYUSB_PATH=/path/to/tinyusb
cmake --build build-pico
```

The patch clears stale RP2040 host-controller DPRAM state when a device is
removed and before reusing the shared non-interrupt endpoint. It is adapted
from TinyUSB commits `93ff3daa1` and `9ac343a04`. As of 2026-09-01, neither
correction is present in TinyUSB `master`, so using a newer GitHub checkout by
itself is not sufficient. Do not apply this version-pinned patch blindly to a
future TinyUSB revision; drop or refresh it once an upstream fix is available.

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
