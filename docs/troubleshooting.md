# Troubleshooting

[← Back to the main page](../README.md)

## The remote's LED

| LED | Meaning |
|:---|:---|
| Blue | No local unit (Pi) connected yet |
| Green | Streaming |
| Red | Sends being dropped: weak link or a busy channel |
| White flash | Test pattern changed (no webcam) |
| Orange flash | Camera size changed by the BOOT button |

## Common problems

* **Test patterns instead of the webcam:** check the webcam is in the USB-A socket. The remote restarts itself if a plugged-in webcam sends nothing for 45 s (at most 5 times in a row); the [serial log](#serial-log) says why.
* **The picture stutters or freezes, LED red:** another network may share the channel. Set `channel = 1`, `6` or `11` in [`CONFIG.TXT`](settings.md), whichever is quietest, and check the [signal number](local-unit.md#reading-the-signal-number).
* **Lower frame rate at dusk:** many webcams slow down in dim light to brighten the picture. `fixed_fps = 1` asks them not to. See [Low light and night viewing](low-light.md).
* **No picture on the TV at all:** see [If the picture doesn't appear](local-unit.md#if-the-picture-doesnt-appear).
* **The Pi's Wi-Fi rejoins about once an hour:** harmless.
* **No "Webcam Mic" on the computer:** check the cable is in the Zero's port marked **USB** (not PWR) and carries data (some cables are charge-only). On a Pi 4 or 5 it goes through a power/data splitter on the USB-C port. With `log_file=1`, the log's `usb mic:` lines say what the Pi found.
* **No sound from the USB microphone or on the TV after changing `audio_compression`:** `none` and `low` need local 0.8.0 or later.

## Serial log

Plug the S31's **UART** USB-C port into a computer and open the port at **115200 baud**. A `[stat]` line appears every second. On Linux:

    stty -F /dev/ttyUSB0 115200 raw -echo; cat /dev/ttyUSB0 | tee s31_log.txt

`debug = 1` in `CONFIG.TXT` adds detailed USB and camera reports. If the log ever shows `[cam] ... restarting the S31 to recover`, the lines just before it show the cause; please include them in an issue.

## The Pi's log

Set `log_file=1` in `webcamext.txt`. The Pi then writes `webcamext-log.txt` on the boot partition: the display setup, errors, and the stats line once a second. A fresh log starts at every boot. Put the card in a computer to read it.

Set `log_file=0` again when you're done: the log writes to the SD card every second, and the card lasts longest when the Pi leaves it alone.

## Checking the remote with a laptop

This shows whether a problem is in the remote or the Pi. You need [FFmpeg](https://ffmpeg.org/)'s `ffplay`.

1. Power off the Pi, so the remote sends only to the laptop.
2. Join the laptop to `WebcamExt-1` (password `webcamext`). The laptop has no internet while connected.
3. In [`tools/test-on-a-pc/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/tools/test-on-a-pc), play the file that matches what the remote sends: `mjpeg.sdp` for the test patterns or an MJPEG webcam, `h264.sdp` for an H.264 webcam:

       ffplay -loglevel error -fflags nobuffer -flags low_delay -protocol_whitelist file,udp,rtp -i mjpeg.sdp

If nothing appears, check the laptop's firewall (on Linux Mint: `sudo ufw allow 5004/udp`). There is no sound: the audio uses a format only the Pi plays.
