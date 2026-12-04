# Wireless HDMI from USB Webcam

**Put a USB webcam anywhere and watch it on a TV, without a cable.** The new ESP32-S31 board (the *remote*) streams the webcam's picture and sound over its own Wi-Fi network to a Raspberry Pi (the *local* unit) plugged into the TV's HDMI port. No soldering, no programming, no home network.

![USB webcam on the remote ESP32-S31 board, its own Wi-Fi link, the local Raspberry Pi, and the TV](docs/images/system.svg)

Made for a **birdhouse camera**: the webcam goes outside where the birds are, the TV stays indoors. It works for anything you want to see on a screen in another room.

* **No soldering:** the webcam's USB-A socket plugs onto the S31's header pins with a [jumper-socket cable](docs/usb-a-socket.md).
* **No build tools:** the S31 is flashed from the browser with a [web flasher](https://dalogue1.github.io/wireless-hdmi-from-usb-webcam/flash/). No Arduino IDE or other build environment.
* **No Pi setup:** write the ready-made SD card image and plug the Pi in. The image is built on Raspberry Pi OS Lite 64-bit (**Trixie**); there's nothing to configure in it, and no login.
* **1080p at 30 fps, H.264**, with the webcam's microphone. Tested for 11.5 hours straight without a dropout.
* **USB microphone:** plug the Pi into a computer and the webcam's sound shows up there as a microphone, "Webcam Mic 1", at the same time as the TV picture. Handy for BirdNET or any recording program.
* The remote and the Pi have their own network (`WebcamExt-1`); nothing joins your home Wi-Fi.
* A stats line on the TV shows frame rate, signal strength and losses (it can be turned off).

<!-- VIDEO / PHOTO: the finished remote in its case, and the picture on the TV. -->

## Parts

| Part | Qty | Example |
|:---|:---:|:---|
| Espressif ESP32-S31-DevKitC (16 MB flash), **with headers fitted** | 1 | <!-- link --> |
| USB-A socket cable with female jumper ends (Adafruit 4449) | 1 | [Adafruit](https://www.adafruit.com/product/4449) |
| USB webcam, UVC, ideally with H.264 | 1 | <!-- link --> |
| Raspberry Pi Zero 2W (or Pi 5) | 1 | <!-- link --> |
| microSD card, 8 GB or larger | 1 | |
| microSD card reader for your computer: a USB thumb-drive style reader, or the microSD-to-SD adapter that comes with many cards (if your computer has an SD slot) | 1 | |
| Mini-HDMI (Zero 2W) or micro-HDMI (Pi 5) to HDMI cable | 1 | |
| USB power supplies: 5 V for the remote, the Pi's usual supply for the Pi | 2 | |
| [Case for the S31](docs/case.md), 3D printed (optional) | 1 | |
| [USB microphone](docs/usb-microphone.md), Pi Zero 2W (optional): micro-USB to USB-A **data** cable to the computer | 1 | |
| [USB microphone](docs/usb-microphone.md), Pi 4 or Pi 5 (optional): 8086 USB-C/PWR Splitter | 1 | [PiShop.us](https://www.pishop.us/product/usb-c-pwr-splitter-without-barrel-jack/) |
| &nbsp;&nbsp;plus a short USB-C to USB-C cable, splitter to Pi | 1 | |
| &nbsp;&nbsp;plus a USB-C to USB-A **data** cable, splitter to computer (USB-C to USB-C if the computer has only USB-C) | 1 | |

**Choosing parts**

* **Webcam:** any USB Video Class (UVC) webcam. One that offers **H.264** gives the best picture (1080p at about 3 Mbps); an MJPEG-only webcam works too, at a lower size or frame rate.
* **Card reader:** used to write the SD image, and later to edit the Pi's settings files (`webcamext.txt`, and `config.txt` if ever needed) and to read the Pi's log file if you turn logging on for troubleshooting. All of these are on the card's boot partition, readable on any computer.
* **Local unit:** a **Pi Zero 2W** decodes H.264 in hardware and is the cheapest choice. A **Pi 5** decodes in software and handles 1080p30 easily.
* **Budget remote, no webcam needed:** a [Seeed XIAO ESP32S3 Sense](docs/xiao-sense.md), with its built-in camera and microphone, up to 720p MJPEG. *(Preview: not yet tested on hardware.)*

## Quick start

1. **Flash the remote** from the [web flasher page](https://dalogue1.github.io/wireless-hdmi-from-usb-webcam/flash/) (Chrome or Edge on a desktop computer). The S31 uses Espressif's browser flasher for now; see [Flashing the remote](docs/flashing.md).
2. **Write the SD card.** Download `wireless-hdmi-from-usb-webcam_local-<version>.img.xz` from the [latest release](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/releases/latest) and write it with Raspberry Pi Imager (**Use custom**) or balenaEtcher. Put the card in the Pi.
3. **Connect the USB-A socket cable** to four of the S31's header pins: see [Adding the USB-A socket](docs/usb-a-socket.md). No soldering.
4. **Plug in.** Webcam into the remote's USB-A socket, power to the remote; Pi to the TV, power to the Pi.

Once the Pi has booted, it joins the remote's network and the picture appears. With no webcam plugged in, the remote sends test patterns and a test beep, which is a handy first check.

## More

* **[Adding the USB-A socket](docs/usb-a-socket.md)**: the S31's webcam port, wired with jumper sockets
* **[Settings](docs/settings.md)**: the remote's `CONFIG.TXT`, the Pi's `webcamext.txt`, the BOOT button
* **[Flashing the remote](docs/flashing.md)**: browser flasher, `esptool`, updating without losing settings
* **[The local unit (Pi)](docs/local-unit.md)**: the SD image, the stats line, signal strength, Pi 5 notes
* **[USB microphone](docs/usb-microphone.md)**: the webcam's sound on a computer as "Webcam Mic 1"; ports, splitter and cables for each Pi
* **[Low light and night viewing](docs/low-light.md)**: 15 fps in a dim box, infrared LEDs, removing the C920's IR filter
* **[Troubleshooting](docs/troubleshooting.md)**: LEDs, the serial log, checking the remote with a laptop
* **[XIAO ESP32S3 Sense remote](docs/xiao-sense.md)**: the budget remote with a built-in camera
* **[Case for the S31](docs/case.md)**: 3D-printed case, home printer or JLC3DP nylon
* **[How it works](docs/how-it-works.md)**: the link, the protocol, and the fixes that make 1080p work on the S31
* **[Building from source](docs/building.md)**: toolchain, patched Espressif libraries, the SD image

## License

[MIT](LICENSE) for this project's own code. The patched Espressif USB libraries in [`espressif-patches/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/espressif-patches) are Apache-2.0. The Pi program statically links FFmpeg (LGPL 2.1; source and relink steps in [`local/ffmpeg/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/local/ffmpeg)) and libjpeg-turbo (BSD-style).
