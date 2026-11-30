# USB microphone

[← Back to the main page](../README.md)

From local 0.8.0 (with remote 0.8.4 or later), the Pi's USB data port can carry the remote's sound to a computer. Plug it in and a microphone named **"Webcam Mic 1"** appears (the number follows `link=` in `webcamext.txt`), 48 kHz stereo, while the picture and sound still go to the TV. No driver is needed on Windows, macOS or Linux, and nothing has to be turned on; `usb_mic=0` turns it off.

## Which port

| Board | Port | Power |
|:---|:---|:---|
| Pi Zero 2W | the micro-USB port marked **USB** | its own supply on the port marked PWR |
| Pi 4, Pi 5 | the USB-C port, through an 8086 USB-C/PWR Splitter ([PiShop.us](https://www.pishop.us/product/usb-c-pwr-splitter-without-barrel-jack/)) | the Pi's USB-C supply into the splitter's POWER socket |
| Pi 3B, 3B+ | none (no USB device port) | |

## Parts and cables

![Pi 4 or Pi 5 USB microphone wiring: power supply into the splitter's POWER socket, splitter's DATA/POWER socket to the Pi's USB-C port, splitter's DATA socket to the computer](images/usb-mic-pi4-pi5.svg)

Use data cables; some cables only charge.

* **Pi Zero 2W:** micro-USB to USB-A, from the port marked **USB** to the computer.
* **Pi 4, Pi 5:** a short USB-C to USB-C cable from the Pi to the splitter's **DATA/POWER** socket, and a USB-C to USB-A (or USB-C to USB-C) cable from the splitter's **DATA** socket to the computer. The splitter keeps the computer's 5 V and the power supply's 5 V apart. Through the splitter, a Pi 5 gets 3 A rather than 5 A and may warn about power at boot; that's fine, as nothing is plugged into its USB-A ports.
* Don't use a USB-A to USB-A cable from one of the Pi's USB-A ports: those ports are host-only, and the cable would join two 5 V supplies.

## Notes

* The Pi follows the computer's clock: it speeds the sound up or slows it down by up to 0.1 % to keep about 60 ms queued, so there are no clicks from clock drift.
* A mono webcam mic comes out on both sides. With no sound from the remote, the microphone sends silence rather than disappearing.
* For the best sound, set `audio_compression = none` on the [remote](settings.md#remote-configtxt).
* `usb mic` on the [stats line](local-unit.md#the-stats-line) means a computer is recording from it.
* Works with any recording program, BirdNET-Go included.

## If it doesn't show up

* Zero 2W: check the cable is in the port marked **USB**, not PWR, and that it's a data cable.
* Pi 4 or Pi 5: check the cable from the Pi goes to the splitter's **DATA/POWER** socket and the computer's cable to **DATA**.
* Check `usb_mic` isn't `0` in `webcamext.txt`.
* With `log_file=1` in `webcamext.txt`, the log's `usb mic:` lines say what the Pi found.

