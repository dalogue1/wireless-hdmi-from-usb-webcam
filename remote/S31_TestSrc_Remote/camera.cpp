// USB webcam (UVC) support for the S31 remote.
//
// USB host on the S31's high-speed OTG port (the header's DM/DP pins).
// Picks the largest mode up to 1920x1080 at up to 30 fps -- H.264 when the
// camera has it and the receivers can decode it, MJPEG otherwise -- and hands
// each frame to the sender without copying it.

#include <Arduino.h>
#include <stdarg.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <esp_attr.h>
#include <esp_system.h>

#include "camera.h"
#include "usb/usb_host.h"
#include "usb/uvc_host.h"

#define CAM_MAX_W      1920
#define CAM_MAX_H      1080
#define CAM_MAX_FPS    30
#define CAM_FRAME_BUF  (1024 * 1024)  // per frame buffer (1080p MJPEG frames are ~100-400 KB)
#define CAM_NUM_BUFS   4
#define CAM_MAX_MODES  32

enum EvtType : uint8_t { EV_CONNECTED, EV_DISCONNECTED, EV_NEXT, EV_DEFAULT, EV_PREF, EV_KEYFRAME };
struct Evt { uint8_t type, addr, idx; };

static CamFrameFn gOnFrame;
static QueueHandle_t gEvtQ, gFrameQ;
static uvc_host_stream_hdl_t gStream;
static volatile bool gActive, gPaused, gSenderBusy;
static CamMode gModesJ[CAM_MAX_MODES], gModesH[CAM_MAX_MODES];
static int gCountJ, gCountH, gModeIdx;
static volatile CamFormat gFmt = CAM_MJPEG;
static volatile bool gPreferH264 = false;
static bool gKeyframeUnsupported;
static bool gHasH264;
// Mode list for the format being streamed.
#define gModes (gFmt == CAM_H264 ? gModesH : gModesJ)
#define gModeCount (gFmt == CAM_H264 ? gCountH : gCountJ)
static volatile uint32_t gDrops, gFrames, gFramesAll;
static uint8_t gPolicy = 0;  // 0 auto, 1 h264, 2 mjpeg
static uint16_t gLimW = CAM_MAX_W, gLimH = CAM_MAX_H;
static uint8_t gLimFps = CAM_MAX_FPS;
static char gInfo[3072];
static volatile uint32_t gInfoVer;

static void infoAdd(const char *fmt, ...) {
  size_t l = strlen(gInfo);
  if (l >= sizeof gInfo - 2) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(gInfo + l, sizeof gInfo - l, fmt, ap);
  va_end(ap);
}
static portMUX_TYPE gLock = portMUX_INITIALIZER_UNLOCKED;

static const char *fmtName(int f) {
  switch (f) {
    case UVC_VS_FORMAT_MJPEG: return "MJPEG";
    case UVC_VS_FORMAT_YUY2: return "YUY2";
    case UVC_VS_FORMAT_H264: return "H.264";
    case UVC_VS_FORMAT_H265: return "H.265";
    case UVC_VS_FORMAT_NV12: return "NV12";
  }
  return "other";
}

// ---------------------------------------------------------------- callbacks
static void driverEventCb(const uvc_host_driver_event_data_t *e, void *) {
  if (e->type == UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED) {
    Evt v{EV_CONNECTED, e->device_connected.dev_addr, e->device_connected.uvc_stream_index};
    xQueueSend(gEvtQ, &v, 0);
  }
}

static volatile uint32_t gXferErr, gOverflow, gUnderflow;
// Counters added to the UVC driver for this project (see source/uvc-library)
extern "C" volatile uint32_t uvc_dbg[16];
extern "C" volatile uint32_t uvc_dbg_setup[8];
extern "C" volatile uint32_t uvc_payload_cap;
extern "C" volatile int hcd_isoc_hb_pid_mode;
extern "C" volatile int hcd_last_hb_mult;
static uint16_t gUserCap = 0;  // usb_payload setting: 0 = auto (try high-bandwidth first)
typedef struct { uint16_t len; uint8_t status; uint8_t slot; uint8_t b[4]; } uvc_dbg_sample_t;
extern "C" volatile uvc_dbg_sample_t uvc_dbg_samples[64];
extern "C" volatile uint32_t uvc_dbg_nsamples;
static int64_t gSampleAt;  // when to print the packet samples (0 = done)
static void streamEventCb(const uvc_host_stream_event_data_t *e, void *) {
  switch (e->type) {
    case UVC_HOST_DEVICE_DISCONNECTED: {
      gActive = false;
      Evt v{EV_DISCONNECTED, 0, 0};
      xQueueSend(gEvtQ, &v, 0);
      break;
    }
    case UVC_HOST_TRANSFER_ERROR: gXferErr++; break;
    case UVC_HOST_FRAME_BUFFER_OVERFLOW: gOverflow++; break;
    case UVC_HOST_FRAME_BUFFER_UNDERFLOW: gUnderflow++; break;
    default: break;
  }
}

static volatile int64_t gLastFrameUs;
static bool frameCb(const uvc_host_frame_t *fr, void *) {
  gFrames++;
  gFramesAll++;
  gLastFrameUs = esp_timer_get_time();
  int want = gFmt == CAM_H264 ? UVC_VS_FORMAT_H264 : UVC_VS_FORMAT_MJPEG;
  if (gPaused || fr->vs_format.format != want || fr->data_len == 0) return true;
  uvc_host_frame_t *p = (uvc_host_frame_t *)fr;
  if (xQueueSend(gFrameQ, &p, 0) != pdTRUE) { gDrops++; return true; }
  return false;  // keep it; senderTask returns it
}

// ---------------------------------------------------------------- tasks
static void usbLibTask(void *) {
  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
  }
}

static void senderTask(void *) {
  uvc_host_frame_t *f;
  for (;;) {
    if (xQueueReceive(gFrameQ, &f, portMAX_DELAY) != pdTRUE) continue;
    gSenderBusy = true;
    int64_t t = esp_timer_get_time();
    if (gOnFrame && gActive) gOnFrame(gFmt, f->data, f->data_len, t);
    uvc_host_frame_return(gStream, f);
    gSenderBusy = false;
  }
}

// Wait until every frame we hold has gone back to the driver.
static void drainFrames() {
  gPaused = true;
  uvc_host_frame_t *f;
  for (int i = 0; i < 200; i++) {
    while (xQueueReceive(gFrameQ, &f, 0) == pdTRUE) uvc_host_frame_return(gStream, f);
    if (!gSenderBusy && uxQueueMessagesWaiting(gFrameQ) == 0) break;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

static void addMode(CamMode *list, int &count, unsigned w, unsigned h, unsigned fps) {
  for (int j = 0; j < count; j++)
    if (list[j].w == w && list[j].h == h) return;
  if (count < CAM_MAX_MODES) list[count++] = {(uint16_t)w, (uint16_t)h, (uint8_t)fps};
}
static void sortModes(CamMode *list, int count) {  // largest first
  for (int a = 0; a < count; a++)
    for (int b = a + 1; b < count; b++)
      if ((uint32_t)list[b].w * list[b].h > (uint32_t)list[a].w * list[a].h) {
        CamMode t = list[a]; list[a] = list[b]; list[b] = t;
      }
}

static void buildModeList(uint8_t addr, uint8_t idx) {
  gCountJ = gCountH = 0;
  gHasH264 = false;
  size_t n = 0;
  if (uvc_host_get_frame_list(addr, idx, NULL, &n) != ESP_OK || n == 0) return;
  uvc_host_frame_info_t *list = (uvc_host_frame_info_t *)calloc(n, sizeof(uvc_host_frame_info_t));
  if (!list) return;
  uvc_host_get_frame_list(addr, idx, (uvc_host_frame_info_t(*)[])list, &n);
  Serial.printf("[cam] camera offers %u modes:\n", (unsigned)n);
  gInfo[0] = 0;
  infoAdd("Camera modes (as reported by the camera):\r\n");
  for (size_t i = 0; i < n; i++) {
    const uvc_host_frame_info_t &fi = list[i];
    uint32_t minIv = 0;
    if (fi.interval_type == 0) minIv = fi.interval_min;
    else {
      int k = fi.interval_type < CONFIG_UVC_INTERVAL_ARRAY_SIZE ? fi.interval_type : CONFIG_UVC_INTERVAL_ARRAY_SIZE;
      for (int j = 0; j < k; j++)
        if (fi.interval[j] && (!minIv || fi.interval[j] < minIv)) minIv = fi.interval[j];
    }
    if (!minIv) minIv = fi.default_interval;
    unsigned maxFps = minIv ? (unsigned)(10000000UL / minIv) : 0;
    Serial.printf("  %-6s %4ux%-4u  up to %u fps\n", fmtName(fi.format), fi.h_res, fi.v_res, maxFps);
    infoAdd("  %-6s %4ux%-4u  up to %u fps\r\n", fmtName(fi.format), fi.h_res, fi.v_res, maxFps);
    if (fi.h_res > gLimW || fi.v_res > gLimH) continue;
    unsigned fps = maxFps > gLimFps ? gLimFps : (maxFps ? maxFps : 15);
    if (fi.format == UVC_VS_FORMAT_H264) { gHasH264 = true; addMode(gModesH, gCountH, fi.h_res, fi.v_res, fps); }
    if (fi.format == UVC_VS_FORMAT_MJPEG && !(fi.h_res & 7) && !(fi.v_res & 7)) addMode(gModesJ, gCountJ, fi.h_res, fi.v_res, fps);
  }
  free(list);
  sortModes(gModesJ, gCountJ);
  sortModes(gModesH, gCountH);
  Serial.printf("[cam] H.264 %s on this camera\n", gHasH264 ? "IS available" : "is not available");
  infoAdd("\r\nH.264: %s\r\n", gHasH264 ? "available" : "not available");
  infoAdd("Usable with resolution <= %ux%u: MJPEG %d sizes, H.264 %d sizes\r\n", gLimW, gLimH, gCountJ, gCountH);
  gInfoVer++;
}

static const char *camFmtName(CamFormat f) { return f == CAM_H264 ? "H.264" : "MJPEG"; }

static void armSamples() { uvc_dbg_nsamples = 0; gSampleAt = esp_timer_get_time() + 1500000; }
static void printSamples() {
  unsigned n = uvc_dbg_nsamples > 64 ? 64 : uvc_dbg_nsamples;
  Serial.printf("[usb] first %u packets with data: bytes/status: header-length flags(F=frame-id E=end-of-frame P=pts S=scr X=error H=end-of-header) next-2-bytes\n", n);
  for (unsigned i = 0; i < n; i++) {
    volatile uvc_dbg_sample_t &m = uvc_dbg_samples[i];
    uint8_t fl = m.b[1];
    Serial.printf("  %4u/%u slot%u hl=%3u %c%c%c%c%c%c %02x %02x%s", m.len, m.status, m.slot, m.b[0],
                  (fl & 1) ? 'F' : 'f', (fl & 2) ? 'E' : '-', (fl & 4) ? 'P' : '-', (fl & 8) ? 'S' : '-', (fl & 64) ? 'X' : '-',
                  (fl & 128) ? 'H' : '-', m.b[2], m.b[3], (i % 3 == 2) ? "\n" : " |");
  }
  Serial.println();
}

static void printUsbSetup() {
  Serial.printf("[usb] camera asked for %u bytes per microframe (using up to %u); alt setting %u, packet size %u, "
                "%u transfers of %u bytes (%u packets each)\n",
                (unsigned)uvc_dbg_setup[5], (unsigned)uvc_dbg_setup[6], (unsigned)uvc_dbg_setup[4], (unsigned)uvc_dbg_setup[3],
                (unsigned)uvc_dbg_setup[0], (unsigned)uvc_dbg_setup[1], (unsigned)uvc_dbg_setup[2]);
}

static volatile int64_t gCtlAlive;     // controlTask's last sign of life
static volatile bool gKfPending;        // an EV_KEYFRAME is already queued
static uvc_host_stream_config_t gCfg;   // device + buffers of the connected camera
static volatile bool gSwitching;        // closing one mode and opening the next
static uint8_t gCurFps;                 // frame rate asked of the camera now
static bool gDebug, gFixedFps, gFixedFpsDone;

// Tell the camera to keep its frame rate in dim light (fixed_fps = 1): the
// Camera Terminal's Auto-Exposure Priority control set to 0.
static void applyFixedFps() {
  if (!gFixedFps || gFixedFpsDone || !gStream) return;
  gFixedFpsDone = true;
  uint8_t id = 0;
  bool sup = false;
  if (uvc_host_stream_find_terminal(gStream, UVC_HOST_ITT_CAMERA, &id) != ESP_OK ||
      uvc_host_stream_unit_supports_control(gStream, id, 2, &sup) != ESP_OK || !sup) {
    Serial.println("[cam] fixed_fps: this camera has no frame-rate hold setting -- it keeps choosing its own rate");
    return;
  }
  uint8_t v = 0;
  esp_err_t r = uvc_host_stream_unit_ctrl(gStream, id, 0x03 /* CT_AE_PRIORITY_CONTROL */, UVC_HOST_REQ_SET_CUR, &v, 1);
  if (r == ESP_OK) Serial.println("[cam] fixed_fps: camera told to hold its frame rate (darker in dim light)");
  else Serial.printf("[cam] fixed_fps: camera refused (%s)\n", esp_err_to_name(r));
}

// Stops and closes the current stream; every frame we hold goes back first.
static void closeStream() {
  if (!gStream) return;
  drainFrames();
  uvc_host_stream_close(gStream);
  gStream = NULL;
  gPaused = false;
}

// Opens and starts mode i of format f at fps. Refuses a mode whose USB
// bandwidth is over the current limit (uvc_payload_cap). Every mode change
// closes the stream and opens a new one: changing the format of an open
// stream breaks this board's USB transfers.
static bool openMode(CamFormat f, int i, unsigned fps, bool verbose) {
  gCtlAlive = esp_timer_get_time();
  CamMode *list = f == CAM_H264 ? gModesH : gModesJ;
  gCfg.vs_format = {list[i].w, list[i].h, (float)fps, f == CAM_H264 ? UVC_VS_FORMAT_H264 : UVC_VS_FORMAT_MJPEG};
  uvc_host_stream_hdl_t h = NULL;
  uvc_dbg_setup[5] = 0;
  esp_err_t r = uvc_host_stream_open(&gCfg, pdMS_TO_TICKS(5000), &h);
  if (r != ESP_OK) {
    if (verbose) Serial.printf("[cam] %s %ux%u@%u: camera refused (%s)\n", camFmtName(f), list[i].w, list[i].h, fps, esp_err_to_name(r));
    if (h) uvc_host_stream_close(h);
    return false;
  }
  uint32_t asked = uvc_dbg_setup[5];
  if (uvc_payload_cap && asked > uvc_payload_cap) {
    if (verbose || gDebug)
      Serial.printf("[cam] %s %ux%u@%u: camera wants %u bytes per microframe -- over the %u limit\n", camFmtName(f),
                    list[i].w, list[i].h, fps, (unsigned)asked, (unsigned)uvc_payload_cap);
    uvc_host_stream_close(h);
    return false;
  }
  r = uvc_host_stream_start(h);
  if (r != ESP_OK) {
    Serial.printf("[cam] %s %ux%u@%u would not start (%s)\n", camFmtName(f), list[i].w, list[i].h, fps, esp_err_to_name(r));
    uvc_host_stream_close(h);
    return false;
  }
  gStream = h; gFmt = f; gModeIdx = i; gCurFps = fps; gPaused = false; gActive = true;
  gLastFrameUs = esp_timer_get_time();
  applyFixedFps();
  return true;
}

// Mode i at its full rate, else the lower rates that fit the USB limit.
static bool openModeFit(CamFormat f, int i) {
  CamMode *list = f == CAM_H264 ? gModesH : gModesJ;
  const unsigned rates[4] = {list[i].fps, 15, 10, 5};
  for (int q = 0; q < 4; q++) {
    if (!rates[q] || rates[q] > list[i].fps || (q && rates[q] >= list[i].fps)) continue;
    if (openMode(f, i, rates[q], false)) return true;
  }
  return false;
}

static void announce() {
  CamMode *list = gFmt == CAM_H264 ? gModesH : gModesJ;
  Serial.printf("[cam] streaming %s %ux%u @ %u fps\n", camFmtName(gFmt), list[gModeIdx].w, list[gModeIdx].h, gCurFps);
  if (gDebug) { printUsbSetup(); armSamples(); }
}

// Close the stream and open format f starting at mode `from`, going to
// smaller modes (wrapping round) until one streams. Returns false if none did.
static bool switchTo(CamFormat f, int from) {
  int count = f == CAM_H264 ? gCountH : gCountJ;
  if (!count) return false;
  gSwitching = true;  // keeps the test patterns off during the change
  gActive = false;
  closeStream();
  bool ok = false;
  for (int k = 0; k < count && !ok; k++) ok = openModeFit(f, (from + k) % count);
  gSwitching = false;
  if (ok) announce();
  return ok;
}

static CamFormat wantedFormat() {
  if (gPolicy == 2 || !gCountH) return CAM_MJPEG;
  if (gPolicy == 1) return CAM_H264;
  return gPreferH264 ? CAM_H264 : CAM_MJPEG;
}

// Every 5 s while streaming: problems from the USB side (everything with
// debug = 1). If no frame came for 6 s, step to the next smaller mode, and
// after the last one to the other format.
static uint32_t dbg0[16];
static uint32_t wdLastFrames, wdErr0, wdOvf0, wdUnf0;
static int64_t wdLastProgress, wdLastReport;
static int wdTried;
static void streamWatch() {
  if (!gStream || gPaused) { wdLastProgress = esp_timer_get_time(); return; }
  int64_t now = esp_timer_get_time();
  if (gSampleAt && now >= gSampleAt) { gSampleAt = 0; printSamples(); }
  uint32_t f = gFramesAll;
  if (f != wdLastFrames) { wdLastFrames = f; wdLastProgress = now; wdTried = 0; }
  if (now - wdLastReport >= 5000000) {
    wdLastReport = now;
    uint32_t xe = gXferErr - wdErr0, ov = gOverflow - wdOvf0, un = gUnderflow - wdUnf0;
    wdErr0 = gXferErr; wdOvf0 = gOverflow; wdUnf0 = gUnderflow;
    uint32_t d[16];
    for (int i = 0; i < 16; i++) { d[i] = uvc_dbg[i] - dbg0[i]; dbg0[i] = uvc_dbg[i]; }
    if (gDebug) {
      Serial.printf("[cam] last 5 s: %u frames total so far, USB transfer errors +%u, frame too big +%u, frame cut short +%u\n",
                    (unsigned)f, (unsigned)xe, (unsigned)ov, (unsigned)un);
      Serial.printf("[usb] last 5 s: transfers %u, packets ok %u (%u KB) empty %u, errors %u, overflow %u, stall %u, skipped %u, "
                    "bad header %u, camera error flag %u | frames done %u, thrown away %u | restart failures %u",
                    (unsigned)d[0], (unsigned)d[1], (unsigned)(d[13] / 1024), (unsigned)d[12], (unsigned)d[2], (unsigned)d[3],
                    (unsigned)d[4], (unsigned)d[5], (unsigned)d[6], (unsigned)d[7], (unsigned)d[8], (unsigned)d[9],
                    (unsigned)d[10]);
      if (d[10]) Serial.printf(" (last: %s)", esp_err_to_name((esp_err_t)uvc_dbg[11]));
      Serial.println();
    } else if (xe + ov + un + d[2] + d[3] + d[6] + d[9]) {
      Serial.printf("[cam] last 5 s: %u frames done, %u thrown away, USB errors %u (debug = 1 in CONFIG.TXT for details)\n",
                    (unsigned)d[8], (unsigned)d[9], (unsigned)(xe + d[2] + d[3] + d[6]));
    }
  }
  if (now - wdLastProgress < 6000000) return;
  wdLastProgress = now;
  int count = gModeCount;
  if (wdTried >= count + (gFmt == CAM_H264 ? gCountJ : gCountH)) {
    if (wdTried++ == count + (gFmt == CAM_H264 ? gCountJ : gCountH))
      Serial.println("[cam] no frames in any mode -- the camera opens but sends nothing");
    return;
  }
  wdTried++;
  if (wdTried < count) {
    CamMode *list = gFmt == CAM_H264 ? gModesH : gModesJ;
    int next = (gModeIdx + 1) % count;
    Serial.printf("[cam] no frames from the camera for 6 s -- trying %s %ux%u\n", camFmtName(gFmt), list[next].w, list[next].h);
    if (!switchTo(gFmt, next)) Serial.println("[cam] no other mode would start");
  } else {
    CamFormat other = gFmt == CAM_H264 ? CAM_MJPEG : CAM_H264;
    if (other == CAM_H264 && gPolicy != 1 && !gPreferH264) other = gFmt;  // the Pi can't decode H.264
    if (other != gFmt && (other == CAM_H264 ? gCountH : gCountJ)) {
      Serial.printf("[cam] no frames in any %s mode -- trying %s\n", camFmtName(gFmt), camFmtName(other));
      switchTo(other, 0);
    } else {
      wdTried = count + (gFmt == CAM_H264 ? gCountJ : gCountH);
    }
  }
}

static void controlTask(void *) {
  Evt e;
  for (;;) {
    gCtlAlive = esp_timer_get_time();
    streamWatch();
    if (xQueueReceive(gEvtQ, &e, pdMS_TO_TICKS(1000)) != pdTRUE) continue;
    switch (e.type) {
      case EV_CONNECTED: {
        if (gStream) break;  // already streaming from a camera
        Serial.printf("\n[cam] USB camera connected (address %u)\n", e.addr);
        buildModeList(e.addr, e.idx);
        gFmt = wantedFormat();
        if (gModeCount == 0) gFmt = CAM_MJPEG;
        if (gModeCount == 0) { Serial.printf("[cam] no usable MJPEG/H.264 mode (<= %ux%u) -- not streaming\n", gLimW, gLimH); break; }
        gCfg = {};
        gCfg.event_cb = streamEventCb;
        gCfg.frame_cb = frameCb;
        gCfg.usb.dev_addr = e.addr;
        gCfg.usb.uvc_stream_index = e.idx;
        gCfg.advanced.number_of_frame_buffers = CAM_NUM_BUFS;
        gCfg.advanced.frame_size = CAM_FRAME_BUF;
        gCfg.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM;
        gCfg.advanced.number_of_urbs = 4;
        gCfg.advanced.urb_size = 0;
        gFixedFpsDone = false;
        wdTried = 0;
        bool ok = false;
        // Auto (usb_payload = 0): first try the best mode at the bandwidth the
        // camera asks for, high-bandwidth (2-3 packets per microframe) included.
        // Keep it if frames come through; else retry with the other data-PID
        // start, then fall back to modes that fit one packet (1024 bytes).
        if (gUserCap == 0) {
          CamFormat f = gFmt;
          CamMode *list = f == CAM_H264 ? gModesH : gModesJ;
          uvc_payload_cap = 0;
          for (int pm = 0; pm < 2 && !ok; pm++) {
            hcd_isoc_hb_pid_mode = pm;
            if (!openMode(f, 0, list[0].fps, true)) break;
            if (gDebug)
              Serial.printf("[cam] trying %s %ux%u @ %u fps at full USB bandwidth (%u bytes per microframe, %d packet%s, PID start %s)\n",
                            camFmtName(f), list[0].w, list[0].h, list[0].fps, (unsigned)uvc_dbg_setup[5], hcd_last_hb_mult,
                            hcd_last_hb_mult > 1 ? "s" : "", pm ? "DATA2/1" : "DATA0");
            uint32_t f0 = uvc_dbg[8], b0 = uvc_dbg[6];
            vTaskDelay(pdMS_TO_TICKS(3000));
            uint32_t done = uvc_dbg[8] - f0, bad = uvc_dbg[6] - b0;
            if (done >= 10) { ok = true; break; }
            Serial.printf("[cam] %s %ux%u@%u at full USB bandwidth: only %u frames in 3 s (%u bad packets) -- %s\n",
                          camFmtName(f), list[0].w, list[0].h, list[0].fps, (unsigned)done, (unsigned)bad,
                          pm == 0 ? "trying the other packet numbering" : "falling back to one USB packet per microframe");
            gSwitching = true; gActive = false;
            closeStream();
            gSwitching = false;
          }
          if (!ok) { hcd_isoc_hb_pid_mode = 0; uvc_payload_cap = 1024; }
        }
        // Largest picture at 30 or 15 fps whose USB bandwidth fits; only if none
        // fits, 10 then 5 fps. H.264 before MJPEG when the Pi can decode it.
        if (!ok) {
          CamFormat order[2] = {gFmt, gFmt == CAM_H264 ? CAM_MJPEG : CAM_H264};
          const unsigned tierFps[3][2] = {{30, 15}, {10, 0}, {5, 0}};
          for (int t = 0; t < 3 && !ok; t++)
            for (int fi = 0; fi < 2 && !ok; fi++) {
              CamFormat f = order[fi];
              CamMode *list = f == CAM_H264 ? gModesH : gModesJ;
              int count = f == CAM_H264 ? gCountH : gCountJ;
              for (int i = 0; i < count && !ok; i++)
                for (int q = 0; q < 2 && !ok; q++) {
                  unsigned fps = tierFps[t][q];
                  if (!fps || fps > list[i].fps) continue;
                  ok = openMode(f, i, fps, false);
                }
            }
          if (!ok) Serial.println("[cam] no camera mode fits the USB bandwidth -- not streaming (test patterns continue)");
        }
        if (ok) announce();
        break;
      }
      case EV_DISCONNECTED:
        Serial.println("\n[cam] camera disconnected -- back to test patterns");
        gActive = false;
        closeStream();
        gKeyframeUnsupported = false;
        gPaused = false;
        break;
      case EV_NEXT:
        if (gStream && gModeCount > 1 && !switchTo(gFmt, (gModeIdx + 1) % gModeCount))
          Serial.println("[cam] no mode would start");
        break;
      case EV_DEFAULT:
        if (gStream && gModeIdx != 0 && !switchTo(gFmt, 0)) Serial.println("[cam] no mode would start");
        break;
      case EV_PREF: {
        if (!gStream) break;
        CamFormat w = wantedFormat();
        if (w != gFmt) {
          CamFormat old = gFmt;
          Serial.printf("[cam] receivers %s H.264 -> switching to %s\n", gPreferH264 ? "can decode" : "can't decode", camFmtName(w));
          if (!switchTo(w, 0)) {
            if (w == CAM_H264) gCountH = 0;  // camera refused: stay on MJPEG
            switchTo(old, 0);
          }
        }
        break;
      }
      case EV_KEYFRAME:
        gKfPending = false;
        if (gStream && gFmt == CAM_H264 && !gKeyframeUnsupported) {
          esp_err_t r = uvc_host_stream_request_key_frame(gStream);
          if (r == ESP_ERR_NOT_SUPPORTED) {
            gKeyframeUnsupported = true;
            if (gDebug) Serial.println("[cam] camera can't send keyframes on request -- recovery waits for its own keyframe interval");
          }
        }
        break;
    }
  }
}

static bool acceptAllDevices(const usb_device_desc_t *, uint8_t *bConfigurationValue) {
  *bConfigurationValue = 1;
  return true;
}

// ---------------------------------------------------------------- API
void camSetUsbPayloadCap(uint16_t bytes) { gUserCap = bytes; uvc_payload_cap = bytes; }
void camSetOptions(bool fixedFps, bool debug) { gFixedFps = fixedFps; gDebug = debug; }

void camConfigure(uint8_t policy, uint16_t maxW, uint16_t maxH, uint8_t maxFps) {
  gPolicy = policy;
  gLimW = maxW > CAM_MAX_W ? CAM_MAX_W : maxW;
  gLimH = maxH > CAM_MAX_H ? CAM_MAX_H : maxH;
  gLimFps = maxFps > CAM_MAX_FPS ? CAM_MAX_FPS : maxFps;
}

const char *camInfoText(uint32_t *version) {
  if (version) *version = gInfoVer;
  return gInfo;
}


// ---------------------------------------------------------------- recovery
// 0.8.2: once the camera has streamed, the S31 must not stay on test patterns
// while a camera is plugged in. Seen once after 15 min (with usb_mic = 1):
// back to test patterns, and replugging the camera didn't help; only a restart
// did. Until the cause is found, the S31 restarts itself in that case, and if
// the camera task stops responding. The reason survives the restart and is
// printed at boot. At most 5 such restarts in a row (the count clears after
// 10 min of camera picture).
#define HEALTH_MAGIC 0x57434831u
RTC_NOINIT_ATTR static uint32_t rtcMagic, rtcRestarts, rtcReason;
static bool gEverStreamed;
static const char *reasonText(uint32_t r) {
  return r == 1 ? "the camera task stopped responding"
       : r == 2 ? "the camera was plugged in but not streaming for 45 s"
       : "unknown";
}
static void healthTask(void *) {
  int64_t noCamSince = 0, streamSince = 0;
  bool saidLimit = false;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    int64_t now = esp_timer_get_time();
    uint32_t why = 0;
    if (now - gCtlAlive > 30000000) why = 1;
    if (camActive()) {
      gEverStreamed = true;
      noCamSince = 0;
      if (!streamSince) streamSince = now;
      if (now - streamSince > 600000000LL && rtcRestarts) rtcRestarts = 0;
    } else {
      streamSince = 0;
      usb_host_lib_info_t info = {};
      bool plugged = usb_host_lib_info(&info) == ESP_OK && info.num_devices > 0;
      if (!gEverStreamed || !plugged) noCamSince = 0;
      else {
        if (!noCamSince) noCamSince = now;
        if (now - noCamSince > 45000000) why = 2;
      }
    }
    if (!why) continue;
    if (rtcRestarts >= 5) {
      if (!saidLimit) Serial.printf("[cam] %s -- not restarting again (5 restarts in a row); unplug the S31 to reset\n", reasonText(why));
      saidLimit = true;
      continue;
    }
    rtcRestarts++;
    rtcReason = why;
    Serial.printf("\n[cam] %s -- restarting the S31 to recover (restart %u of 5 allowed in a row)\n", reasonText(why), (unsigned)rtcRestarts);
    Serial.flush();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
  }
}

void camBegin(CamFrameFn onFrame) {
  gOnFrame = onFrame;
  gEvtQ = xQueueCreate(8, sizeof(Evt));
  gFrameQ = xQueueCreate(CAM_NUM_BUFS, sizeof(uvc_host_frame_t *));

  usb_host_config_t hc = {};
  hc.skip_phy_setup = false;
  hc.intr_flags = ESP_INTR_FLAG_LEVEL1;
#if CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
  // The core is built with this option: a host installed WITHOUT a filter
  // callback cancels the enumeration of every device (see UsbMic.cpp).
  hc.enum_filter_cb = acceptAllDevices;
#endif
  esp_err_t r = usb_host_install(&hc);
  if (r != ESP_OK) { Serial.printf("[cam] USB host install failed: %s\n", esp_err_to_name(r)); return; }
  xTaskCreatePinnedToCore(usbLibTask, "usblib", 4096, NULL, 10, NULL, 0);

  uvc_host_driver_config_t dc = {};
  dc.driver_task_stack_size = 6 * 1024;
  dc.driver_task_priority = 9;
  dc.xCoreID = 0;
  dc.create_background_task = true;
  dc.event_cb = driverEventCb;
  r = uvc_host_install(&dc);
  if (r != ESP_OK) { Serial.printf("[cam] UVC driver install failed: %s\n", esp_err_to_name(r)); return; }
  xTaskCreatePinnedToCore(controlTask, "camctl", 6144, NULL, 6, NULL, 0);
  xTaskCreatePinnedToCore(senderTask, "camsend", 8192, NULL, 5, NULL, 1);
  if (rtcMagic != HEALTH_MAGIC || esp_reset_reason() == ESP_RST_POWERON) { rtcMagic = HEALTH_MAGIC; rtcRestarts = 0; rtcReason = 0; }
  if (rtcReason) {
    Serial.printf("[cam] the S31 restarted itself to recover the camera (%s); restarts in a row: %u\n", reasonText(rtcReason), (unsigned)rtcRestarts);
    rtcReason = 0;
  }
  gCtlAlive = esp_timer_get_time();
  xTaskCreatePinnedToCore(healthTask, "camhealth", 3072, NULL, 4, NULL, 1);
  Serial.println("[cam] USB host ready -- plug a UVC webcam into the USB-A socket");
}

bool camActive() { return (gActive && gStream != NULL) || gSwitching; }

int camState() {
  if (!camActive()) return 0;
  if (gSwitching || !gStream) return 1;
  return esp_timer_get_time() - gLastFrameUs < 2000000 ? 1 : 2;
}

bool camGetMode(CamMode &m, bool &h264, char *name, size_t nameLen) {
  if (!camActive()) return false;
  m = gModes[gModeIdx];
  if (gCurFps) m.fps = gCurFps;
  h264 = gHasH264;
  if (name && nameLen) snprintf(name, nameLen, "%s", camFmtName(gFmt));
  return true;
}

void camNextMode() { Evt v{EV_NEXT, 0, 0}; xQueueSend(gEvtQ, &v, 0); }
CamFormat camFormat() { return gFmt; }
void camSetPreferH264(bool yes) {
  if (yes == gPreferH264) return;
  gPreferH264 = yes;
  Evt v{EV_PREF, 0, 0};
  xQueueSend(gEvtQ, &v, 0);
}
void camRequestKeyframe() {
  // At most one queued: a flood of requests must not crowd out plug events.
  if (gKfPending || gKeyframeUnsupported) return;
  gKfPending = true;
  Evt v{EV_KEYFRAME, 0, 0};
  if (xQueueSend(gEvtQ, &v, 0) != pdTRUE) gKfPending = false;
}
void camDefaultMode() { Evt v{EV_DEFAULT, 0, 0}; xQueueSend(gEvtQ, &v, 0); }

uint32_t camTakeDropCount() {
  portENTER_CRITICAL(&gLock);
  uint32_t d = gDrops + gUnderflow + gOverflow;
  gDrops = gUnderflow = gOverflow = 0;
  portEXIT_CRITICAL(&gLock);
  return d;
}
uint32_t camTakeFrameCount() {
  portENTER_CRITICAL(&gLock);
  uint32_t f = gFrames;
  gFrames = 0;
  portEXIT_CRITICAL(&gLock);
  return f;
}
