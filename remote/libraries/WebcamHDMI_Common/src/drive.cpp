#include <Arduino.h>

#include "USB.h"
#include "USBMSC.h"
#include "drive.h"
#include "fat12.h"

static USBMSC gMsc;
static uint8_t *gDisk;
static volatile uint32_t gLastWriteMs;
static volatile bool gEjected;

static int32_t onRead(uint32_t lba, uint32_t offset, void *buf, uint32_t size) {
  size_t at = (size_t)lba * fat12::SECTOR + offset;
  if (at + size > fat12::BYTES) return -1;
  memcpy(buf, gDisk + at, size);
  return size;
}

static int32_t onWrite(uint32_t lba, uint32_t offset, uint8_t *buf, uint32_t size) {
  size_t at = (size_t)lba * fat12::SECTOR + offset;
  if (at + size > fat12::BYTES) return -1;
  memcpy(gDisk + at, buf, size);
  gLastWriteMs = millis() | 1;
  return size;
}

static bool onStartStop(uint8_t power, bool start, bool loadEject) {
  (void)power;
  if (loadEject && !start) gEjected = true;
  return true;
}

static void saveIfChanged(DriveSaveFn save, String &last) {
  static char buf[4096];
  long n = fat12::readFile(gDisk, "CONFIG  TXT", buf, sizeof buf);
  if (n < 0) { Serial.println("[drive] CONFIG.TXT not found -- settings unchanged"); return; }
  if (last == buf) return;
  last = buf;
  save(buf);
  Serial.printf("[drive] CONFIG.TXT saved (%ld bytes)\n", n);
}

void driveRun(const char *configText, const char *infoText, DriveSaveFn save, int bootPin, DriveLedFn led) {
  Serial.println("\n[drive] settings drive mode -- connect the USB-A socket to a PC");
  gDisk = (uint8_t *)heap_caps_malloc(fat12::BYTES, MALLOC_CAP_SPIRAM);
  if (!gDisk) gDisk = (uint8_t *)malloc(fat12::BYTES);
  fat12::File files[2] = {
      {"CONFIG  TXT", configText, strlen(configText)},
      {"INFO    TXT", infoText, strlen(infoText)},
  };
  fat12::build(gDisk, "WEBCAMHDMI ", files, 2);

  gMsc.vendorID("WebcamHD");
  gMsc.productID("Remote settings");
  gMsc.productRevision("1.0");
  gMsc.onRead(onRead);
  gMsc.onWrite(onWrite);
  gMsc.onStartStop(onStartStop);
  gMsc.mediaPresent(true);
  gMsc.begin(fat12::SECTORS, fat12::SECTOR);
  USB.productName("WebcamHDMI Remote");
  USB.manufacturerName("wireless-hdmi-from-usb-webcam");
  USB.begin();

  String last = configText;
  bool wasDown = false;
  uint32_t downAt = 0;
  for (uint32_t t = 0;; t++) {
    led((t / 25) % 2 ? 0x202020 : 0x080808);  // slow white blink = drive mode
    if (gLastWriteMs && millis() - gLastWriteMs > 1500) {  // saved without ejecting
      gLastWriteMs = 0;
      saveIfChanged(save, last);
    }
    bool down = digitalRead(bootPin) == LOW;
    if (down && !wasDown) downAt = millis();
    bool click = !down && wasDown && millis() - downAt > 30;
    wasDown = down;
    if (gEjected || click) {
      Serial.println(gEjected ? "[drive] ejected -- restarting" : "[drive] BOOT -- restarting");
      saveIfChanged(save, last);
      led(0);
      delay(300);
      ESP.restart();
    }
    delay(20);
  }
}
