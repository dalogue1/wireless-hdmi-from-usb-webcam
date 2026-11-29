# Case for the S31

[← Back to the main page](../README.md)

A case for the ESP32-S31-DevKitC, with openings for both USB-C ports and the USB-A cable, press-through tongues for RESET and BOOT, and a light pipe for the LED. There are **two bottoms and one lid**; print the bottom that matches how you [added the USB-A socket](usb-a-socket.md):

| Bottom | For | Outside size |
|:---|:---|:---|
| **Headers** (no soldering) | S31 with headers fitted, Adafruit 4449 jumper sockets on the pins | about 45 × 85 × 30 mm |
| **Solder** (slimmer) | S31 without headers, the cable's wires soldered on | about 45 × 85 × 13 mm |

![Cutaway of the headers version: the board on its support posts, the jumper sockets on the pins below it](images/case-headers-cutaway.png)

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
