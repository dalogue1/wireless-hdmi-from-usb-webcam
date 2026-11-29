# Flashing the remote

[← Back to the main page](../README.md)

Prebuilt images are in [`firmware/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/firmware) ([checksums](../firmware/SHA256SUMS)):

| File | Flash at | Use |
|:---|:---|:---|
| `…-remote-s31-<version>-full.bin` | `0x0` | First install or start over. **Resets** `CONFIG.TXT` to the defaults. |
| `…-remote-s31-<version>-update.bin` | `0x10000` | Update: the program only. **Keeps** `CONFIG.TXT`. |
| `…-remote-xiao-sense-<version>-full.bin` | `0x0` | [XIAO ESP32S3 Sense](xiao-sense.md) remote |

## ESP32-S31: in the browser

The project's one-click [web flasher](../flash/) can't flash the S31 yet: it uses ESP Web Tools, whose flashing library doesn't know the S31 yet. Espressif's own browser flasher does:

1. Download the `full.bin` (or `update.bin`) from [`firmware/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/firmware).
2. Plug the S31's **UART** USB-C port into the computer (the port marked UART, not USB).
3. Open **[espressif.github.io/esptool-js](https://espressif.github.io/esptool-js/)** in Chrome or Edge on a desktop computer.
4. Click **Connect** and choose the board's serial port.
5. Under **Flash Address** enter `0x0` for the full image (`0x10000` for the update), choose the file, and click **Program**.
6. When it's done, press the board's **RESET** button.

## ESP32-S31: command line

With [esptool](https://docs.espressif.com/projects/esptool/) 5 or later, on the UART port:

    # update, keeps settings
    esptool --chip esp32s31 -p /dev/ttyUSB0 -b 921600 write-flash 0x10000 wireless-hdmi-from-usb-webcam-remote-s31-0.8.3-update.bin

    # first install or start over, resets settings
    esptool --chip esp32s31 -p /dev/ttyUSB0 -b 921600 write-flash 0x0 wireless-hdmi-from-usb-webcam-remote-s31-0.8.3-full.bin

On Windows the port is `COM3` or similar; on macOS `/dev/cu.usbserial-…`.

## XIAO ESP32S3 Sense

Use the [web flasher](../flash/): **hold BOOT while you plug the board in**, release it, click **Install**, then press RESET when it's done.
