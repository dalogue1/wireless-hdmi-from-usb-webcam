# The local unit (Raspberry Pi)

[← Back to the main page](../README.md)

One SD card image runs on both the **Raspberry Pi Zero 2W** and the **Raspberry Pi 5**. Download `wireless-hdmi-from-usb-webcam_local-<version>.img.xz` from the [latest release](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/releases/latest) and write it with Raspberry Pi Imager (**Use custom**, no OS customisation) or balenaEtcher. The image is based on Raspberry Pi OS Lite 64-bit, **Trixie** (Debian 13), release 2026-10-06.

There is nothing to log into: the image has no SSH and no preset password, on purpose.

All settings are in [`webcamext.txt`](settings.md#local-unit-pi-webcamexttxt) on the card's boot partition.

## Kind to the SD card

From local 0.7.9 the system part of the card is **read-only**. Anything Raspberry Pi OS writes while running (system logs, the saved clock, network state) is kept in memory and is gone at the next restart. The card doesn't wear, and pulling the power can't damage the system.

* The boot partition (the `bootfs` drive) stays writable, so you can still edit `webcamext.txt` and read the [log file](troubleshooting.md#the-pis-log). The log file is off by default; turn it on only while troubleshooting.
* There is **no swap**. The Pi has plenty of memory for this one program; the stats line shows how much is free.
* `read_only=0` in `webcamext.txt` turns the protection off (a normal writable system), for maintenance. Set it back to `1` afterwards.

## What it does

At start-up the Pi joins the remote's network `WebcamExt-1`, tells the remote once a second what it can decode, and shows the picture full screen. While it waits it shows a status screen: no network yet, *Remote connected - waiting for video*, or *Remote connected - the camera is sending no picture*.

* **Pi Zero 2W:** H.264 is decoded in hardware.
* **Pi 5:** H.264 is decoded in software (FFmpeg), easily fast enough for 1080p at 30 fps.
* MJPEG is decoded with libjpeg-turbo on both.
* The Pi's display hardware scales the picture to the TV; the stats line sits on its own layer.
* Bluetooth is off, so it doesn't share the radio with the Wi-Fi.

## USB microphone

From local 0.8.0, the Pi's USB data port can carry the remote's sound to a computer. Plug it in and a microphone named **"Webcam Mic 1"** appears (the number follows `link=` in `webcamext.txt`), 48 kHz stereo, while the picture and sound still go to the TV. No driver is needed on Windows, macOS or Linux, and nothing has to be turned on; `usb_mic=0` turns it off.

| Board | Port | Power |
|:---|:---|:---|
| Pi Zero 2W | the micro-USB port marked **USB** | its own supply on the port marked PWR |
| Pi 4, Pi 5 | the USB-C port, through an 8086 USB-C/PWR Splitter ([PiShop.us](https://www.pishop.us/product/usb-c-pwr-splitter-without-barrel-jack/)) | the Pi's USB-C supply into the splitter's POWER socket |
| Pi 3B, 3B+ | none (no USB device port) | |

**Cables.** Use data cables; some cables only charge.

* **Pi Zero 2W:** micro-USB to USB-A, from the port marked **USB** to the computer.
* **Pi 4, Pi 5:** a short USB-C to USB-C cable from the Pi to the splitter's **DATA/POWER** socket, and a USB-C to USB-A (or USB-C to USB-C) cable from the splitter's **DATA** socket to the computer. The splitter keeps the computer's 5 V and the power supply's 5 V apart. Through the splitter, a Pi 5 gets 3 A rather than 5 A and may warn about power at boot; that's fine, as nothing is plugged into its USB-A ports.
* Don't use a USB-A to USB-A cable from one of the Pi's USB-A ports: those ports are host-only, and the cable would join two 5 V supplies.

* The Pi follows the computer's clock: it speeds the sound up or slows it down by up to 0.1 % to keep about 60 ms queued, so there are no clicks from clock drift.
* A mono webcam mic comes out on both sides. With no sound from the remote, the microphone sends silence rather than disappearing.
* For the best sound, set `audio_compression = none` on the [remote](settings.md#remote-configtxt).

## The stats line

Along the bottom of the screen (turn it off with `show_stats = 0` in the remote's `CONFIG.TXT`):

* `fps`: frames shown per second; it should be close to what the remote sends (up to 30).
* `skipped`: frames the Pi couldn't show; it should stay near 0.
* `lost`: frames damaged on the way.
* Signal strength and the Wi-Fi rates: `in` (remote to Pi, the video) and `out`.
* `flip N ms`: time for a frame to reach the screen; 10–17 ms is normal.
* `audio 32k mono none`: the sound's rate, channels and coding (`none`, `low` or `high`, from the remote's `audio_compression`).
* `usb mic`: a computer is recording from the [USB microphone](#usb-microphone).
* `underruns`: the display hardware ran out of time; it should stay at 0.
* `mem N MB free (min M)`: free memory now, and the lowest since start-up. It should stay well above 100 MB.

### Reading the signal number

| Signal | Meaning |
|:---|:---|
| −30 to −60 dBm | Strong. Fine for 1080p. |
| −60 to −70 dBm | OK. Watch the `lost` count. |
| −70 to −80 dBm | Weak. Expect freezes. Move the Pi or improve the antennas. |
| below −80 dBm | Too far for video. |

## Raspberry Pi 5 notes

* Use the micro-HDMI port next to the USB-C power socket (HDMI0).
* A 5 V 3 A USB-C supply is enough, since nothing is plugged into the Pi's USB ports.
* The link stays on 2.4 GHz: the S31 has no 5 GHz radio.

## Other Raspberry Pi models

Not tested yet, but these should work with the same SD image:

* **Pi 3 (3B, 3B+, 3A+):** essentially the same chip as the Zero 2W (the 3B+ runs faster). It decodes H.264 in hardware, like the Zero 2W. The 3B and 3B+ have no USB device port, so no USB microphone.
* **Pi 4:** also decodes H.264 in hardware, with plenty of headroom for 1080p30. Use the micro-HDMI port next to the USB-C power socket (HDMI0): the image sets the TV to 1080p on that port.

The image is 64-bit, so the original Pi Zero W, Pi 1 and Pi 2 can't run it. To check a board, look at the stats line: it shows the board model, and `fps` should be close to 30 with `skipped` near 0. Reports are welcome.

## If the picture doesn't appear

If you see the status screen but no video, or a black screen: put the card in a computer, change `display=auto` to `display=fb` in `webcamext.txt`, and boot the Pi again. That uses the older drawing method, which works on any display.
