# How it works

[← Back to the main page](../README.md)

## The link

The remote runs its own Wi-Fi access point, `WebcamExt-1` (password `webcamext`, address 192.168.4.1, 2.4 GHz). The Pi joins it at 192.168.4.2. Nothing joins a home network.

* **Video:** RTP over unicast UDP to port 5004. H.264 (RFC 6184, payload type 96) or MJPEG (RFC 2435).
* **Sound:** the webcam's microphone (or a test beep) on the same port, coded as the remote's `audio_compression` says: 16-bit PCM (`none`), 8-bit µ-law (`low`) or IMA ADPCM (`high`). One channel when the webcam mic is mono. Every packet starts with a 6-byte header (coding, channels, rate, sample count), so the Pi can tell them apart.
* **Hello:** the Pi sends `WXR1 h264=1 jpeg=1 kf=N ver=…` to UDP 5005 once a second, saying what it can decode. The remote replies `WXS1 show_stats=… temp=… ver=… cam=0/1/2` (`cam`: test patterns / camera picture / camera open but silent).
* **Format choice:** the remote uses H.264 only when every Pi heard from in the last 3.5 s can decode it. With no hello at all, it keeps the current format, so a weak link doesn't make it flip between H.264 and MJPEG.
* **Watchdogs:** the Pi counts the remote's reply as a live link, and resets its Wi-Fi only when the remote can't be reached. The remote restarts itself if a plugged-in webcam sends nothing for 45 s or the camera task hangs for 30 s (at most 5 times in a row).
* **Losses:** a lost H.264 packet spoils the picture until the next keyframe, and many webcams send one only every 10+ s and can't send one on request. So the remote waits up to 250 ms for room in a full Wi-Fi queue, and the Pi conceals a damaged frame and keeps playing.

## 1080p on the ESP32-S31

The S31's high-speed USB host can take a 1080p30 webcam, but the USB libraries that come with the Arduino core can't. Two of Espressif's libraries are patched; both are in [`espressif-patches/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/espressif-patches) with their sources.

**USB host (`libespressif__usb.a`)**

* 1080p30 needs high-bandwidth isochronous transfers: the webcam asks for 3060 bytes per 125 µs microframe, sent as 3 packets. The DWC2 host driver never set the channel's packets-per-microframe field (HCCHAR.EC), so the data arrived garbled. The patch sets it from the endpoint descriptor.
* Webcam descriptors are 1–2 KB; the shipped library accepted only 256 bytes. The control transfer limit is raised to 4096.
* The isochronous list has 64 slots with 3 held back: a transfer's packets × interval must stay at or below 61 (the webcam-mic code is sized for that).

**UVC driver (`libespressif__usb_host_uvc.a`)**

* Some webcams never set the end-of-header bit in their packet headers, and end frames with 12-byte header-only packets. The stock driver threw both away; the patched one accepts them.
* A webcam given a smaller USB bandwidth setting than it asks for sends nothing, so the remote only picks modes whose own request fits.
* Changing the format of an open stream breaks transfers on the S31, so every mode change closes the stream and opens it again.

When a webcam is plugged in, the remote tries the best mode (for example H.264 1080p30) at full bandwidth; if no frames come, it retries with the other data-PID order, then falls back to modes that fit one 1024-byte packet (about 720p15).

## The Pi

One static program, `webcamext-rx`, does everything: Wi-Fi watchdog, hello, RTP reassembly, decoding (V4L2 hardware H.264 on the Zero 2W, FFmpeg on the Pi 5, libjpeg-turbo for MJPEG) and display (KMS/DRM: video on an overlay plane with atomic page flips, the stats line on its own plane). Source: [`local/src/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/local/src).

**USB microphone.** At boot, `webcamext-usbmic` sets the Pi's USB device port up as a USB Audio Class 2 device (Linux USB gadget, `f_uac2`, 48 kHz stereo, no speaker), named after the link. `webcamext-rx` sends the same 48 kHz sound it plays on HDMI to that device through a second queue. The computer reads the sound at its own clock; a slow speed adjustment (at most 0.1 %) keeps that queue near 60 ms, so the remote's and the computer's clocks never drift apart.
