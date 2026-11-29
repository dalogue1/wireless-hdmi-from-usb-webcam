#include "settings.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// SETTINGS_DEFAULT_TEXT is defined by each board's sketch (board_settings.cpp).

static void trim(char *s) {
  char *e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
  char *b = s;
  while (*b && isspace((unsigned char)*b)) b++;
  if (b != s) memmove(s, b, strlen(b) + 1);
}

static void addWarn(char *warn, size_t cap, const char *line) {
  size_t l = strlen(warn);
  if (l + strlen(line) + 3 < cap) { strcat(warn, line); strcat(warn, "\r\n"); }
}

void settingsParse(const char *text, Settings &s, char *warn, size_t cap) {
  if (warn && cap) warn[0] = 0;
  char line[128];
  while (text && *text) {
    size_t n = strcspn(text, "\r\n");
    size_t c = n < sizeof line - 1 ? n : sizeof line - 1;
    memcpy(line, text, c);
    line[c] = 0;
    text += n;
    while (*text == '\r' || *text == '\n') text++;
    char *hash = strchr(line, '#');
    if (hash) *hash = 0;
    trim(line);
    if (!line[0]) continue;
    char *eq = strchr(line, '=');
    if (!eq) { char m[160]; snprintf(m, sizeof m, "not understood: %s", line); addWarn(warn, cap, m); continue; }
    *eq = 0;
    char *k = line, *v = eq + 1;
    trim(k); trim(v);
    for (char *p = k; *p; p++) *p = tolower((unsigned char)*p);
    for (char *p = v; *p; p++) *p = tolower((unsigned char)*p);
    bool ok = true;
    if (!strcmp(k, "format")) {
      if (!strcmp(v, "auto")) s.format = FMT_AUTO;
      else if (!strcmp(v, "h264") || !strcmp(v, "h.264")) s.format = FMT_H264;
      else if (!strcmp(v, "mjpeg")) s.format = FMT_MJPEG;
      else ok = false;
    } else if (!strcmp(k, "resolution")) {
      unsigned w = 0, h = 0;
      if (sscanf(v, "%ux%u", &w, &h) == 2 && w >= 160 && h >= 120 && w <= 1920 && h <= 1080) { s.maxW = w; s.maxH = h; }
      else ok = false;
    } else if (!strcmp(k, "fps")) {
      int f = atoi(v);
      if (f >= 1 && f <= 30) s.fps = f; else ok = false;
    } else if (!strcmp(k, "show_stats")) {
      if (!strcmp(v, "1") || !strcmp(v, "on")) s.showStats = 1;
      else if (!strcmp(v, "0") || !strcmp(v, "off")) s.showStats = 0;
      else ok = false;
    } else if (!strcmp(k, "jpeg_quality")) {
      int q = atoi(v);
      if (q >= 4 && q <= 63) s.jpegQuality = (uint8_t)q; else ok = false;
    } else if (!strcmp(k, "rotate")) {
      if (!strcmp(v, "0")) s.rotate180 = 0;
      else if (!strcmp(v, "180")) s.rotate180 = 1;
      else ok = false;
    } else if (!strcmp(k, "mirror")) {
      if (!strcmp(v, "1") || !strcmp(v, "on")) s.mirror = 1;
      else if (!strcmp(v, "0") || !strcmp(v, "off")) s.mirror = 0;
      else ok = false;
    } else if (!strcmp(k, "mic_gain")) {
      int g = atoi(v);
      if (g >= 1 && g <= 16) s.micGain = (uint8_t)g; else ok = false;
    } else if (!strcmp(k, "usb_payload")) {
      int n = atoi(v);
      if (n == 0 || (n >= 128 && n <= 4096)) s.usbPayload = (uint16_t)n; else ok = false;
    } else if (!strcmp(k, "usb_mic")) {
      if (!strcmp(v, "1") || !strcmp(v, "on")) s.usbMic = 1;
      else if (!strcmp(v, "0") || !strcmp(v, "off")) s.usbMic = 0;
      else ok = false;
    } else if (!strcmp(k, "audio_compression")) {
      if (!strcmp(v, "none")) s.audioComp = 0;
      else if (!strcmp(v, "low")) s.audioComp = 1;
      else if (!strcmp(v, "high")) s.audioComp = 2;
      else ok = false;
    } else if (!strcmp(k, "fixed_fps")) {
      if (!strcmp(v, "1") || !strcmp(v, "on")) s.fixedFps = 1;
      else if (!strcmp(v, "0") || !strcmp(v, "off")) s.fixedFps = 0;
      else ok = false;
    } else if (!strcmp(k, "debug")) {
      if (!strcmp(v, "1") || !strcmp(v, "on")) s.debug = 1;
      else if (!strcmp(v, "0") || !strcmp(v, "off")) s.debug = 0;
      else ok = false;
    } else if (!strcmp(k, "temp_sensor")) {
      if (!strcmp(v, "1") || !strcmp(v, "on")) s.tempSensor = 1;
      else if (!strcmp(v, "0") || !strcmp(v, "off")) s.tempSensor = 0;
      else ok = false;
    } else if (!strcmp(k, "channel")) {
      int ch = atoi(v);
      if (ch >= 1 && ch <= 13) s.channel = ch; else ok = false;
    } else {
      char m[160]; snprintf(m, sizeof m, "unknown setting: %s", k); addWarn(warn, cap, m); continue;
    }
    if (!ok) { char m[160]; snprintf(m, sizeof m, "bad value for %s: %s (default kept)", k, v); addWarn(warn, cap, m); }
  }
}
