# Case for the S31

[← Back to the main page](../README.md)

A case for the ESP32-S31-DevKitC, with openings for both USB-C ports and the USB-A cable, press-through tongues for RESET and BOOT, and a light pipe for the LED. There are **two bottoms and one lid**; print the bottom that matches how you [added the USB-A socket](usb-a-socket.md):

| Bottom | For | Outside size |
|:---|:---|:---|
| **Headers** (no soldering) | S31 with headers fitted, Adafruit 4449 jumper sockets on the pins | about 45 × 85 × 30 mm |
| **Solder** (slimmer) | S31 without headers (or with them removed), the cable's wires soldered on | about 45 × 85 × 13 mm |

### Headers version (no soldering)

![Side section of the headers version, to scale: the board on support posts 19.5 mm above the floor, header pins pointing down; under it the header strip, the jumper sockets on the four pins at the USB-C end, and room for the wires, which run back up to the USB-A cable clamped beside the board](images/case-headers-section.svg)

The board stands on four posts, high enough for the jumper sockets and their wires underneath.

### Solder version (slimmer)

![Side section of the solder version, to scale: the board without headers on four low posts 2 mm above the floor, between the pin rows; the four wires soldered to the pads at the USB-C end and running to the USB-A cable clamped beside the board](images/case-solder-section.svg)

The board sits on four low posts between the pin rows, and the wires are soldered to the top of the board. A board that came **with** headers fits too: pull off the black plastic strips and clip the pins to 1.5 mm or less under the board. The posts stay clear of the pin rows, so the stubs don't hold the board up.

<!-- PHOTO: the printed case -->

![The lid, MJF version](https://raw.githubusercontent.com/dalogue1/wireless-hdmi-from-usb-webcam/main/hardware/s31-case/lid_top_mjf.png)

Files: [`hardware/s31-case/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/hardware/s31-case)

| Folder | For |
|:---|:---|
| `home_print_FDM/` | a home printer: both bottoms, the lid, and a 3MF per version with its parts laid out |
| `JLC3DP_MJF_PA12/` | ordering in nylon PA12 (MJF) from JLC3DP |
| `S31_case_v7.scad` | the OpenSCAD source; the Customizer's `board` setting picks `headers` or `solder`, `process` picks `fdm` or `mjf` |

The USB-C, button and LED positions, and for the headers version the jumper socket length and support posts, are estimates; the [case README](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/hardware/s31-case#what-to-measure-on-the-s31) lists what to measure and where to enter it before printing.

<!-- Printables link -->
