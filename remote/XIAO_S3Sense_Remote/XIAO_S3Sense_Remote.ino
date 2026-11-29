// wireless-hdmi-from-usb-webcam -- XIAO ESP32S3 Sense remote
//
// Streams the Sense's built-in camera module (OV2640 / OV3660 / OV5640) as
// MJPEG (RFC 2435) and its built-in PDM microphone (16 kHz mono, IMA ADPCM)
// over its own SoftAP to the same Pi HDMI receiver as the S31 remote.
// Without a camera module it streams built-in test patterns instead.
//
//  - SoftAP "WebcamExt-1" (password "webcamext"), channel 6, 192.168.4.1
//  - Every device that joins gets the stream by unicast UDP to port 5004
//  - BOOT click        = restart as a USB drive (CONFIG.TXT / INFO.TXT) on the
//                        board's USB-C port; eject it (or click BOOT) to save
//    BOOT double-click = next smaller picture size (next test without a camera)
//    BOOT hold 1.5 s   = back to the default (largest) size
//  - User LED: short blink every 2 s = waiting for a receiver, steady = streaming,
//    fast flicker = sends being dropped, slow blink = settings drive
//  - Stats once per second on the USB serial port
//
// Shared code (RTP packetizers, ADPCM, settings, drive, temperature) lives in
// the WebcamHDMI_Common library.

#include <WebcamHDMI_Common.h>
#include <ESP_I2S.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_partition.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>

#include "sense_camera.h"

#define AP_SSID        "WebcamExt-1"
#define AP_PASS        "webcamext"
#define RTP_PORT       5004
#define HELLO_PORT     5005
#define TEST_SECONDS   5
#define BOOT_PIN       0        // XIAO ESP32S3 BOOT button
#define LED_PIN        21       // XIAO ESP32S3 user LED (active low)
#define MIC_CLK_PIN    42       // Sense built-in PDM microphone
#define MIC_DATA_PIN   41
#define MIC_RATE       16000
#define MAX_RECEIVERS  4
#define FW_VERSION     "0.1.0"
#define BOARD_NAME     "XIAO ESP32S3 Sense"

// ---------------- settings ----------------
static Preferences gPrefs;
static Settings gSet;
static String gConfigText;
static char gSetWarn[512];
static void saveConfigText(const char *text) { gPrefs.putString("config", text); }

// ---------------- LED (single colour, active low) ----------------
static void ledOn(bool on) { digitalWrite(LED_PIN, on ? LOW : HIGH); }
static void ledRaw(uint32_t rgb) { ledOn(rgb != 0); }  // settings-drive callback

// ---------------- chip temperature ----------------
static float gTempBoot = NAN, gTempNow = NAN, gTempPeak = NAN;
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

static String infoText() {
  String t = "wireless-hdmi-from-usb-webcam " BOARD_NAME " remote v" FW_VERSION "\r\n\r\n";
  t += "Settings in CONFIG.TXT: ";
  t += gSetWarn[0] ? "problems found (defaults used for these):\r\n" : "OK\r\n";
  t += gSetWarn;
  char b[200];
  snprintf(b, sizeof b,
           "\r\nIn use: resolution<=%ux%u fps<=%u jpeg_quality=%u rotate=%u mirror=%u mic_gain=%u "
           "show_stats=%u channel=%u temp_sensor=%u\r\n\r\n",
           gSet.maxW, gSet.maxH, gSet.fps, gSet.jpegQuality, gSet.rotate180 ? 180 : 0, gSet.mirror,
           gSet.micGain, gSet.showStats, gSet.channel, gSet.tempSensor);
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
  t += cam.length() ? cam : String("No camera module has been found yet.\r\n");
  String mic = gPrefs.getString("micinfo", "");
  if (mic.length()) t += "\r\nMicrophone: " + mic;
  return t;
}

// ---------------- assets (test patterns) ----------------
struct __attribute__((packed)) AssetHdr { char magic[4]; uint32_t tests, frames, dataOff; };
struct __attribute__((packed)) AssetTest { char name[32]; uint16_t w, h, fps, rsvd; uint32_t first, count, avgKbps; };
struct __attribute__((packed)) AssetFrame { uint32_t off, len; };
static const esp_partition_t *gPart;
static AssetHdr gHdr;
static AssetTest *gTests;
static AssetFrame *gFrames;
static uint8_t *gFrameBuf;
static uint32_t gFrameBufSize;

static void *bigAlloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  return p ? p : malloc(n);
}

static bool loadAssets() {
  gPart = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "assets");
  if (!gPart) return false;
  esp_partition_read(gPart, 0, &gHdr, sizeof gHdr);
  if (memcmp(gHdr.magic, "WXT1", 4) || gHdr.tests == 0 || gHdr.tests > 64) return false;
  gTests = (AssetTest *)bigAlloc(gHdr.tests * sizeof(AssetTest));
  gFrames = (AssetFrame *)bigAlloc(gHdr.frames * sizeof(AssetFrame));
  esp_partition_read(gPart, sizeof gHdr, gTests, gHdr.tests * sizeof(AssetTest));
  esp_partition_read(gPart, sizeof gHdr + gHdr.tests * sizeof(AssetTest), gFrames, gHdr.frames * sizeof(AssetFrame));
  gFrameBufSize = 0;
  for (uint32_t i = 0; i < gHdr.frames; i++) gFrameBufSize = max(gFrameBufSize, gFrames[i].len);
  gFrameBuf = (uint8_t *)bigAlloc(gFrameBufSize);
  return gFrameBuf != nullptr;
}

// ---------------- receivers ----------------
struct Receiver { bool used; uint8_t mac[6]; sockaddr_in addr; };
static Receiver gRx[MAX_RECEIVERS];
static portMUX_TYPE gRxLock = portMUX_INITIALIZER_UNLOCKED;
static int gSock = -1;
static volatile uint32_t gStatFrames = 0, gStatBytes = 0, gStatPkts = 0, gStatDrops = 0, gStatLate = 0,
                         gStatBadJpeg = 0, gStatAudioPkts = 0;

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
    Serial.printf("[rx] receiver joined: " IPSTR " (%s)\n", IP2STR(&info.wifi_ap_staipassigned.ip),
                  slot ? "streaming" : "ignored, too many");
  } else if (ev == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
    const uint8_t *mac = info.wifi_ap_stadisconnected.mac;
    portENTER_CRITICAL(&gRxLock);
    for (auto &r : gRx) if (r.used && !memcmp(r.mac, mac, 6)) r.used = false;
    portEXIT_CRITICAL(&gRxLock);
    Serial.printf("[rx] receiver left: %02x:%02x:%02x:%02x:%02x:%02x\n", mac[0], mac[1], mac[2], mac[3],
                  mac[4], mac[5]);
  }
}

static bool sendToAll(const uint8_t *pkt, size_t len, void *) {
  Receiver snap[MAX_RECEIVERS];
  portENTER_CRITICAL(&gRxLock);
  memcpy(snap, gRx, sizeof snap);
  portEXIT_CRITICAL(&gRxLock);
  for (auto &r : snap) {
    if (!r.used) continue;
    int tries = 0;
    while (sendto(gSock, pkt, len, 0, (sockaddr *)&r.addr, sizeof r.addr) < 0) {
      if ((errno != ENOMEM && errno != EAGAIN) || ++tries > 40) { gStatDrops++; break; }
      vTaskDelay(1);
    }
  }
  gStatPkts++;
  gStatBytes += len;
  return true;
}

static rtpjpeg::Sender *gTx;
static SemaphoreHandle_t gTxLock;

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

static void onCamFrame(const uint8_t *jpg, size_t len, int64_t us) {
  if (receiverCount()) sendJpeg(jpg, len, us);
}

// ---------------- audio: built-in PDM mic (or a test beep), IMA ADPCM, RTP PT 97 ----------------
static I2SClass gI2S;
static bool gMicOk = false;
static volatile int32_t gMicPeak = 0;

static void sendAudioPacket(const int16_t *pcm, int frames, int ch, int rate, adpcm_state *st, int64_t startUs) {
  static uint16_t seq = (uint16_t)esp_random();
  static const uint32_t ssrc = esp_random();
  uint8_t pkt[12 + 6 + 8 + 1000];
  uint32_t ts = (uint32_t)(startUs * 9 / 100);
  pkt[0] = 0x80; pkt[1] = 97;
  pkt[2] = seq >> 8; pkt[3] = seq; seq++;
  pkt[4] = ts >> 24; pkt[5] = ts >> 16; pkt[6] = ts >> 8; pkt[7] = ts;
  pkt[8] = ssrc >> 24; pkt[9] = ssrc >> 16; pkt[10] = ssrc >> 8; pkt[11] = ssrc;
  int n = adpcm_packet_encode(pkt + 12, pcm, frames, ch, rate, st);
  sendToAll(pkt, 12 + n, nullptr);
  gStatAudioPkts++;
}

static void audioTask(void *) {
  const int frames = MIC_RATE / 50;  // 20 ms
  static int16_t pcm[2 * 640];
  adpcm_state st[2] = {};
  float hpX = 0, hpY = 0;            // DC-blocking filter state
  int64_t next = esp_timer_get_time();
  uint32_t tonePhase = 0;
  for (;;) {
    if (gMicOk) {
      size_t got = gI2S.readBytes((char *)pcm, frames * 2);
      if (got < (size_t)frames * 2) { vTaskDelay(1); continue; }
      int32_t peak = 0;
      for (int i = 0; i < frames; i++) {
        float x = pcm[i];
        hpY = x - hpX + 0.995f * hpY;  // remove the PDM mic's DC offset
        hpX = x;
        int32_t v = (int32_t)(hpY * gSet.micGain);
        v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        pcm[i] = (int16_t)v;
        if (abs(v) > peak) peak = abs(v);
      }
      if (peak > gMicPeak) gMicPeak = peak;
      if (receiverCount()) sendAudioPacket(pcm, frames, 1, MIC_RATE, st, esp_timer_get_time() - 20000);
      continue;
    }
    // No microphone: a 1 kHz beep for 100 ms every second (test-pattern mode).
    int64_t now = esp_timer_get_time();
    if (!receiverCount()) { next = now; vTaskDelay(pdMS_TO_TICKS(20)); continue; }
    if (now < next) { vTaskDelay(pdMS_TO_TICKS((next - now) / 1000 + 1)); continue; }
    for (int i = 0; i < frames; i++) {
      uint32_t t = tonePhase + i;
      bool on = (t % MIC_RATE) < MIC_RATE / 10;
      pcm[i] = on ? (int16_t)(8000 * sinf(2 * 3.14159265f * 1000.0f * (float)(t % MIC_RATE) / MIC_RATE)) : 0;
    }
    sendAudioPacket(pcm, frames, 1, MIC_RATE, st, next);
    tonePhase += frames;
    next += 20000;
  }
}

// ---------------- receiver hello (UDP 5005) ----------------
// The Pi sends "WXR1 h264=<0|1> jpeg=1 kf=<n> ..." once a second. This board
// only sends MJPEG, so the reply just carries the settings the receiver follows.
static int gHelloSock = -1;
static void pollHellos() {
  char buf[128];
  sockaddr_in from;
  socklen_t fl = sizeof from;
  int n;
  while ((n = recvfrom(gHelloSock, buf, sizeof buf - 1, MSG_DONTWAIT, (sockaddr *)&from, &fl)) > 0) {
    buf[n] = 0;
    if (strncmp(buf, "WXR1", 4) == 0) {
      char rep[96], tp[24] = "";
      if (!isnan(gTempNow)) snprintf(tp, sizeof tp, " temp=%.1f", gTempNow);
      int rl = snprintf(rep, sizeof rep, "WXS1 show_stats=%u%s ver=%s", gSet.showStats, tp, FW_VERSION);
      sendto(gHelloSock, rep, rl, 0, (sockaddr *)&from, sizeof from);
    }
    fl = sizeof from;
  }
}

// ---------------- test patterns (no camera module) ----------------
static volatile int gTest = 0;
static volatile bool gAuto = true;
static volatile uint32_t gTestStartMs = 0;

static void setTest(int t) {
  gTest = (t % (int)gHdr.tests + (int)gHdr.tests) % (int)gHdr.tests;
  gTestStartMs = millis();
  const AssetTest &T = gTests[gTest];
  Serial.printf("\n=== TEST %d/%u  %s  %ux%u @ %u fps ===\n", gTest + 1, gHdr.tests, T.name, T.w, T.h, T.fps);
}

static void videoTask(void *) {
  int curTest = -1;
  uint32_t k = 0;
  int64_t t0 = 0;
  for (;;) {
    if (gAuto && millis() - gTestStartMs >= TEST_SECONDS * 1000) setTest(gTest + 1);
    if (curTest != gTest) { curTest = gTest; k = 0; t0 = esp_timer_get_time(); }
    const AssetTest &T = gTests[curTest];
    if (receiverCount() == 0) { vTaskDelay(pdMS_TO_TICKS(50)); t0 = esp_timer_get_time(); k = 0; continue; }
    const AssetFrame &F = gFrames[T.first + (k % T.count)];
    if (F.len <= gFrameBufSize && esp_partition_read(gPart, gHdr.dataOff + F.off, gFrameBuf, F.len) == ESP_OK)
      sendJpeg(gFrameBuf, F.len, esp_timer_get_time());
    k++;
    int64_t wait = t0 + (int64_t)k * 1000000 / T.fps - esp_timer_get_time();
    if (wait > 1000) vTaskDelay(pdMS_TO_TICKS(wait / 1000));
    else if (wait < -200000) { gStatLate++; t0 = esp_timer_get_time(); k = 0; }
    else taskYIELD();
  }
}

static bool gTestMode = false;

static void openDrive() {
  Serial.println("[btn] click: restarting as the settings drive (USB-C port)");
  ledOn(true);
  float t = isnan(gTempNow) ? tempReadOnce() : gTempNow;
  gPrefs.putFloat("t_last", t);
  gPrefs.putUInt("t_last_up", millis() / 1000);
  Serial.printf("[temp] chip before switching to the drive: %s\n", fmtTemp(t).c_str());
  gPrefs.putBool("drive", true);
  delay(300);
  ESP.restart();
}

void setup() {
  Serial.begin(115200);
  gTempBoot = tempReadOnce();  // first thing, before Wi-Fi starts
  pinMode(LED_PIN, OUTPUT);
  ledOn(true);
  pinMode(BOOT_PIN, INPUT_PULLUP);
  delay(1500);  // give the USB serial port a moment to appear on the PC
  Serial.printf("\nwireless-hdmi-from-usb-webcam %s remote v%s\n", BOARD_NAME, FW_VERSION);
  Serial.printf("[temp] chip at power-up: %s\n", fmtTemp(gTempBoot).c_str());

  gPrefs.begin("wxr", false);
  gConfigText = gPrefs.getString("config", SETTINGS_DEFAULT_TEXT);
  settingsParse(gConfigText.c_str(), gSet, gSetWarn, sizeof gSetWarn);
  Serial.printf("[cfg] resolution<=%ux%u fps<=%u jpeg_quality=%u rotate=%u mirror=%u mic_gain=%u show_stats=%u channel=%u temp_sensor=%u\n",
                gSet.maxW, gSet.maxH, gSet.fps, gSet.jpegQuality, gSet.rotate180 ? 180 : 0, gSet.mirror,
                gSet.micGain, gSet.showStats, gSet.channel, gSet.tempSensor);
  if (gSetWarn[0]) Serial.printf("[cfg] problems in CONFIG.TXT:\n%s", gSetWarn);

  if (gPrefs.getBool("drive", false)) {
    gPrefs.putBool("drive", false);  // one-shot: the next restart is normal
    String info = infoText();
    driveRun(gConfigText.c_str(), info.c_str(), saveConfigText, BOOT_PIN, ledRaw);
  }
  if (gSet.tempSensor) {
    if (tempOpen()) { gTempNow = tempRead(); Serial.println("[temp] sensor on: read every 5 s"); }
    else Serial.println("[temp] sensor could not be started");
  }

  WiFi.onEvent(onWiFiEvent);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS, gSet.channel, 0, MAX_RECEIVERS);
  esp_wifi_set_ps(WIFI_PS_NONE);
  Serial.printf("[wifi] SoftAP \"%s\" / \"%s\"  channel %d  IP %s\n", AP_SSID, AP_PASS, gSet.channel,
                WiFi.softAPIP().toString().c_str());

  gSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  int sz = 64 * 1024;
  setsockopt(gSock, SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);
  gHelloSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in ha = {};
  ha.sin_family = AF_INET;
  ha.sin_port = htons(HELLO_PORT);
  ha.sin_addr.s_addr = htonl(INADDR_ANY);
  bind(gHelloSock, (sockaddr *)&ha, sizeof ha);
  gTx = new rtpjpeg::Sender(esp_random());
  gTxLock = xSemaphoreCreateMutex();

  // Camera module, or test patterns if none is fitted.
  if (senseCamBegin(gSet.maxW, gSet.maxH, gSet.fps, gSet.jpegQuality, gSet.rotate180, gSet.mirror, onCamFrame)) {
    uint16_t w, h;
    senseCamGetSize(w, h);
    Serial.printf("[cam] %s, streaming %ux%u MJPEG\n", senseCamSensor(), w, h);
    if (gPrefs.getString("caminfo", "") != senseCamInfoText()) gPrefs.putString("caminfo", senseCamInfoText());
  } else if (loadAssets()) {
    gTestMode = true;
    Serial.println("[cam] no camera module found: streaming test patterns");
    setTest(0);
    xTaskCreatePinnedToCore(videoTask, "video", 8192, nullptr, 5, nullptr, 1);
  } else {
    Serial.println("[err] no camera module and no test patterns -- flash the merged .bin");
  }

  // Built-in PDM microphone.
  gI2S.setPinsPdmRx(MIC_CLK_PIN, MIC_DATA_PIN);
  gMicOk = gI2S.begin(I2S_MODE_PDM_RX, MIC_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
  Serial.printf("[mic] built-in PDM microphone %s\n", gMicOk ? "on: 16 kHz mono" : "did not start");
  {
    char m[96];
    snprintf(m, sizeof m, "built-in PDM, %s\r\n", gMicOk ? "16 kHz mono" : "did not start");
    if (gPrefs.getString("micinfo", "") != m) gPrefs.putString("micinfo", m);
  }
  xTaskCreatePinnedToCore(audioTask, "audio", 6144, nullptr, 6, nullptr, 1);
}

void loop() {
  uint32_t now = millis();

  // --- BOOT: click = settings drive, double-click = next size, hold = default size ---
  static bool wasDown = false, holdHandled = false;
  static uint32_t downAt = 0, clickAt = 0;
  static int clicks = 0;
  bool down = digitalRead(BOOT_PIN) == LOW;
  if (down && !wasDown) { downAt = now; holdHandled = false; }
  if (down && !holdHandled && now - downAt > 1500) {
    holdHandled = true;
    clicks = 0;
    if (!gTestMode) { Serial.println("[btn] hold: default picture size"); senseCamDefaultSize(); }
    else { gAuto = true; Serial.println("[btn] hold: test patterns cycle automatically"); }
  }
  if (!down && wasDown && !holdHandled && now - downAt > 30) { clicks++; clickAt = now; }
  wasDown = down;
  if (clicks && now - clickAt > 400) {  // click sequence finished
    if (clicks == 1) openDrive();  // restarts
    else if (!gTestMode) { Serial.println("[btn] double-click: next picture size"); senseCamNextSize(); }
    else { gAuto = false; setTest(gTest + 1); }
    clicks = 0;
  }

  pollHellos();

  // --- chip temperature (temp_sensor = 1) ---
  static uint32_t lastTemp = 0, lastPeakSave = 0;
  if (gSet.tempSensor && now - lastTemp >= 5000) {
    lastTemp = now;
    float t = tempRead();
    if (!isnan(t)) {
      gTempNow = t;
      if (isnan(gTempPeak) || t > gTempPeak) gTempPeak = t;
      float saved = gPrefs.getFloat("t_peak", NAN);
      if ((isnan(saved) || gTempPeak >= saved + 1.0f) && (lastPeakSave == 0 || now - lastPeakSave >= 600000)) {
        gPrefs.putFloat("t_peak", gTempPeak);
        lastPeakSave = now;
      }
    }
  }

  // --- camera info for INFO.TXT (size changes) ---
  if (!gTestMode && senseCamActive()) {
    static String lastInfo;
    String ci = senseCamInfoText();
    if (ci != lastInfo) {
      lastInfo = ci;
      if (gPrefs.getString("caminfo", "") != ci) gPrefs.putString("caminfo", ci);
    }
  }

  // --- stats once per second ---
  static uint32_t lastStat = 0;
  static int ledMode = 0;  // 0 waiting, 1 streaming, 2 dropping
  if (now - lastStat >= 1000) {
    uint32_t dt = now - lastStat;
    lastStat = now;
    uint32_t fr = gStatFrames, by = gStatBytes, pk = gStatPkts, dr = gStatDrops, la = gStatLate, bad = gStatBadJpeg;
    gStatFrames = gStatBytes = gStatPkts = gStatDrops = gStatLate = gStatBadJpeg = 0;
    int nrx = receiverCount();
    wifi_sta_list_t sl;
    String rssi;
    if (esp_wifi_ap_get_sta_list(&sl) == ESP_OK)
      for (int i = 0; i < sl.num; i++) rssi += String(i ? "," : "") + String(sl.sta[i].rssi);
    char src[48];
    uint16_t w = 0, h = 0;
    if (!gTestMode && senseCamGetSize(w, h)) snprintf(src, sizeof src, "CAM %s %ux%u", senseCamSensor(), w, h);
    else if (gTestMode) snprintf(src, sizeof src, "test %d %ux%u", gTest + 1, gTests[gTest].w, gTests[gTest].h);
    else snprintf(src, sizeof src, "no source");
    if (nrx)
      Serial.printf("[stat] %s  %.1f fps  %.2f Mbps  %u pkts  drops %u%s  rx %d  rssi %s dBm", src, fr * 1000.0 / dt,
                    by * 8.0 / dt / 1000.0, pk, dr, la ? "  LATE" : "", nrx, rssi.c_str());
    else
      Serial.printf("[stat] %s  waiting for a receiver to join \"%s\"", src, AP_SSID);
    if (!gTestMode && senseCamActive())
      Serial.printf("  | cam %.1f fps%s%s", senseCamTakeFrameCount() * 1000.0 / dt,
                    senseCamTakeErrorCount() ? "  CAMERA ERRORS" : "", bad ? "  BAD JPEG" : "");
    uint32_t ap = gStatAudioPkts;
    gStatAudioPkts = 0;
    int32_t pkv = gMicPeak;
    gMicPeak = 0;
    if (gMicOk) Serial.printf("  | mic %u pkts, peak %d%%", ap, (int)(pkv * 100 / 32767));
    else if (ap) Serial.printf("  | test beep %u pkts", ap);
    if (!isnan(gTempNow)) Serial.printf("  | chip %.1f C", gTempNow);
    Serial.println();
    ledMode = nrx == 0 ? 0 : (dr || la) ? 2 : 1;
  }

  // --- LED ---
  bool on;
  if (ledMode == 0) on = (now % 2000) < 80;       // short blink every 2 s: waiting
  else if (ledMode == 2) on = (now % 200) < 100;  // fast flicker: drops
  else on = true;                                 // steady: streaming
  if (clicks) on = false;                         // dark while a click sequence is pending
  ledOn(on);
  delay(10);
}
