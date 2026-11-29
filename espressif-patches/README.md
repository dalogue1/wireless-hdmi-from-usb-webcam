# Patched Espressif libraries (ESP32-S31)

The stock Arduino-ESP32 S31 libraries (`esp32s31-libs/4.0.0`) can't stream a 1080p webcam. These two replace the files of the same name in `esp32s31-libs/4.0.0/lib/`. Both are Espressif code under the Apache-2.0 licence; only the changes listed here were made.

## usb-host/ — `libespressif__usb.a`

Espressif [esp-usb](https://github.com/espressif/esp-usb) `host/usb` component, version 1.6.1.

* `hcd_dwc.c`: sets HCCHAR.EC (transactions per microframe) from the endpoint's `mult`, so high-bandwidth isochronous endpoints (up to 3 packets per microframe) work.
* `CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE` = 4096 (was 256), for webcams' large configuration descriptors.

How it was built: [`usb-host/BUILD.txt`](usb-host/BUILD.txt). In short, the nine `src/*.c` files of `host/usb` 1.6.1 (with the patched `hcd_dwc.c`) compiled with `riscv32-esp-elf-gcc` and the core's `@c_flags`, `@defines`, `@includes`, using a copy of `sdkconfig.h` with the 4096 limit first on the include path, then archived.

## uvc/ — `libespressif__usb_host_uvc.a`

Espressif `usb_host_uvc` component, version 2.6.0.

* `uvc_frame.c`, `uvc_isoc.c`: accept packets without the end-of-header bit, and look at the end-of-frame flag of header-only packets before skipping them.
* `uvc_host.c`: `uvc_payload_cap`, to limit the bandwidth setting asked for.
* `uvc_host.c`, `uvc_isoc.c`: debug counters (`uvc_dbg[]`) and packet samples for the remote's `debug = 1` reports.

Built the same way as the USB host library.
