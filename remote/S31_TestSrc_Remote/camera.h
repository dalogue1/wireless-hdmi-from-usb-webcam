// USB webcam (UVC) support for the S31 remote.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum CamFormat { CAM_MJPEG = 0, CAM_H264 = 1 };

// Called by the camera code for every received frame (zero copy): an MJPEG
// picture or an H.264 access unit. Return when done with the data; the
// buffer goes back to the driver.
typedef void (*CamFrameFn)(CamFormat fmt, const uint8_t *data, size_t len, int64_t arrivalUs);

struct CamMode {
  uint16_t w, h;
  uint8_t fps;
};

// Limits from config.txt; call before camBegin. policy: 0 auto, 1 h264, 2 mjpeg.
void camConfigure(uint8_t policy, uint16_t maxW, uint16_t maxH, uint8_t maxFps);
void camSetUsbPayloadCap(uint16_t bytes);  // 0 = no cap
void camSetOptions(bool fixedFps, bool debug);  // fixed_fps, debug settings
// 0 = no camera streaming (test patterns), 1 = camera frames arriving,
// 2 = camera open but no frame for 2 s
int camState();
void camBegin(CamFrameFn onFrame);  // installs USB host + UVC driver, starts tasks
// Text report of the last camera's modes (for INFO.TXT); changes when a
// different camera is connected. Returns a counter that changes with it.
const char *camInfoText(uint32_t *version);
bool camActive();                   // a camera is streaming
bool camGetMode(CamMode &m, bool &h264Available, char *name, size_t nameLen);
CamFormat camFormat();              // format currently streaming
void camSetPreferH264(bool yes);    // use H.264 when the camera has it
void camRequestKeyframe();          // ask the camera for an H.264 keyframe
void camNextMode();                 // BOOT click: step to the next mode
void camDefaultMode();              // BOOT hold: back to the default mode
uint32_t camTakeDropCount();        // frames dropped because the sender was busy
uint32_t camTakeFrameCount();       // frames received from the camera
