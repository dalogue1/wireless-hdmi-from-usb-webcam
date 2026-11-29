// Remote settings: config.txt text kept in flash (NVS), parsed at boot.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum FormatPolicy : uint8_t { FMT_AUTO = 0, FMT_H264 = 1, FMT_MJPEG = 2 };

struct Settings {
  FormatPolicy format = FMT_AUTO;
  uint16_t maxW = 1920, maxH = 1080;
  uint8_t fps = 30;
  uint8_t showStats = 1;
  uint8_t channel = 6;
  uint8_t tempSensor = 0;   // 0 = read only at power-up / drive mode, 1 = continuous
  // Boards with a built-in camera module (e.g. XIAO ESP32S3 Sense); ignored elsewhere
  uint8_t jpegQuality = 12;  // 4 (best, biggest) .. 63 (worst, smallest)
  uint8_t rotate180 = 0;     // 1 = picture upside down (camera mounted upside down)
  uint8_t mirror = 0;        // 1 = mirror left/right
  uint8_t micGain = 4;       // built-in digital mic gain, 1-16 (boards with a PDM mic)
  uint8_t usbMic = 1;        // 1 = also stream the webcam's own microphone (USB audio)
  uint8_t audioComp = 2;     // audio on the link: 0 = none (16-bit), 1 = low (8-bit mu-law), 2 = high (ADPCM)
  uint16_t usbPayload = 0;   // USB webcam bandwidth per microframe: 0 = auto (full, else <= 1024), or a byte limit
  uint8_t fixedFps = 0;      // 1 = ask the webcam to hold its frame rate in dim light (darker picture)
  uint8_t debug = 0;         // 1 = detailed USB/camera reports in the serial log
};

// The documented default CONFIG.TXT. Each board's sketch defines it (board_settings.cpp).
extern const char *SETTINGS_DEFAULT_TEXT;

// Parses config.txt text. Unknown or bad lines are reported in warn (one
// per line) and the default is kept for that setting.
void settingsParse(const char *text, Settings &s, char *warn, size_t warnCap);
