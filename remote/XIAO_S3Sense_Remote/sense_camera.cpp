#include <Arduino.h>
#include <esp_camera.h>

#include "sense_camera.h"

// XIAO ESP32S3 Sense camera connector (Seeed wiki)
#define PWDN_GPIO   -1
#define RESET_GPIO  -1
#define XCLK_GPIO   10
#define SIOD_GPIO   40
#define SIOC_GPIO   39
#define Y9_GPIO     48
#define Y8_GPIO     11
#define Y7_GPIO     12
#define Y6_GPIO     14
#define Y5_GPIO     16
#define Y4_GPIO     18
#define Y3_GPIO     17
#define Y2_GPIO     15
#define VSYNC_GPIO  38
#define HREF_GPIO   47
#define PCLK_GPIO   13

// Candidate sizes, largest first. All are multiples of 8 (needed by RTP/JPEG).
static const framesize_t kSizes[] = {FRAMESIZE_FHD, FRAMESIZE_UXGA, FRAMESIZE_SXGA, FRAMESIZE_HD,
                                     FRAMESIZE_XGA, FRAMESIZE_SVGA, FRAMESIZE_VGA, FRAMESIZE_QVGA};
static framesize_t gList[8];
static int gCount = 0, gCur = 0;
static volatile int gWant = -1;
static bool gActive = false;
static SenseFrameFn gCb;
static uint32_t gMinFrameUs = 0;
static volatile uint32_t gFrames = 0, gErrors = 0;
static char gSensor[16] = "none";
static char gInfo[400];

static void buildInfo() {
  int n = snprintf(gInfo, sizeof gInfo, "Camera module: %s\r\nSizes offered (MJPEG): ", gSensor);
  for (int i = 0; i < gCount && n < (int)sizeof gInfo - 20; i++)
    n += snprintf(gInfo + n, sizeof gInfo - n, "%s%ux%u", i ? ", " : "", resolution[gList[i]].width,
                  resolution[gList[i]].height);
  snprintf(gInfo + n, sizeof gInfo - n, "\r\nIn use: %ux%u\r\n", resolution[gList[gCur]].width,
           resolution[gList[gCur]].height);
}

static void grabTask(void *) {
  int64_t lastSent = 0;
  for (;;) {
    int w = gWant;
    if (w >= 0) {
      gWant = -1;
      sensor_t *s = esp_camera_sensor_get();
      if (s && s->set_framesize(s, gList[w]) == 0) {
        gCur = w;
        buildInfo();
        Serial.printf("[cam] size %ux%u\n", resolution[gList[w]].width, resolution[gList[w]].height);
      }
    }
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) { gErrors++; vTaskDelay(pdMS_TO_TICKS(10)); continue; }
    gFrames++;
    int64_t now = esp_timer_get_time();
    if (fb->format == PIXFORMAT_JPEG && now - lastSent >= (int64_t)gMinFrameUs) {
      lastSent = now;
      gCb(fb->buf, fb->len, now);
    }
    esp_camera_fb_return(fb);
  }
}

bool senseCamBegin(uint16_t maxW, uint16_t maxH, uint8_t maxFps, uint8_t quality, bool rotate180,
                   bool mirror, SenseFrameFn cb) {
  gCb = cb;
  gMinFrameUs = maxFps ? 1000000u / maxFps - 2000 : 0;  // a little slack for timing jitter
  camera_config_t c = {};
  c.pin_pwdn = PWDN_GPIO; c.pin_reset = RESET_GPIO; c.pin_xclk = XCLK_GPIO;
  c.pin_sccb_sda = SIOD_GPIO; c.pin_sccb_scl = SIOC_GPIO;
  c.pin_d7 = Y9_GPIO; c.pin_d6 = Y8_GPIO; c.pin_d5 = Y7_GPIO; c.pin_d4 = Y6_GPIO;
  c.pin_d3 = Y5_GPIO; c.pin_d2 = Y4_GPIO; c.pin_d1 = Y3_GPIO; c.pin_d0 = Y2_GPIO;
  c.pin_vsync = VSYNC_GPIO; c.pin_href = HREF_GPIO; c.pin_pclk = PCLK_GPIO;
  c.xclk_freq_hz = 20000000;
  c.ledc_timer = LEDC_TIMER_0; c.ledc_channel = LEDC_CHANNEL_0;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = FRAMESIZE_VGA;  // probe first; restarted below at the chosen size
  c.jpeg_quality = quality;
  c.fb_count = 3;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;
  if (esp_camera_init(&c) != ESP_OK) return false;

  // Which sizes does this sensor offer within the limits?
  sensor_t *s = esp_camera_sensor_get();
  camera_sensor_info_t *info = esp_camera_sensor_get_info(&s->id);
  snprintf(gSensor, sizeof gSensor, "%s", info && info->name ? info->name : "unknown");
  framesize_t maxFs = info ? info->max_size : FRAMESIZE_UXGA;
  gCount = 0;
  for (framesize_t f : kSizes)
    if (f <= maxFs && resolution[f].width <= maxW && resolution[f].height <= maxH) gList[gCount++] = f;
  if (gCount == 0) gList[gCount++] = FRAMESIZE_VGA;

  // Restart at the largest size so the frame buffers are big enough for every size.
  esp_camera_deinit();
  c.frame_size = gList[0];
  if (esp_camera_init(&c) != ESP_OK) return false;
  s = esp_camera_sensor_get();
  bool baseFlip = s->id.PID == OV3660_PID;  // OV3660 modules come up upside down
  s->set_vflip(s, baseFlip ^ rotate180);
  s->set_hmirror(s, rotate180 ^ mirror);
  gCur = 0;
  gActive = true;
  buildInfo();
  xTaskCreatePinnedToCore(grabTask, "cam", 6144, nullptr, 5, nullptr, 1);
  return true;
}

bool senseCamActive() { return gActive; }
bool senseCamGetSize(uint16_t &w, uint16_t &h) {
  if (!gActive) return false;
  w = resolution[gList[gCur]].width; h = resolution[gList[gCur]].height;
  return true;
}
void senseCamNextSize() { if (gActive && gCount > 1) gWant = (gCur + 1) % gCount; }
void senseCamDefaultSize() { if (gActive) gWant = 0; }
const char *senseCamSensor() { return gSensor; }
uint32_t senseCamTakeFrameCount() { uint32_t v = gFrames; gFrames = 0; return v; }
uint32_t senseCamTakeErrorCount() { uint32_t v = gErrors; gErrors = 0; return v; }
const char *senseCamInfoText() { return gInfo; }
