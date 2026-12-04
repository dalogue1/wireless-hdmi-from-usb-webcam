# Settings

[← Back to the main page](../README.md)

Nothing needs setting: the defaults work. Change them only if you want to.

## Remote: CONFIG.TXT

The remote keeps its settings in its own flash. To edit them:

1. **Unplug the webcam** from the remote's USB-A socket.
2. **Click BOOT.** The remote restarts as a small USB drive on that same USB-A socket.
3. Connect the socket to a computer (a USB-A to USB-A cable, or an adapter). Open `CONFIG.TXT`, edit, save.
4. **Eject the drive.** The remote saves the settings and restarts.

`INFO.TXT` on the same drive shows the firmware version, the chip temperature and any setting it didn't understand.

| Setting | Default | Meaning |
|:---|:---|:---|
| `format` | `auto` | `auto` = H.264 when the webcam offers it and the Pi can decode it, otherwise MJPEG; `h264`; `mjpeg` |
| `resolution` | `1920x1080` | Largest picture to use |
| `fps` | `30` | Highest frame rate to ask for |
| `show_stats` | `1` | Stats line on the TV. The remote's value wins over the Pi's. |
| `channel` | `6` | Wi-Fi channel, 1–13. Pick 1, 6 or 11, whichever your neighbours use least. |
| `usb_mic` | `1` | `1` = send the webcam's microphone; `0` = a test beep instead |
| `audio_compression` | `high` | Sound on the Wi-Fi link: `none` = uncompressed 16-bit (best quality), `low` = 8-bit µ-law, `high` = 4-bit ADPCM (least data). `none` and `low` need local 0.8.0 or later. |
| `fixed_fps` | `0` | `1` = ask the webcam to keep its full frame rate in dim light (the picture gets darker instead). Some webcams ignore it. See [low light](low-light.md). |
| `temp_sensor` | `0` | `1` = read the chip temperature every 5 s and show it in the serial log. At `0` it is still read at power-up and when the drive opens. |
| `usb_payload` | `0` | `0` = automatic (full USB bandwidth first, then 1024 bytes); or a byte limit, 128–4096 |
| `debug` | `0` | `1` = detailed USB and camera reports in the [serial log](troubleshooting.md#serial-log) |

Flashing the **update** image keeps `CONFIG.TXT`; flashing the **full** image resets it to these defaults (see [Flashing](flashing.md)).

### BOOT button

| Webcam plugged in | No webcam |
|:---|:---|
| **Click:** next smaller camera size | **Click:** restart as the settings drive |
| **Hold 1.5 s:** back to the default size | |

## Local unit (Pi): webcamext.txt

`webcamext.txt` is on the SD card's boot partition (the drive called `bootfs` when the card is in a computer). Edit it on any computer, save, eject, and restart the Pi.

| Setting | Default | Meaning |
|:---|:---|:---|
| `link` | `1` | Joins the network `WebcamExt-<link>` |
| `password` | `webcamext` | Wi-Fi password; must match the remote |
| `country` | `US` | Wi-Fi country code (two letters) |
| `port` | `5004` | Video port |
| `show_stats` | `1` | Stats line (the remote's setting wins) |
| `display` | `auto` | `auto`; `fb` only if the picture doesn't appear; `overlay` is for testing |
| `log_file` | `0` | `1` = write `webcamext-log.txt` on the boot partition, for [troubleshooting](troubleshooting.md) |
| `usb_mic` | `1` | `1` = the Pi's USB data port is a [USB microphone](usb-microphone.md) for a computer; `0` = off |
| `read_only` | `1` | `1` = the system part of the SD card is read-only (changes kept in memory, so the card doesn't wear); `0` = normal writable system, for maintenance |
| `h264_conceal` | `1` | `1` = keep playing after a lost packet (brief smearing); `0` = freeze until the next keyframe |

The Pi drives the TV at 1080p (`video=HDMI-A-1:1920x1080@60` at the end of `cmdline.txt`). Delete that part to use the TV's own preferred mode.
