# Building from source

[← Back to the main page](../README.md)

Most people only need the prebuilt [firmware](flashing.md) and the SD image from the [releases](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/releases). This page is for changing them.

## Repository layout

| Folder | What's in it |
|:---|:---|
| `remote/S31_TestSrc_Remote/` | ESP32-S31 remote sketch |
| `remote/XIAO_S3Sense_Remote/` | XIAO ESP32S3 Sense remote sketch |
| `remote/libraries/WebcamHDMI_Common/` | Code shared by both remotes: RTP packetizers, ADPCM, CONFIG.TXT, the settings drive, temperature |
| `remote/tools/` | `make_assets.py` (test-pattern partition), `host_sender.cpp` (PC test sender) |
| `espressif-patches/` | The two patched Espressif libraries, prebuilt and as source |
| `local/` | The Pi program (`src/`), files added to the image (`image-files/`, `boot-files/`), FFmpeg build notes (`ffmpeg/`) |
| `firmware/`, `flash/` | Prebuilt remote images and the web flasher (served by GitHub Pages) |
| `hardware/s31-case/` | 3D-printed case |
| `tools/test-on-a-pc/` | SDP files for checking the remote with `ffplay` |

## ESP32-S31 remote

1. Install the Arduino-ESP32 core with the ESP32-S31 libraries 4.0.0 (`esp32s31-libs/4.0.0`).
2. Replace `lib/libespressif__usb.a` and `lib/libespressif__usb_host_uvc.a` in `esp32s31-libs/4.0.0/` with the ones in [`espressif-patches/`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/espressif-patches).
3. Build:

       arduino-cli compile -b esp32:esp32:esp32s31:FlashSize=16M --libraries remote/libraries remote/S31_TestSrc_Remote

   The Arduino builder runs `ctags` to make function prototypes. Arduino's own ctags works; universal-ctags works too if its `typeref:typename:` fields are renamed to `returntype:` (a one-line `sed` wrapper).

   The sketch's `partitions.csv` sets the layout: settings (NVS) at 0x9000, the app at 0x10000 (2 MB; about 94% full), test media at 0x210000.
4. Build the test media with `remote/tools/make_assets.py`, then merge for a full image:

       esptool --chip esp32s31 merge-bin -o full.bin 0x2000 bootloader.bin 0x8000 partitions.bin 0x10000 app.bin 0x210000 assets.bin

## XIAO ESP32S3 Sense remote

Board `XIAO_ESP32S3`, PSRAM `OPI`, USB Mode `USB-OTG (TinyUSB)`, USB CDC On Boot `Enabled`, with `remote/libraries` as a library folder. `make_assets.py --board sense` builds its test media. Version 0.1.0 was built against an older `WebcamHDMI_Common`; it needs a rebuild against the current one.

## Patched Espressif libraries

See [`espressif-patches/README.md`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/tree/main/espressif-patches). Each is compiled with `riscv32-esp-elf-gcc` using the S31 libraries' own flag files (`@c_flags`, `@defines`, `@includes`) and archived over the original.

## Pi program and SD image

* **Program:** one static aarch64 musl binary, built with `zig cc`, linking static libturbojpeg and FFmpeg's libavcodec/libavutil (H.264 decoder only). Exact steps: [`local/ffmpeg/BUILD.txt`](https://github.com/dalogue1/wireless-hdmi-from-usb-webcam/blob/main/local/ffmpeg/BUILD.txt).
* **Image:** Raspberry Pi OS Lite 64-bit (Trixie, 2026-10-06) as the base.
  * `local/boot-files/` go on the FAT boot partition (offset 8 MiB) with mtools.
  * `local/image-files/` and the program (`/usr/local/bin/webcamext-rx`, mode 0755, root-owned) go into the ext4 root partition (offset 520 MiB) with debugfs.
  * `webcamext-setup.service`, `webcamext-usbmic.service` and `webcamext-rx.service` must be enabled in the image. `boot-files/config.txt` puts the Zero 2W, Pi 4 and Pi 5 USB port in device mode (`dtoverlay=dwc2,dr_mode=peripheral`) for the USB microphone.
  * **Read-only root (0.7.9):** `local/initramfs/webcamext-overlay` is added to both initramfs images on the boot partition (`initramfs8`, `initramfs_2712`) as an `init-bottom` script, by unpacking, adding and repacking them. It puts a RAM overlay over the read-only root unless `read_only=0`.
  * **No swap:** `local/image-files/etc/rpi/swap.conf.d/90-webcamext.conf` sets rpi-swap to `Mechanism=none` (the default keeps a swap file on the SD card).
  * Then compress the image with `xz -6`.
