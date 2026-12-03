# Changelog

Newest first. Remote = ESP32-S31 remote firmware; local = Raspberry Pi SD image.

| Version | Change |
|:---|:---|
| S31 case 0.7.1 | Solder bottom: the board sits on four low posts between the pin rows instead of pads under its edges, so a board with its headers removed and pins clipped short also fits. Side-section drawings for both versions on the case page |
| Local 0.8.0 | USB microphone: the Pi's USB data port shows up on a computer as "Webcam Mic <link>" (48 kHz stereo) with drift correction; plays all three audio codings; stats line names the coding |
| Remote 0.8.4 | `audio_compression` setting (none / low / high, default high); a mono webcam mic is sent as one channel; `usb_mic` on by default |
| Local 0.7.9 | Read-only system on the SD card (changes kept in memory; `read_only=0` turns it off), no swap, free memory in the stats line and log |
| Remote 0.8.3 | Keeps the current format when no hello is heard (no H.264/MJPEG flapping on a weak link) |
| Remote 0.8.2 | Recovery watchdog: restarts the S31 if a plugged-in webcam isn't streaming for 45 s or the camera task hangs 30 s (at most 5 in a row); keyframe requests can't flood the event queue |
| Local 0.7.8 | H.264 queue 16 frames; `skipped` counts frames, not packets |
| Remote 0.8.1 / local 0.7.7 | Heartbeat (`cam=` in the hello reply), webcam mic fix, `fixed_fps`, `debug`, mode changes by close and reopen, log file off by default |
| Remote 0.8.0 | 1080p30 via high-bandwidth isochronous USB (3 packets per microframe) |
| Remote 0.7.9 / local 0.7.6 | First stable webcam picture (720p15); H.264 keeps playing after a loss |
| Local 0.7.5 | Fixed glitched frames on the Zero 2W (layout race while the stats box was drawn) |
| XIAO Sense remote 0.1.0 | First build, untested on hardware |
| S31 case 0.7 | Two bottoms, one lid: a taller "headers" bottom for the no-solder Adafruit 4449 jumper cable, and the slimmer "solder" bottom; lid posts bored for header pin tips |
