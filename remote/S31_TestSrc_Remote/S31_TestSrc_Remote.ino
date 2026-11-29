// wireless-hdmi-from-usb-webcam -- S31 remote
//
// Streams a USB webcam (up to 1920x1080) over the S31's own SoftAP to the
// Pi Zero 2W HDMI receiver: H.264 (RFC 6184) when the camera offers it and
// every receiver says it can decode it, otherwise MJPEG (RFC 2435). With no webcam
// plugged in it streams built-in test patterns and a video clip instead.
//
//  - SoftAP "WebcamExt-1" (password "webcamext"), channel from CONFIG.TXT, 192.168.4.1
//  - Every device that joins gets the stream by unicast UDP to port 5004
//  - Webcam plugged in: BOOT click = next camera resolution,
//    BOOT hold (1.5 s) = back to the default size
//  - No webcam: test patterns cycle every 5 s; BOOT click = restart as a USB
//    drive (CONFIG.TXT / INFO.TXT) on the USB-A socket; eject it to save
//  - RGB LED: blue = no local unit, green = streaming, red = send drops,
//    white flash = test changed (orange flash on a manual step)
//  - Stats once per second on the UART port (115200 baud)
//
// Test media lives in the "assets" flash partition (tools/make_assets.py).

#include <WebcamHDMI_Common.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_partition.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <lwip/sockets.h>

#include <adpcm.h>
#include "camera.h"
#include "UsbMic.h"
#include <drive.h>
#include <settings.h>
#include <tempsense.h>
#include <rtp_h264.h>
#include <rtp_jpeg.h>

// ---------------- settings ----------------
#define AP_SSID        "WebcamExt-1"
#define AP_PASS        "webcamext"
#define AP_CHANNEL     6        // default; config.txt "channel" overrides
#define RTP_PORT       5004
#define HELLO_PORT     5005     // receivers report what they can decode here
#define TEST_SECONDS   5
#define BOOT_PIN       61       // DevKitC-3: BOOT button (header pin "61")
#define USE_HT40       0        // 1 = 40 MHz channel (faster, more interference)
#define MAX_RECEIVERS  4
#define FW_VERSION     "0.8.4"

// ---------------- settings ----------------
static Preferences gPrefs;
static Settings gSet;
static String gConfigText;
static char gSetWarn[512];

static void saveConfigText(const char *text) { gPrefs.putString("config", text); }

// ---------------- chip temperature ----------------
static float gTempBoot = NAN;            // read first thing at power-up (off and on)
static float gTempNow = NAN, gTempPeak = NAN;   // continuous mode only
static String fmtTemp(float c) {
  if (isnan(c)) return String("not available");
  char b[32];
  snprintf(b, sizeof b, "%.1f C (%.0f F)", c, c * 9 / 5 + 32);
  return String(b);
}
static String fmtUptime(uint32_t s) {
  char b[32];
  if (s >= 3600) snprintf(b, sizeof b, "%luh %02lum", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
  else snprintf(b, sizeof b, "%lum %02lus", (unsigned long)(s / 60), (unsigned long)(s % 60));
  return String(b);
}
static void ledRaw(uint32_t rgb) { rgbLedWrite(RGB_BUILTIN, rgb >> 16, (rgb >> 8) & 0xFF, rgb & 0xFF); }

static const char *audioCompName(uint8_t c) { return c == 0 ? "none" : c == 1 ? "low" : "high"; }

static String infoText() {
  String t = "wireless-hdmi-from-usb-webcam remote v" FW_VERSION "\r\n\r\n";
  t += "Settings in CONFIG.TXT: ";
  t += gSetWarn[0] ? "problems found (defaults used for these):\r\n" : "OK\r\n";
  t += gSetWarn;
  char b[240];
  snprintf(b, sizeof b, "\r\nIn use: format=%s resolution<=%ux%u fps<=%u show_stats=%u channel=%u temp_sensor=%u "
           "usb_mic=%u audio_compression=%s fixed_fps=%u usb_payload=%u debug=%u\r\n\r\n",
           gSet.format == FMT_H264 ? "h264" : gSet.format == FMT_MJPEG ? "mjpeg" : "auto",
           gSet.maxW, gSet.maxH, gSet.fps, gSet.showStats, gSet.channel, gSet.tempSensor, gSet.usbMic,
           audioCompName(gSet.audioComp), gSet.fixedFps,
           gSet.usbPayload, gSet.debug);
  t += b;
  t += "Chip temperature:\r\n";
  t += "  Now (drive mode starting): " + fmtTemp(gTempBoot) + "\r\n";
  float last = gPrefs.getFloat("t_last", NAN);
  if (!isnan(last))
    t += "  Just before switching to this drive: " + fmtTemp(last) + " after " +
         fmtUptime(gPrefs.getUInt("t_last_up", 0)) + " running\r\n";
  float peak = gPrefs.getFloat("t_peak", NAN);
  if (!isnan(peak)) t += "  Highest seen with temp_sensor = 1: " + fmtTemp(peak) + "\r\n";
  t += "\r\n";
  String cam = gPrefs.getString("caminfo", "");
  t += cam.length() ? "Last camera connected:\r\n" + cam : String("No camera has been connected yet.\r\n");
  String mic = gPrefs.getString("micinfo", "");
  if (mic.length()) t += "\r\nMicrophone (last USB audio device):\r\n" + mic;
  return t;
}

// ---------------- assets ----------------
struct __attribute__((packed)) AssetHdr { char magic[4]; uint32_t tests, frames, dataOff; };
struct __attribute__((packed)) AssetTest {
  char name[32]; uint16_t w, h, fps, rsvd; uint32_t first, count, avgKbps;
};
struct __attribute__((packed)) AssetFrame { uint32_t off, len; };

static const esp_partition_t *gPart;
static AssetHdr gHdr;
static AssetTest *gTests;
static AssetFrame *gFrames;
static uint8_t *gFrameBuf;
static uint32_t gFrameBufSize;

// ---------------- receivers ----------------
struct Receiver { bool used; uint8_t mac[6]; sockaddr_in addr; };
static Receiver gRx[MAX_RECEIVERS];
static portMUX_TYPE gRxLock = portMUX_INITIALIZER_UNLOCKED;
static int gSock = -1;

// ---------------- state / stats ----------------
static volatile int gTest = 0;
static volatile bool gAuto = true;
static volatile uint32_t gTestStartMs = 0;
static volatile uint32_t gStatFrames = 0, gStatBytes = 0, gStatPkts = 0, gStatDrops = 0,
                         gStatLate = 0;
static volatile uint32_t gFlashUntil = 0;
static volatile uint32_t gFlashColor = 0;

static int receiverCount() {
  int n = 0;
  portENTER_CRITICAL(&gRxLock);
  for (auto &r : gRx) n += r.used;
  portEXIT_CRITICAL(&gRxLock);
  return n;
}

static void onWiFiEvent(arduino_event_id_t ev, arduino_event_info_t info) {
  if (ev == ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED) {
    const uint8_t *mac = info.wifi_ap_staipassigned.mac;
    portENTER_CRITICAL(&gRxLock);
    Receiver *slot = nullptr;
    for (auto &r : gRx) if (r.used && !memcmp(r.mac, mac, 6)) slot = &r;
    if (!slot) for (auto &r : gRx) if (!r.used) { slot = &r; break; }
    if (slot) {
      slot->used = true;
      memcpy(slot->mac, mac, 6);
      memset(&slot->addr, 0, sizeof slot->addr);
      slot->addr.sin_family = AF_INET;
      slot->addr.sin_port = htons(RTP_PORT);
      slot->addr.sin_addr.s_addr = info.wifi_ap_staipassigned.ip.addr;
    }
    portEXIT_CRITICAL(&gRxLock);
    Serial.printf("[rx] local unit joined: " IPSTR " (%s)\n",
                  IP2STR(&info.wifi_ap_staipassigned.ip), slot ? "streaming" : "ignored, too many");
  } else if (ev == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
    const uint8_t *mac = info.wifi_ap_stadisconnected.mac;
    portENTER_CRITICAL(&gRxLock);
    for (auto &r : gRx) if (r.used && !memcmp(r.mac, mac, 6)) r.used = false;
    portEXIT_CRITICAL(&gRxLock);
    Serial.printf("[rx] local unit left: %02x:%02x:%02x:%02x:%02x:%02x\n",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  }
}

// Sends one RTP packet to every receiver. Retries briefly when the
// Wi-Fi TX queue is full; counts a drop if it still can't be queued.
static bool sendToAll(const uint8_t *pkt, size_t len, void *) {
  Receiver snap[MAX_RECEIVERS];
  portENTER_CRITICAL(&gRxLock);
  memcpy(snap, gRx, sizeof snap);
  portEXIT_CRITICAL(&gRxLock);
  for (auto &r : snap) {
    if (!r.used) continue;
    // When the Wi-Fi queue is full, wait for room. H.264 from the camera loses
    // the picture until the next keyframe (often 10+ s) if one packet is
    // dropped, and at a few Mbps it can afford to wait up to 250 ms.
    int tries = 0, maxTries = (len > 1 && (pkt[1] & 0x7F) == 96) ? 250 : 40;
    while (sendto(gSock, pkt, len, 0, (sockaddr *)&r.addr, sizeof r.addr) < 0) {
      if ((errno != ENOMEM && errno != EAGAIN) || ++tries > maxTries) { gStatDrops++; break; }
      vTaskDelay(1);
    }
  }
  gStatPkts++;
  gStatBytes += len;
  return true;
}

// One RTP sender shared by the test-pattern task and the camera.
static rtpjpeg::Sender *gTx;
static SemaphoreHandle_t gTxLock;
static volatile uint32_t gStatBadJpeg = 0;

static void sendJpeg(const uint8_t *jpg, size_t len, int64_t nowUs) {
  rtpjpeg::JpegInfo ji{};
  rtpjpeg::ParseResult pr = rtpjpeg::parse(jpg, len, ji);
  if (pr != rtpjpeg::PARSE_OK) {
    static uint32_t lastMs = 0;
    gStatBadJpeg++;
    if (millis() - lastMs > 2000) { lastMs = millis(); Serial.printf("[err] JPEG not sendable: %s\n", rtpjpeg::parseResultName(pr)); }
    return;
  }
  xSemaphoreTake(gTxLock, portMAX_DELAY);
  gTx->sendFrame(ji, (uint32_t)(nowUs * 9 / 100), sendToAll, nullptr);
  xSemaphoreGive(gTxLock);
  gStatFrames++;
}

static rtph264::Sender *gTx264;
static volatile uint32_t gStatIdr = 0;

// Camera frame callback (runs in the camera sender task).
static void onCamFrame(CamFormat fmt, const uint8_t *data, size_t len, int64_t arrivalUs) {
  if (receiverCount() == 0) return;
  if (fmt == CAM_MJPEG) { sendJpeg(data, len, arrivalUs); return; }
  xSemaphoreTake(gTxLock, portMAX_DELAY);
  int n = gTx264->sendAccessUnit(data, len, (uint32_t)(arrivalUs * 9 / 100), sendToAll, nullptr);
  bool idr = gTx264->lastWasKeyframe();
  xSemaphoreGive(gTxLock);
  if (n > 0) { gStatFrames++; if (idr) gStatIdr++; }
}

// ---------------- audio: camera mic (or a test beep), RTP PT 97 ----------------
// Coding follows audio_compression (see adpcm.h): high = IMA ADPCM (20 ms
// packets), low = 8-bit mu-law, none = 16-bit PCM; the last two are split
// into packets of at most 1400 bytes.
static volatile uint32_t gStatAudioPkts = 0;

static void sendAudioPacket(const int16_t *pcm, int frames, int ch, int rate, adpcm_state *st, int64_t startUs) {
  static uint16_t seq = (uint16_t)esp_random();
  static const uint32_t ssrc = esp_random();
  static uint8_t pkt[12 + 1400];
  const int codec = gSet.audioComp == 0 ? AUDIO_CODEC_PCM16 : gSet.audioComp == 1 ? AUDIO_CODEC_ULAW : AUDIO_CODEC_ADPCM;
  const int fb = audio_frame_bytes(codec, ch);
  const int per = fb ? (1400 - 6) / fb : frames;  // frames per packet
  for (int done = 0; done < frames;) {
    int n = frames - done < per ? frames - done : per;
    uint32_t ts = (uint32_t)((startUs + (int64_t)done * 1000000 / rate) * 9 / 100);
    pkt[0] = 0x80; pkt[1] = 97;
    pkt[2] = seq >> 8; pkt[3] = seq; seq++;
    pkt[4] = ts >> 24; pkt[5] = ts >> 16; pkt[6] = ts >> 8; pkt[7] = ts;
    pkt[8] = ssrc >> 24; pkt[9] = ssrc >> 16; pkt[10] = ssrc >> 8; pkt[11] = ssrc;
    int len = codec == AUDIO_CODEC_ADPCM ? adpcm_packet_encode(pkt + 12, pcm + done * ch, n, ch, rate, st)
                                         : audio_packet_encode_raw(pkt + 12, codec, pcm + done * ch, n, ch, rate);
    sendToAll(pkt, 12 + len, nullptr);
    gStatAudioPkts++;
    done += n;
  }
}

static void audioTask(void *) {
  static int32_t raw[2 * 960];  // 20 ms at up to 48 kHz stereo (left-aligned int32)
  static int16_t pcm[2 * 960];
  adpcm_state st[2] = {};
  int lastRate = 0;
  size_t have = 0;  // int32 values collected toward the current packet
  int64_t next = esp_timer_get_time();
  uint32_t tonePhase = 0;
  for (;;) {
    int64_t now = esp_timer_get_time();
    if (usbmic::streaming()) {
      int rate = (int)usbmic::status().rate;
      if (rate < 8000 || rate > 48000) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
      if (rate != lastRate) { memset(st, 0, sizeof st); lastRate = rate; have = 0; }
      size_t need = 2 * (size_t)(rate / 50);  // stereo values per 20 ms packet
      have += usbmic::read(raw + have, need - have, 30);
      if (have < need) continue;
      have = 0;
      // A mono webcam mic arrives as identical left/right: send one channel.
      const int ch = usbmic::status().channels == 1 ? 1 : 2;
      const int frames = rate / 50;
      for (int i = 0; i < frames; i++) {
        if (ch == 2) { pcm[2 * i] = (int16_t)(raw[2 * i] >> 16); pcm[2 * i + 1] = (int16_t)(raw[2 * i + 1] >> 16); }
        else pcm[i] = (int16_t)(raw[2 * i] >> 16);
      }
      int64_t startUs = esp_timer_get_time() - 20000;
      if (receiverCount()) sendAudioPacket(pcm, frames, ch, rate, st, startUs);
      continue;
    }
    have = 0;
    if (!camActive() && receiverCount()) {
      // Test-pattern mode: 32 kHz mono, a 1 kHz beep for 100 ms every second.
      if (now < next) { vTaskDelay(pdMS_TO_TICKS((next - now) / 1000 + 1)); continue; }
      const int r = 32000, frames = 640;
      for (int i = 0; i < frames; i++) {
        uint32_t t = tonePhase + i;
        bool on = (t % r) < r / 10;
        int16_t v = on ? (int16_t)(8000 * sinf(2 * 3.14159265f * 1000.0f * (float)(t % r) / r)) : 0;
        pcm[i] = v;
      }
      if (lastRate != r) { memset(st, 0, sizeof st); lastRate = r; }
      sendAudioPacket(pcm, frames, 1, r, st, next);
      tonePhase += frames;
      next += 20000;
      continue;
    }
    next = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ---------------- receiver hello / keyframe requests (UDP 5005) ----------------
// The Pi receiver sends "WXR1 h264=<0|1> jpeg=1 kf=<n> ver=<v>" once a second.
struct Hello { bool used; uint32_t ip; bool h264; uint32_t kf; uint32_t lastMs; char ver[12]; };
static Hello gHello[MAX_RECEIVERS];
static int gHelloSock = -1;

static void pollHellos() {
  char buf[128];
  sockaddr_in from;
  socklen_t fl = sizeof from;
  int n;
  while ((n = recvfrom(gHelloSock, buf, sizeof buf - 1, MSG_DONTWAIT, (sockaddr *)&from, &fl)) > 0) {
    buf[n] = 0;
    if (strncmp(buf, "WXR1", 4)) continue;
    const char *p = strstr(buf, "h264=");
    const char *k = strstr(buf, "kf=");
    const char *v = strstr(buf, "ver=");
    bool h264 = p && p[5] == '1';
    uint32_t kf = k ? strtoul(k + 3, nullptr, 10) : 0;
    Hello *h = nullptr;
    for (auto &e : gHello) if (e.used && e.ip == from.sin_addr.s_addr) h = &e;
    bool fresh = false;
    if (!h) for (auto &e : gHello) if (!e.used) { h = &e; fresh = true; break; }
    if (!h) continue;
    if (fresh || h->kf != kf) camRequestKeyframe();  // new receiver, or it lost packets
    if (fresh || h->h264 != h264)
      Serial.printf("[rx] receiver %s v%s: H.264 decoding %s\n", inet_ntoa(from.sin_addr), v ? v + 4 : "?",
                    h264 ? "available" : "NOT available");
    h->used = true; h->ip = from.sin_addr.s_addr; h->h264 = h264; h->kf = kf; h->lastMs = millis();
    // Reply with the settings the receiver should follow (receiver v0.3.0+).
    // cam=: 0 test patterns, 1 camera picture, 2 camera open but sending nothing.
    // This reply also tells the Pi the link is alive when no video is sent.
    char rep[112];
    char tp[24] = "";
    if (!isnan(gTempNow)) snprintf(tp, sizeof tp, " temp=%.1f", gTempNow);
    int rl = snprintf(rep, sizeof rep, "WXS1 show_stats=%u%s ver=%s cam=%d", gSet.showStats, tp, FW_VERSION, camState());
    sendto(gHelloSock, rep, rl, 0, (sockaddr *)&from, sizeof from);
    snprintf(h->ver, sizeof h->ver, "%s", v ? v + 4 : "?");
    fl = sizeof from;
  }
  // Use H.264 only when every receiver heard from recently can decode it.
  int alive = 0, can = 0;
  for (auto &e : gHello) {
    if (e.used && millis() - e.lastMs > 3500) e.used = false;
    if (e.used) { alive++; can += e.h264; }
  }
  // 0.8.3: with no receiver heard from (hellos lost on a weak link), keep the
  // current format. Switching to MJPEG and back on every gap closed and
  // reopened the camera and cost the Pi a keyframe wait each time.
  if (alive > 0) camSetPreferH264(can == alive);
}

static void setTest(int t, bool manual) {
  gTest = (t % (int)gHdr.tests + (int)gHdr.tests) % (int)gHdr.tests;
  gTestStartMs = millis();
  const AssetTest &T = gTests[gTest];
  Serial.printf("\n=== TEST %d/%u  %s  %ux%u @ %u fps  (~%.1f Mbps)  [%s] ===\n", gTest + 1,
                gHdr.tests, T.name, T.w, T.h, T.fps, T.avgKbps / 1000.0,
                gAuto ? "auto-cycle" : "manual");
  gFlashColor = manual ? 0x402000 : 0x303030;
  gFlashUntil = millis() + 150;
}

static void videoTask(void *) {
  int curTest = -1;
  uint32_t k = 0;
  int64_t t0 = 0;
  for (;;) {
    if (camActive()) { vTaskDelay(pdMS_TO_TICKS(100)); curTest = -1; continue; }
    if (gAuto && millis() - gTestStartMs >= TEST_SECONDS * 1000) setTest(gTest + 1, false);
    if (curTest != gTest) { curTest = gTest; k = 0; t0 = esp_timer_get_time(); }
    const AssetTest &T = gTests[curTest];

    if (receiverCount() == 0) { vTaskDelay(pdMS_TO_TICKS(50)); t0 = esp_timer_get_time(); k = 0; continue; }

    const AssetFrame &F = gFrames[T.first + (k % T.count)];
    if (F.len <= gFrameBufSize &&
        esp_partition_read(gPart, gHdr.dataOff + F.off, gFrameBuf, F.len) == ESP_OK)
      sendJpeg(gFrameBuf, F.len, esp_timer_get_time());
    k++;
    int64_t next = t0 + (int64_t)k * 1000000 / T.fps;
    int64_t wait = next - esp_timer_get_time();
    if (wait > 1000) vTaskDelay(pdMS_TO_TICKS(wait / 1000));
    else if (wait < -200000) { gStatLate++; t0 = esp_timer_get_time(); k = 0; }  // fell behind: resync
    else taskYIELD();
  }
}

static void *bigAlloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  return p ? p : malloc(n);
}

static bool loadAssets() {
  gPart = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "assets");
  if (!gPart) { Serial.println("[err] no 'assets' partition -- flash the merged .bin"); return false; }
  esp_partition_read(gPart, 0, &gHdr, sizeof gHdr);
  if (memcmp(gHdr.magic, "WXT1", 4) || gHdr.tests == 0 || gHdr.tests > 64) {
    Serial.println("[err] assets partition is empty or invalid -- flash assets.bin");
    return false;
  }
  gTests = (AssetTest *)bigAlloc(gHdr.tests * sizeof(AssetTest));
  gFrames = (AssetFrame *)bigAlloc(gHdr.frames * sizeof(AssetFrame));
  esp_partition_read(gPart, sizeof gHdr, gTests, gHdr.tests * sizeof(AssetTest));
  esp_partition_read(gPart, sizeof gHdr + gHdr.tests * sizeof(AssetTest), gFrames,
                     gHdr.frames * sizeof(AssetFrame));
  gFrameBufSize = 0;
  for (uint32_t i = 0; i < gHdr.frames; i++) gFrameBufSize = max(gFrameBufSize, gFrames[i].len);
  gFrameBuf = (uint8_t *)bigAlloc(gFrameBufSize);
  Serial.printf("[assets] %u tests, %u frames, largest frame %u KB\n", gHdr.tests, gHdr.frames,
                gFrameBufSize / 1024);
  for (uint32_t i = 0; i < gHdr.tests; i++)
    Serial.printf("  %u. %-14s %4ux%-4u %2u fps  %3u frames  ~%.1f Mbps\n", i + 1, gTests[i].name,
                  gTests[i].w, gTests[i].h, gTests[i].fps, gTests[i].count, gTests[i].avgKbps / 1000.0);
  return gFrameBuf != nullptr;
}

static void led(uint32_t rgb) { rgbLedWrite(RGB_BUILTIN, rgb >> 16, (rgb >> 8) & 0xFF, rgb & 0xFF); }

void setup() {
  Serial.begin(115200);
  delay(300);
  gTempBoot = tempReadOnce();   // first thing, before Wi-Fi and USB start
  Serial.printf("\nwireless-hdmi-from-usb-webcam remote v%s\n", FW_VERSION);
  Serial.printf("[temp] chip at power-up: %s\n", fmtTemp(gTempBoot).c_str());
  pinMode(BOOT_PIN, INPUT_PULLUP);
  led(0x000010);

  gPrefs.begin("wxr", false);
  gConfigText = gPrefs.getString("config", SETTINGS_DEFAULT_TEXT);
  settingsParse(gConfigText.c_str(), gSet, gSetWarn, sizeof gSetWarn);
  Serial.printf("[cfg] format=%s resolution<=%ux%u fps<=%u show_stats=%u channel=%u temp_sensor=%u usb_mic=%u audio_compression=%s fixed_fps=%u usb_payload=%u debug=%u\n",
                gSet.format == FMT_H264 ? "h264" : gSet.format == FMT_MJPEG ? "mjpeg" : "auto",
                gSet.maxW, gSet.maxH, gSet.fps, gSet.showStats, gSet.channel, gSet.tempSensor, gSet.usbMic,
                audioCompName(gSet.audioComp), gSet.fixedFps,
                gSet.usbPayload, gSet.debug);
  if (gSetWarn[0]) Serial.printf("[cfg] problems in CONFIG.TXT:\n%s", gSetWarn);
  if (gSet.tempSensor && !gPrefs.getBool("drive", false)) {   // continuous mode (not in drive mode)
    if (tempOpen()) { gTempNow = tempRead(); Serial.println("[temp] sensor on: read every 5 s"); }
    else Serial.println("[temp] sensor could not be started");
  }
  if (gPrefs.getBool("drive", false)) {
    gPrefs.putBool("drive", false);  // one-shot: the next restart is normal
    String info = infoText();
    driveRun(gConfigText.c_str(), info.c_str(), saveConfigText, BOOT_PIN, ledRaw);
  }

  if (!loadAssets()) {
    for (;;) { led(0x200000); delay(300); led(0); delay(300); }
  }

  WiFi.onEvent(onWiFiEvent);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS, gSet.channel, 0, MAX_RECEIVERS);
  esp_wifi_set_ps(WIFI_PS_NONE);
#if USE_HT40
  esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT40);
#endif
  Serial.printf("[wifi] SoftAP \"%s\" / \"%s\"  channel %d  %s  IP %s\n", AP_SSID, AP_PASS,
                gSet.channel, USE_HT40 ? "HT40" : "HT20", WiFi.softAPIP().toString().c_str());
  Serial.printf("[wifi] streaming RTP/JPEG to each joined device, UDP port %d\n", RTP_PORT);

  gSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  int sz = 64 * 1024;
  setsockopt(gSock, SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);

  gTx = new rtpjpeg::Sender(esp_random());
  gTx264 = new rtph264::Sender(esp_random(), 96);
  gHelloSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in ha = {};
  ha.sin_family = AF_INET;
  ha.sin_port = htons(HELLO_PORT);
  ha.sin_addr.s_addr = htonl(INADDR_ANY);
  bind(gHelloSock, (sockaddr *)&ha, sizeof ha);
  gTxLock = xSemaphoreCreateMutex();
  setTest(0, false);
  xTaskCreatePinnedToCore(videoTask, "video", 8192, nullptr, 5, nullptr, 1);
  camConfigure(gSet.format, gSet.maxW, gSet.maxH, gSet.fps);
  camSetUsbPayloadCap(gSet.usbPayload);
  camSetOptions(gSet.fixedFps, gSet.debug);
  camBegin(onCamFrame);
  if (!gSet.usbMic) {
    Serial.println("[mic] webcam microphone off (usb_mic = 0 in CONFIG.TXT) -- sending a test beep");
  } else {
    usbmic::Options mo;
    mo.anyRate = true;     // webcam mics are often 16-32 kHz
    mo.stereo = true;      // keep both channels
    mo.sharedHost = true;  // camBegin() installed the USB host
    if (!usbmic::start(usbmic::kVolumeDeviceDefault, usbmic::Direction::Capture, mo))
      Serial.println("[mic] USB audio driver did not start");
  }
  xTaskCreatePinnedToCore(audioTask, "audio", 6144, nullptr, 6, nullptr, 1);
}

void loop() {
  // --- BOOT button: click = next test (manual), hold = auto-cycle ---
  static bool wasDown = false;
  static uint32_t downAt = 0;
  static bool holdHandled = false;
  bool down = digitalRead(BOOT_PIN) == LOW;
  uint32_t now = millis();
  if (down && !wasDown) { downAt = now; holdHandled = false; }
  if (down && !holdHandled && now - downAt > 1500) {
    holdHandled = true;
    if (camActive()) {
      Serial.println("[btn] hold: camera back to its default size");
      camDefaultMode();
      gFlashColor = 0x303030; gFlashUntil = now + 150;
    }
  }
  if (!down && wasDown && !holdHandled && now - downAt > 30) {
    if (camActive()) {
      Serial.println("[btn] click: next camera mode");
      camNextMode();
      gFlashColor = 0x402000; gFlashUntil = now + 150;
    } else {
      // No webcam: the USB-A socket is free for a PC -- open the settings drive.
      Serial.println("[btn] click: restarting as the settings drive");
      led(0x303030);
      // Record how warm the chip got while running, for INFO.TXT on the drive.
      float t = isnan(gTempNow) ? tempReadOnce() : gTempNow;
      gPrefs.putFloat("t_last", t);
      gPrefs.putUInt("t_last_up", millis() / 1000);
      Serial.printf("[temp] chip before switching to the drive: %s\n", fmtTemp(t).c_str());
      gPrefs.putBool("drive", true);
      delay(300);
      ESP.restart();
    }
  }
  wasDown = down;

  pollHellos();

  usbmic::pollLog([](const String &l) { Serial.println("[mic] " + l); });
  {  // remember the microphone for INFO.TXT
    static String lastMic;
    usbmic::Status ms = usbmic::status();
    if (ms.connected) {
      char m[200];
      if (ms.streaming)
        snprintf(m, sizeof m, "%s (%04x:%04x): %lu Hz, %u ch, %u-bit%s\r\n", ms.name, ms.vid, ms.pid,
                 (unsigned long)ms.rate, ms.channels, ms.bits, ms.hasVolume ? ", level control" : "");
      else
        snprintf(m, sizeof m, "%s (%04x:%04x): not used -- %s\r\n", ms.name, ms.vid, ms.pid,
                 ms.problem[0] ? ms.problem : "no microphone");
      if (lastMic != m) {
        lastMic = m;
        if (gPrefs.getString("micinfo", "") != m) gPrefs.putString("micinfo", m);
      }
    }
  }

  static uint32_t infoSeen = 0;
  uint32_t iv;
  const char *ci = camInfoText(&iv);
  if (iv != infoSeen) {
    infoSeen = iv;
    if (gPrefs.getString("caminfo", "") != ci) gPrefs.putString("caminfo", ci);
  }

  // --- chip temperature (temp_sensor = 1) ---
  static uint32_t lastTemp = 0, lastPeakSave = 0;
  if (gSet.tempSensor && now - lastTemp >= 5000) {
    lastTemp = now;
    float t = tempRead();
    if (!isnan(t)) {
      gTempNow = t;
      if (isnan(gTempPeak) || t > gTempPeak) gTempPeak = t;
      // keep the highest reading for INFO.TXT; flash writes at most every 10 minutes
      float saved = gPrefs.getFloat("t_peak", NAN);
      if ((isnan(saved) || gTempPeak >= saved + 1.0f) && (lastPeakSave == 0 || now - lastPeakSave >= 600000)) {
        gPrefs.putFloat("t_peak", gTempPeak);
        lastPeakSave = now;
      }
    }
  }

  // --- stats + LED, once per second ---
  static uint32_t lastStat = 0, statusColor = 0x000018, shownColor = 1;
  if (now - lastStat >= 1000) {
    uint32_t dt = now - lastStat;
    lastStat = now;
    uint32_t fr = gStatFrames, by = gStatBytes, pk = gStatPkts, dr = gStatDrops, la = gStatLate;
    gStatFrames = gStatBytes = gStatPkts = gStatDrops = gStatLate = 0;
    int nrx = receiverCount();
    wifi_sta_list_t sl;
    String rssi;
    if (esp_wifi_ap_get_sta_list(&sl) == ESP_OK)
      for (int i = 0; i < sl.num; i++) rssi += String(i ? "," : "") + String(sl.sta[i].rssi);
    const AssetTest &T = gTests[gTest];
    CamMode cm; bool h264 = false;
    bool cam = camGetMode(cm, h264, nullptr, 0);
    uint32_t camIn = camTakeFrameCount(), camDrop = camTakeDropCount(), bad = gStatBadJpeg;
    gStatBadJpeg = 0;
    char src[48], fname[8];
    camGetMode(cm, h264, fname, sizeof fname);
    if (cam) snprintf(src, sizeof src, "CAM %s %ux%u", fname, cm.w, cm.h);
    else snprintf(src, sizeof src, "test %d %ux%u", gTest + 1, T.w, T.h);
    if (nrx)
      Serial.printf("[stat] %s  %.1f/%u fps  %.2f Mbps  %u pkts  drops %u%s  rx %d  rssi %s dBm",
                    src, fr * 1000.0 / dt, cam ? cm.fps : T.fps, by * 8.0 / dt / 1000.0, pk, dr,
                    la ? "  LATE" : "", nrx, rssi.c_str());
    else
      Serial.printf("[stat] %s  waiting for a local unit to join \"%s\"", src, AP_SSID);
    uint32_t idr = gStatIdr;
    gStatIdr = 0;
    if (cam) Serial.printf("  | cam in %.1f fps, cam drops %u%s", camIn * 1000.0 / dt, camDrop, bad ? "  BAD JPEG" : "");
    if (cam && camFormat() == CAM_H264) Serial.printf(", keyframes %u", idr);
    uint32_t ap = gStatAudioPkts;
    gStatAudioPkts = 0;
    usbmic::Status ms = usbmic::status();
    static uint32_t lastBad = 0;
    bool micErr = ms.badPackets != lastBad;
    lastBad = ms.badPackets;
    if (ms.streaming) Serial.printf("  | mic %lu Hz %s, %u pkts%s", (unsigned long)ms.rate, ms.channels == 2 ? "stereo" : "mono", ap, micErr ? "  MIC ERRORS" : "");
    else if (ap) Serial.printf("  | test beep %u pkts", ap);
    if (!isnan(gTempNow)) Serial.printf("  | chip %.1f C", gTempNow);
    Serial.println();
    statusColor = nrx == 0 ? 0x000018 : (dr || la) ? 0x200000 : cam ? 0x101800 : 0x001800;
  }
  uint32_t want = now < gFlashUntil ? gFlashColor : statusColor;
  if (want != shownColor) { led(want); shownColor = want; }
  delay(10);
}
