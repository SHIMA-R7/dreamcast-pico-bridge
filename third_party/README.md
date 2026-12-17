# Third-party notices

- Pico UART/USB baseline: [Noltari/pico-uart-bridge](https://github.com/Noltari/pico-uart-bridge), commit `4ac734f550b17938d2e8c4d1da2ac844eb7c81e9`, MIT. Copyright 2021 Álvaro Fernández Rojas. Local modifications add the Dreamcast pin assignments, UART receive queue, and PIO/DMA SPI transport. Original file headers are preserved. License: `pico-uart-bridge-LICENSE.md`.
- USB descriptors additionally credit Copyright 2020 Raspberry Pi (Trading) Ltd. and Copyright 2019 Damien P. George, from MicroPython. These notices remain in `firmware/usb-descriptors.c`; MIT terms are reproduced in `pico-uart-bridge-LICENSE.md`.
- [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk), version 2.3.1, used to build the distributed UF2. SDK source is not vendored. License: `pico-sdk-LICENSE.txt` (BSD 3-Clause).
- [TinyUSB](https://github.com/hathach/tinyusb), supplied with that SDK, linked into the UF2. License: `tinyusb-LICENSE.txt` (MIT, Copyright 2018 hathach).
- The ARM GNU toolchain runtime uses Newlib and GCC runtime support. Notices supplied with the build toolchain are included as `newlib-COPYING.txt`, `gcc-COPYING.RUNTIME`, and `gcc-COPYING3`. The compiler itself is not bundled.

[KallistiOS/dcload-serial](https://github.com/KallistiOS/dcload-serial) is an external bootloader dependency, not bundled. The tested local source checkout was `8e3fb2044b237cb7e8e592a55485ec4d047344e1`; the boot disc used was dcload-serial 1.0.6. No dcload CD image is redistributed here.

The Dreamcast GD-ROM BIOS calls are implemented by the console's own firmware. `dreamcast/bios.s` calls those services and does not contain a console BIOS image.
