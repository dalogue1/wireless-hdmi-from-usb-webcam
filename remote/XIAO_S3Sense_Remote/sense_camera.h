// XIAO ESP32S3 Sense camera module (OV2640 / OV3660 / OV5640) -> JPEG frames.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef void (*SenseFrameFn)(const uint8_t *jpg, size_t len, int64_t captureUs);

// Starts the camera at the largest size that fits maxW x maxH. Frames are
// delivered at up to maxFps from a background task. false = no camera found.
bool senseCamBegin(uint16_t maxW, uint16_t maxH, uint8_t maxFps, uint8_t quality,
                   bool rotate180, bool mirror, SenseFrameFn cb);
bool senseCamActive();
bool senseCamGetSize(uint16_t &w, uint16_t &h);
void senseCamNextSize();       // next smaller size (wraps to the largest)
void senseCamDefaultSize();    // back to the largest allowed size
const char *senseCamSensor();  // "OV2640" etc.
uint32_t senseCamTakeFrameCount();  // frames captured since the last call
uint32_t senseCamTakeErrorCount();
// Human-readable description for INFO.TXT (sensor, sizes offered and in use).
const char *senseCamInfoText();
