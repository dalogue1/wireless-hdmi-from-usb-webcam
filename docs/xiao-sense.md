# XIAO ESP32S3 Sense remote

[← Back to the main page](../README.md)

> **Preview, not yet tested on hardware.** Version 0.1.0 compiles and its shared code is tested, but it hasn't run on a real Sense board yet, and it predates some changes in the S31 remote. Reports (with the USB serial log) are welcome.

The budget remote: a Seeed XIAO ESP32S3 Sense with its built-in camera module and microphone. Same network name and protocol as the S31 remote, so the Pi doesn't care which remote it talks to. Nothing to solder.

| | XIAO ESP32S3 Sense | ESP32-S31 + USB webcam |
|:---|:---|:---|
| Camera | built-in module (OV2640, OV3660 or OV5640) | any UVC webcam |
| Video | MJPEG, up to 1280×720 by default | H.264 up to 1080p (or MJPEG) |
| Audio | built-in mic, 16 kHz mono | webcam mic |
| Settings drive | the board's own USB-C port | the USB-A socket |

## Flash

Use the [web flasher](../flash/): **hold BOOT while you plug the board in**, release it, click **Install**, then press **RESET** when it's done. Or with esptool: `esptool --chip esp32s3 write-flash 0x0 wireless-hdmi-from-usb-webcam-remote-xiao-sense-0.1.0-full.bin`.

Fit the antenna that comes with the board (U.FL connector).

## Use

Plug it into any USB power supply. With no camera module fitted it sends test patterns and a test beep. The serial log is on the USB-C port.

| BOOT | What happens |
|:---|:---|
| Click | Restart as the settings drive on the USB-C port (`CONFIG.TXT`, `INFO.TXT`); eject to save |
| Double-click | Next smaller picture size |
| Hold 1.5 s | Back to the default size |

| LED (orange) | Meaning |
|:---|:---|
| Short blink every 2 s | Waiting for the Pi |
| Steady | Streaming |
| Fast flicker | Sends being dropped (weak link) |
| Slow blink | Settings drive |

## Settings

Besides `show_stats`, `channel` and `temp_sensor` (as on the [S31](settings.md)):

| Setting | Default | Meaning |
|:---|:---|:---|
| `resolution` | `1280x720` | Largest picture; MJPEG at 1080p is too much for the link |
| `fps` | `20` | Upper limit |
| `jpeg_quality` | `12` | 4 (best, bigger frames) to 63; 10–15 is a good range |
| `rotate` | `0` | `180` if the camera is mounted upside down |
| `mirror` | `0` | `1` = mirror left/right |
| `mic_gain` | `4` | 1–16; the built-in mic is quiet |

Seeed rates the board for −20 to 65 °C, lower than the S31 module: keep it in shade outdoors.
