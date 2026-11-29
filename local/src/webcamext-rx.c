// webcamext-rx -- Wireless webcam extender, local unit (Raspberry Pi, HDMI).
//
// Receives RTP/JPEG (RFC 2435) over UDP, decodes with libjpeg-turbo on
// several cores and draws the picture, scaled to fit, on the Linux
// framebuffer (/dev/fb0 -> HDMI). Shows a status screen while waiting.
// Self-contained static binary: needs no packages on the Pi.
//
// Settings are read from /boot/firmware/webcamext.txt (key=value):
//   link=1         -> network "WebcamExt-1"
//   port=5004      -> UDP port
//   show_stats=1   -> stats line along the bottom of the picture
//   watchdog=1     -> Wi-Fi link watchdog (0 = off)
//   decoder=auto   -> H.264 decoder: auto, hw (V4L2), sw (FFmpeg), off
//
// Test options:  --sim WxH --dump file.ppm   (no framebuffer; snapshots)
//                --config path  --port n  --stats 0|1

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "turbojpeg.h"
#include "v4l2dec.h"
#include "swdec.h"
#include "adpcm.h"
#include "kms.h"
#include <drm/drm_fourcc.h>
#include <linux/videodev2.h>

#define VERSION "0.8.0"
#define NBUF 8
#define NDEC 3

// ---------------------------------------------------------------- utils
static double now_s(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}
// Log to stderr (the system journal) and, when enabled, to a file on the
// boot partition that can be read on any computer: webcamext-log.txt.
static FILE *logfile;
static long logfile_bytes;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *logfile_path = "/boot/firmware/webcamext-log.txt";
static void logf_(const char *fmt, ...) {
  char msg[600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  fprintf(stderr, "%s\n", msg);
  pthread_mutex_lock(&log_lock);
  if (logfile) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    int n = fprintf(logfile, "%7ld.%03ld  %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000, msg);
    if (n > 0) logfile_bytes += n;
    fflush(logfile);
    // Force it onto the card every 10 s (and at once for problems), not on every
    // line: a slow SD card write must not hold up the video.
    static double last_sync;
    double tnow = ts.tv_sec + ts.tv_nsec / 1e9;
    int routine = !strncmp(msg, "MJPEG", 5) || !strncmp(msg, "H.264", 5) || !strncmp(msg, "hw:", 3);
    if (!routine || tnow - last_sync >= 10) { fsync(fileno(logfile)); last_sync = tnow; }
    if (logfile_bytes > 4L * 1024 * 1024) {  // keep it small: start over at 4 MB
      logfile = freopen(logfile_path, "w", logfile);
      logfile_bytes = 0;
      if (logfile) fprintf(logfile, "(log restarted at 4 MB)\n");
    }
  }
  pthread_mutex_unlock(&log_lock);
}
// kms.c reports through this.
void kms_logf(const char *fmt, ...) {
  char msg[400];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  logf_("display: %s", msg);
}

// ---------------------------------------------------------------- config
static int cfg_port = 5004, cfg_stats = 1, cfg_link = 1, cfg_watchdog = 1;
static char cfg_ssid[64] = "WebcamExt-1";
static char cfg_decoder[8] = "auto";
static int cfg_logfile = 0;  // log_file=1 in webcamext.txt turns the log file on
static int cfg_usb_mic = 1;  // usb_mic=0: no USB microphone on the data port
static int cfg_conceal = 1;  // H.264: keep decoding after a lost packet (see h264_on_loss)
static char cfg_display[12] = "auto";  // auto = KMS planes, overlay = KMS but keep the canvas on, fb = old drawing

static void load_config(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) { logf_("config %s not found, using defaults", path); return; }
  char line[256];
  while (fgets(line, sizeof line, f)) {
    char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '#' || *p == ';' || !*p) continue;
    char *eq = strchr(p, '=');
    if (!eq) continue;
    *eq = 0;
    char *k = p, *v = eq + 1;
    for (char *e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
    while (*v == ' ' || *v == '\t') v++;
    for (char *e = v + strlen(v); e > v && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '); ) *--e = 0;
    if (!strcmp(k, "port")) cfg_port = atoi(v);
    else if (!strcmp(k, "show_stats")) cfg_stats = atoi(v);
    else if (!strcmp(k, "link")) cfg_link = atoi(v);
    else if (!strcmp(k, "watchdog")) cfg_watchdog = atoi(v);
    else if (!strcmp(k, "decoder")) snprintf(cfg_decoder, sizeof cfg_decoder, "%s", v);
    else if (!strcmp(k, "display")) snprintf(cfg_display, sizeof cfg_display, "%s", v);
    else if (!strcmp(k, "log_file")) cfg_logfile = atoi(v);
    else if (!strcmp(k, "h264_conceal")) cfg_conceal = atoi(v);
    else if (!strcmp(k, "usb_mic")) cfg_usb_mic = atoi(v);
  }
  fclose(f);
  if (cfg_link < 1 || cfg_link > 99) cfg_link = 1;
  snprintf(cfg_ssid, sizeof cfg_ssid, "WebcamExt-%d", cfg_link);
}

// ---------------------------------------------------------------- display
static int scr_w, scr_h, scr_bpp, scr_stride;  // stride in bytes
static uint8_t *scr;                            // framebuffer (or sim buffer)
static int sim_mode;
static int use_kms;  // video and stats on their own display planes (scaled in hardware)
static pthread_mutex_t disp_lock = PTHREAD_MUTEX_INITIALIZER;

static int open_fb(const char *dev) {
  int fd = open(dev, O_RDWR);
  if (fd < 0) { logf_("open %s: %s", dev, strerror(errno)); return -1; }
  struct fb_var_screeninfo v;
  struct fb_fix_screeninfo fx;
  if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &fx)) {
    logf_("fb ioctl failed"); close(fd); return -1;
  }
  scr_w = v.xres; scr_h = v.yres; scr_bpp = v.bits_per_pixel; scr_stride = fx.line_length;
  if (scr_bpp != 16 && scr_bpp != 32) { logf_("unsupported fb depth %d", scr_bpp); return -1; }
  scr = mmap(NULL, (size_t)fx.line_length * v.yres_virtual, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (scr == MAP_FAILED) { logf_("fb mmap failed"); return -1; }
  logf_("framebuffer %s: %dx%d %d bpp", dev, scr_w, scr_h, scr_bpp);
  return 0;
}

static inline void put_px(int x, int y, uint32_t rgb) {
  uint8_t *p = scr + (size_t)y * scr_stride;
  if (scr_bpp == 32) ((uint32_t *)p)[x] = rgb;
  else ((uint16_t *)p)[x] = ((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x1F);
}
static inline uint32_t get_px(int x, int y) {
  uint8_t *p = scr + (size_t)y * scr_stride;
  if (scr_bpp == 32) return ((uint32_t *)p)[x];
  uint16_t c = ((uint16_t *)p)[x];
  return ((c & 0xF800) << 8) | ((c & 0x07E0) << 5) | ((c & 0x1F) << 3);
}
static void fill_rect(int x, int y, int w, int h, uint32_t rgb) {
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > scr_w) w = scr_w - x;
  if (y + h > scr_h) h = scr_h - y;
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) put_px(x + i, y + j, rgb);
}
// scale = 1 or 2 (pixel doubling)
static int text_width(const char *s, int scale) { return (int)strlen(s) * FONT_W * scale; }
static void draw_text(int x, int y, const char *s, uint32_t rgb, int scale) {
  for (; *s; s++, x += FONT_W * scale) {
    int c = (unsigned char)*s;
    if (c < 32 || c > 126) c = '?';
    const uint8_t *g = FONT_DATA[c - 32];
    for (int j = 0; j < FONT_H * scale; j++) {
      int py = y + j;
      if (py < 0 || py >= scr_h) continue;
      for (int i = 0; i < FONT_W * scale; i++) {
        int px = x + i;
        if (px < 0 || px >= scr_w) continue;
        int a = g[(j / scale) * FONT_W + i / scale];
        if (!a) continue;
        uint32_t b = get_px(px, py), o = 0;
        for (int sh = 0; sh <= 16; sh += 8) {
          int cb = (b >> sh) & 0xFF, cf = (rgb >> sh) & 0xFF;
          o |= (uint32_t)((cf * a + cb * (255 - a)) / 255) << sh;
        }
        put_px(px, py, o);
      }
    }
  }
}
static int text_width_q(const char *s, int q) { return (int)strlen(s) * FONT_W * q / 2; }
static void draw_text_q(int x, int y, const char *s, uint32_t rgb, int q) {
  int cw = FONT_W * q / 2, ch = FONT_H * q / 2;
  for (; *s; s++, x += cw) {
    int c = (unsigned char)*s;
    if (c < 32 || c > 126) c = '?';
    const uint8_t *g = FONT_DATA[c - 32];
    for (int j = 0; j < ch; j++) {
      int py = y + j;
      if (py < 0 || py >= scr_h) continue;
      for (int i = 0; i < cw; i++) {
        int px = x + i;
        if (px < 0 || px >= scr_w) continue;
        int a = g[(j * 2 / q) * FONT_W + i * 2 / q];
        if (!a) continue;
        uint32_t b = get_px(px, py), o = 0;
        for (int sh = 0; sh <= 16; sh += 8) {
          int cb = (b >> sh) & 0xFF, cf = (rgb >> sh) & 0xFF;
          o |= (uint32_t)((cf * a + cb * (255 - a)) / 255) << sh;
        }
        put_px(px, py, o);
      }
    }
  }
}
// The stats box is opaque and reserved: video is never drawn under it, and the
// box is only repainted when its text changes (once a second). Drawing the
// video and then the text over it every frame made the text flicker.
static int box_on, box_x1, box_y0, box_drawn;          // under disp_lock
static char box_l1[200], box_l2[200];
static void stats_box_update(const char *l1, const char *l2) {
  if (!cfg_stats || !l1[0]) {
    if (use_kms && box_drawn) kms_stats_hide();
    box_on = 0; box_drawn = 0; return;
  }
  int q = scr_h >= 1000 ? 3 : 2;
  if (q == 3 && (text_width_q(l1, 3) > scr_w - 24 || text_width_q(l2, 3) > scr_w - 24)) q = 2;
  int lh = FONT_H * q / 2;
  int y2 = scr_h - lh - 10, y1 = l2[0] ? y2 - lh - 6 : y2;
  int w1 = text_width_q(l1, q), w2 = text_width_q(l2, q);
  int x1 = (w1 > w2 ? w1 : w2) + 24, y0 = y1 - 8;
  if (x1 > scr_w) x1 = scr_w;
  if (box_drawn && box_on && x1 == box_x1 && y0 == box_y0 && !strcmp(l1, box_l1) && !strcmp(l2, box_l2)) return;
  if (use_kms) {
    // Draw into the stats plane's own buffer by pointing the drawing code at it.
    int st;
    uint8_t *buf = kms_stats_begin(x1, scr_h - y0, &st);
    if (buf) {
      uint8_t *s_scr = scr; int s_w = scr_w, s_h = scr_h, s_st = scr_stride, s_bpp = scr_bpp;
      scr = buf; scr_w = x1; scr_h = s_h - y0; scr_stride = st; scr_bpp = 32;
      fill_rect(0, 0, scr_w, scr_h, 0x10141C);
      draw_text_q(12, y1 - y0, l1, 0xFFFFFF, q);
      if (l2[0]) draw_text_q(12, y2 - y0, l2, 0xC8E6FF, q);
      scr = s_scr; scr_w = s_w; scr_h = s_h; scr_stride = s_st; scr_bpp = s_bpp;
      kms_stats_show(0, y0);
    }
    box_on = 0;  // nothing reserved on the canvas: the video plane is separate
    box_x1 = x1; box_y0 = y0;
    snprintf(box_l1, sizeof box_l1, "%s", l1);
    snprintf(box_l2, sizeof box_l2, "%s", l2);
    box_drawn = 1;
    return;
  }
  // A smaller box frees some area: the next video frame paints it.
  box_on = 1; box_x1 = x1; box_y0 = y0;
  fill_rect(0, y0, x1, scr_h - y0, 0x10141C);
  draw_text_q(12, y1, l1, 0xFFFFFF, q);
  if (l2[0]) draw_text_q(12, y2, l2, 0xC8E6FF, q);
  snprintf(box_l1, sizeof box_l1, "%s", l1);
  snprintf(box_l2, sizeof box_l2, "%s", l2);
  box_drawn = 1;
}
// First screen column of row sy that video may use, given the box.
static inline int video_x0(int sy) { return box_on && sy >= box_y0 ? box_x1 : 0; }

static void draw_center(int y, const char *s, uint32_t rgb, int scale) {
  draw_text((scr_w - text_width(s, scale)) / 2, y, s, rgb, scale);
}

// ---------------------------------------------------------------- frames
enum { F_FREE, F_FILL, F_READY, F_DECODE };
typedef struct {
  int state;
  uint8_t *data;
  size_t len, cap;
  uint64_t seq;  // frame order
} Frame;

static Frame frames[NBUF];
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t q_cond = PTHREAD_COND_INITIALIZER;
static uint64_t last_shown_seq;
static volatile double last_frame_time;  // when a frame was last displayed
static volatile double last_rx_time;     // when any packet last arrived from the remote

// stats (protected by q_lock)
static unsigned st_pkts, st_bytes, st_ok, st_lost, st_skipped, st_shown, st_late;
static double st_dec_ms_sum;
static int st_w, st_h;
static char stats_line[200], stats_line2[200];

static void frame_reserve(Frame *f, size_t need) {
  if (need <= f->cap) return;
  size_t nc = f->cap ? f->cap : 256 * 1024;
  while (nc < need) nc *= 2;
  f->data = realloc(f->data, nc);
  f->cap = nc;
}

// ---------------------------------------------------------------- RFC 2435 header
static const uint8_t zigzag[64] = {
  0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
  41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
  30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static const uint8_t std_luma[64] = {  // natural order
  16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57,
  69, 56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64,
  81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
static const uint8_t std_chroma[64] = {
  17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
  99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
  99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};

static void make_tables(int q, uint8_t *lq, uint8_t *cq) {  // RFC 2435 appendix A (zig-zag out)
  if (q < 1) q = 1;
  if (q > 99) q = 99;
  int factor = q < 50 ? 5000 / q : 200 - q * 2;
  for (int i = 0; i < 64; i++) {
    int l = (std_luma[zigzag[i]] * factor + 50) / 100;
    int c = (std_chroma[zigzag[i]] * factor + 50) / 100;
    lq[i] = l < 1 ? 1 : l > 255 ? 255 : l;
    cq[i] = c < 1 ? 1 : c > 255 ? 255 : c;
  }
}

static size_t make_headers(uint8_t *p, int type, int w, int h, const uint8_t *lq,
                           const uint8_t *cq, int dri) {
  uint8_t *s = p;
  *p++ = 0xFF; *p++ = 0xD8;
  for (int t = 0; t < 2; t++) {
    *p++ = 0xFF; *p++ = 0xDB; *p++ = 0; *p++ = 67; *p++ = t;
    memcpy(p, t ? cq : lq, 64); p += 64;
  }
  if (dri) { *p++ = 0xFF; *p++ = 0xDD; *p++ = 0; *p++ = 4; *p++ = dri >> 8; *p++ = dri; }
  *p++ = 0xFF; *p++ = 0xC0; *p++ = 0; *p++ = 17; *p++ = 8;
  *p++ = h >> 8; *p++ = h; *p++ = w >> 8; *p++ = w; *p++ = 3;
  *p++ = 0; *p++ = type ? 0x22 : 0x21; *p++ = 0;
  *p++ = 1; *p++ = 0x11; *p++ = 1;
  *p++ = 2; *p++ = 0x11; *p++ = 1;
  // No DHT: libjpeg-turbo supplies the standard tables (Motion-JPEG convention).
  *p++ = 0xFF; *p++ = 0xDA; *p++ = 0; *p++ = 12; *p++ = 3;
  *p++ = 0; *p++ = 0x00; *p++ = 1; *p++ = 0x11; *p++ = 2; *p++ = 0x11;
  *p++ = 0; *p++ = 63; *p++ = 0;
  return p - s;
}

// ---------------------------------------------------------------- receive
static int sock_fd = -1;

static Frame *grab_fill_buffer(void) {  // caller holds q_lock
  for (int i = 0; i < NBUF; i++)
    if (frames[i].state == F_FREE) { frames[i].state = F_FILL; return &frames[i]; }
  // No free buffer: steal the oldest READY frame (decoders are behind).
  Frame *old = NULL;
  for (int i = 0; i < NBUF; i++)
    if (frames[i].state == F_READY && (!old || frames[i].seq < old->seq)) old = &frames[i];
  if (old) { old->state = F_FILL; st_skipped++; }
  return old;
}

static void h264_rtp(const uint8_t *p, size_t n, uint16_t seq, uint32_t ts, int marker);
static void audio_rtp(const uint8_t *p, size_t n);

static void *rx_thread(void *arg) {
  (void)arg;
  static uint8_t pkt[65536];
  uint8_t lq[64], cq[64];
  int have_tables = 0;
  uint32_t cur_ts = 0;
  int in_frame = 0, broken = 0;
  uint32_t expect_off = 0;
  uint64_t seq = 0;
  Frame *f = NULL;

  for (;;) {
    ssize_t n = recv(sock_fd, pkt, sizeof pkt, 0);
    if (n < 0) { if (errno == EINTR) continue; logf_("recv: %s", strerror(errno)); sleep(1); continue; }
    last_rx_time = now_s();
    if (n < 13 || (pkt[0] >> 6) != 2) continue;
    int cc = pkt[0] & 0x0F;
    int marker = pkt[1] & 0x80;
    uint32_t ts = (uint32_t)pkt[4] << 24 | pkt[5] << 16 | pkt[6] << 8 | pkt[7];
    size_t hl = 12 + 4 * cc;
    size_t end = n;
    if (pkt[0] & 0x20) { if (pkt[n - 1] >= end) continue; end -= pkt[n - 1]; }  // padding
    if (pkt[0] & 0x10) {                                                         // extension
      if (hl + 4 > end) continue;
      hl += 4 + 4 * ((pkt[hl + 2] << 8) | pkt[hl + 3]);
    }
    if (hl >= end) continue;
    if ((pkt[1] & 0x7F) == 97) {  // audio (IMA ADPCM, see adpcm.h)
      audio_rtp(pkt + hl, end - hl);
      continue;
    }
    if ((pkt[1] & 0x7F) == 96) {  // H.264 (RFC 6184)
      h264_rtp(pkt + hl, end - hl, (uint16_t)((pkt[2] << 8) | pkt[3]), ts, marker);
      continue;
    }
    if (hl + 8 > end) continue;
    const uint8_t *j = pkt + hl;
    uint32_t off = (uint32_t)j[1] << 16 | j[2] << 8 | j[3];
    int type = j[4], q = j[5], w = j[6] * 8, h = j[7] * 8;
    size_t pos = hl + 8;
    int dri = 0;
    if (type >= 64 && type <= 127) {
      if (pos + 4 > end) continue;
      dri = (pkt[pos] << 8) | pkt[pos + 1];
      pos += 4;
      type -= 64;
    }
    if (type > 1) continue;  // only 4:2:2 / 4:2:0
    if (w == 0) w = 2048;     // (RFC: 0 means >2040; not expected)
    if (h == 0) h = 2048;

    pthread_mutex_lock(&q_lock);
    st_pkts++;
    st_bytes += n;
    pthread_mutex_unlock(&q_lock);

    if (in_frame && ts != cur_ts) {  // previous frame never completed
      pthread_mutex_lock(&q_lock);
      if (!broken) st_lost++;
      if (f) { f->state = F_FREE; f = NULL; }
      pthread_mutex_unlock(&q_lock);
      in_frame = 0;
    }
    if (!in_frame) {
      if (off != 0) continue;  // missed the start of this frame; wait for the next
      in_frame = 1; broken = 0; cur_ts = ts; expect_off = 0;
    }
    if (broken) { if (marker) in_frame = 0; continue; }

    if (off == 0) {
      if (q >= 128) {
        if (pos + 4 > end) { broken = 1; continue; }
        int prec = pkt[pos + 1];
        int qlen = (pkt[pos + 2] << 8) | pkt[pos + 3];
        pos += 4;
        if (qlen > 0) {
          if (prec != 0 || qlen < 128 || pos + qlen > end) { broken = 1; continue; }
          memcpy(lq, pkt + pos, 64);
          memcpy(cq, pkt + pos + 64, 64);
          have_tables = 1;
          pos += qlen;
        } else if (!have_tables) { broken = 1; continue; }
      } else {
        make_tables(q, lq, cq);
      }
      pthread_mutex_lock(&q_lock);
      f = grab_fill_buffer();
      pthread_mutex_unlock(&q_lock);
      if (!f) { broken = 1; continue; }
      frame_reserve(f, 1024);
      f->len = make_headers(f->data, type, w, h, lq, cq, dri);
    }
    if (off != expect_off || !f) {  // lost a packet
      broken = 1;
      pthread_mutex_lock(&q_lock);
      st_lost++;
      if (f) { f->state = F_FREE; f = NULL; }
      pthread_mutex_unlock(&q_lock);
      if (marker) in_frame = 0;
      continue;
    }
    size_t plen = end - pos;
    frame_reserve(f, f->len + plen + 2);
    memcpy(f->data + f->len, pkt + pos, plen);
    f->len += plen;
    expect_off += plen;

    if (marker) {
      f->data[f->len++] = 0xFF;
      f->data[f->len++] = 0xD9;
      pthread_mutex_lock(&q_lock);
      f->seq = ++seq;
      f->state = F_READY;
      st_ok++;
      pthread_cond_signal(&q_cond);
      pthread_mutex_unlock(&q_lock);
      f = NULL;
      in_frame = 0;
    }
  }
  return NULL;
}

// ---------------------------------------------------------------- decode + show
typedef struct { int ox, oy, tw, th; } Layout;
static Layout cur_layout;
// The real screen size, set once at start-up. Video placement must use these:
// scr_w/scr_h are briefly pointed at the stats box while it is drawn, and a
// decoder thread reading them then placed frames at a tiny or shifted size.
static int out_w, out_h;

// KMS path: decode the JPEG straight into a video-plane buffer (YUV, no
// colour conversion or scaling on the CPU) and flip it onto the screen.
// Returns 1 if the frame was handled (shown or dropped), 0 to fall back.
static void kms_flip(KmsBuf *b, int fw, int fh, int tw, int th, uint64_t fseq, double dec_ms) {
  pthread_mutex_lock(&q_lock);
  int show = !fseq || fseq > last_shown_seq;  // fseq 0: H.264, always in order
  if (fseq && show) last_shown_seq = fseq;
  if (!show) st_late++;
  if (fseq) st_dec_ms_sum += dec_ms;
  st_w = fw; st_h = fh;
  char sline[200], sline2[200];
  memcpy(sline, stats_line, sizeof sline);
  memcpy(sline2, stats_line2, sizeof sline2);
  pthread_mutex_unlock(&q_lock);
  if (!show) { kms_release_buf(b); return; }
  Layout L = {(out_w - tw) / 2, (out_h - th) / 2, tw, th};
  pthread_mutex_lock(&disp_lock);
  if (memcmp(&L, &cur_layout, sizeof L)) {  // size changed: black canvas behind the video
    logf_("video %dx%d %s shown at %d,%d size %dx%d", fw, fh, fseq ? "MJPEG" : "H.264", L.ox, L.oy, tw, th);
    fill_rect(0, 0, scr_w, scr_h, 0);
    cur_layout = L;
    box_drawn = 0;
  }
  stats_box_update(sline, sline2);
  kms_set_full_range(fseq != 0);  // MJPEG frames carry a sequence number; H.264 passes 0
  int r = kms_show_video(b, L.ox, L.oy, tw, th);
  last_frame_time = now_s();
  pthread_mutex_unlock(&disp_lock);
  if (r == 0) {
    pthread_mutex_lock(&q_lock);
    st_shown++;
    pthread_mutex_unlock(&q_lock);
  }
}

static int kms_mjpeg(tjhandle tj, Frame *f, int fw, int fh, int tw, int th, double t0) {
  int ss = tj3Get(tj, TJPARAM_SUBSAMP);
  uint32_t fmt = ss == TJSAMP_420 ? DRM_FORMAT_YUV420 : ss == TJSAMP_422 ? DRM_FORMAT_YUV422 : DRM_FORMAT_XRGB8888;
  if (!kms_supports(fmt)) fmt = DRM_FORMAT_XRGB8888;
  if (!kms_supports(fmt)) return 0;
  KmsBuf *b = kms_get_buf(fw, fh, fmt);
  if (!b) return 0;
  uint8_t *pl[3]; int pitch[3];
  kms_buf_planes(b, pl, pitch);
  tjscalingfactor one = {1, 1};
  tj3SetScalingFactor(tj, one);
  tj3Set(tj, TJPARAM_FASTDCT, 1);
  tj3Set(tj, TJPARAM_FASTUPSAMPLE, 1);
  int r;
  if (fmt == DRM_FORMAT_XRGB8888) r = tj3Decompress8(tj, f->data, f->len, pl[0], pitch[0], TJPF_BGRX);
  else r = tj3DecompressToYUVPlanes8(tj, f->data, f->len, pl, pitch);
  if (!(r == 0 || tj3GetErrorCode(tj) == TJERR_WARNING)) { kms_release_buf(b); return 1; }
  kms_flip(b, fw, fh, tw, th, f->seq, (now_s() - t0) * 1000);
  return 1;
}

static void *dec_thread(void *arg) {
  (void)arg;
  tjhandle tj = tj3Init(TJINIT_DECOMPRESS);
  int nsf = 0;
  tjscalingfactor *sfs = tj3GetScalingFactors(&nsf);
  uint8_t *img = NULL;
  size_t img_cap = 0;
  int *xmap = NULL, xmap_n = 0, xmap_src = 0;

  for (;;) {
    pthread_mutex_lock(&q_lock);
    Frame *f = NULL;
    for (;;) {
      int ready = 0;
      for (int i = 0; i < NBUF; i++)
        if (frames[i].state == F_READY) {
          ready++;
          if (!f || frames[i].seq < f->seq) f = &frames[i];
        }
      if (f) {
        // Too far behind? Drop older frames, keep the newest few.
        while (ready > NDEC) {
          f->state = F_FREE; st_skipped++; ready--;
          Frame *nx = NULL;
          for (int i = 0; i < NBUF; i++)
            if (frames[i].state == F_READY && (!nx || frames[i].seq < nx->seq)) nx = &frames[i];
          f = nx;
        }
        break;
      }
      pthread_cond_wait(&q_cond, &q_lock);
    }
    f->state = F_DECODE;
    pthread_mutex_unlock(&q_lock);

    double t0 = now_s();
    int ok = 0, dw = 0, dh = 0, fw = 0, fh = 0;
    if (tj3DecompressHeader(tj, f->data, f->len) == 0) {
      fw = tj3Get(tj, TJPARAM_JPEGWIDTH);
      fh = tj3Get(tj, TJPARAM_JPEGHEIGHT);
      // Fit inside the screen, keep aspect ratio.
      int tw = out_w, th = (int)((long)fh * out_w / fw);
      if (th > out_h) { th = out_h; tw = (int)((long)fw * out_h / fh); }
      if (use_kms && kms_video_ok() && kms_mjpeg(tj, f, fw, fh, tw, th, t0)) goto next_frame;
      // Smallest libjpeg scale-down that is still >= the target size.
      tjscalingfactor best = {1, 1};
      for (int i = 0; i < nsf; i++) {
        if (sfs[i].num > sfs[i].denom) continue;
        int sw = TJSCALED(fw, sfs[i]), sh = TJSCALED(fh, sfs[i]);
        if (sw >= tw && sh >= th && sw <= TJSCALED(fw, best)) best = sfs[i];
      }
      tj3SetScalingFactor(tj, best);
      dw = TJSCALED(fw, best);
      dh = TJSCALED(fh, best);
      size_t need = (size_t)dw * dh * 4;
      if (need > img_cap) { free(img); img = malloc(need); img_cap = need; }
      tj3Set(tj, TJPARAM_FASTDCT, 1);
      tj3Set(tj, TJPARAM_FASTUPSAMPLE, 1);
      int r = tj3Decompress8(tj, f->data, f->len, img, dw * 4, TJPF_BGRX);
      ok = r == 0 || tj3GetErrorCode(tj) == TJERR_WARNING;
      if (ok) {
        double dec_ms = (now_s() - t0) * 1000;
        pthread_mutex_lock(&q_lock);
        uint64_t fseq = f->seq;
        int show = fseq > last_shown_seq;
        if (show) last_shown_seq = fseq;
        else st_late++;
        st_dec_ms_sum += dec_ms;
        st_w = fw; st_h = fh;
        char sline[200], sline2[200];
        memcpy(sline, stats_line, sizeof sline);
        memcpy(sline2, stats_line2, sizeof sline2);
        pthread_mutex_unlock(&q_lock);

        if (show) {
          Layout L = {(out_w - tw) / 2, (out_h - th) / 2, tw, th};
          if (xmap_n != tw || xmap_src != dw) {
            free(xmap);
            xmap = malloc(sizeof(int) * tw);
            for (int x = 0; x < tw; x++) xmap[x] = (int)((long)x * dw / tw);
            xmap_n = tw; xmap_src = dw;
          }
          pthread_mutex_lock(&disp_lock);
          if (memcmp(&L, &cur_layout, sizeof L)) {  // size changed: clear borders
            fill_rect(0, 0, scr_w, scr_h, 0);
            cur_layout = L;
            box_drawn = 0;
          }
          stats_box_update(sline, sline2);
          for (int y = 0; y < th; y++) {
            const uint32_t *src = (const uint32_t *)(img + (size_t)((long)y * dh / th) * dw * 4);
            uint8_t *row = scr + (size_t)(L.oy + y) * scr_stride;
            int xs = video_x0(L.oy + y) - L.ox;
            if (xs < 0) xs = 0;
            if (xs >= tw) continue;
            if (scr_bpp == 32) {
              uint32_t *d = (uint32_t *)row + L.ox;
              if (dw == tw) memcpy(d + xs, src + xs, (tw - xs) * 4);
              else for (int x = xs; x < tw; x++) d[x] = src[xmap[x]];
            } else {
              uint16_t *d = (uint16_t *)row + L.ox;
              for (int x = xs; x < tw; x++) {
                uint32_t c = src[dw == tw ? x : xmap[x]];
                d[x] = ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F);
              }
            }
          }
          last_frame_time = now_s();
          pthread_mutex_unlock(&disp_lock);
          pthread_mutex_lock(&q_lock);
          st_shown++;
          pthread_mutex_unlock(&q_lock);
        }
      }
    }
  next_frame:
    pthread_mutex_lock(&q_lock);
    f->state = F_FREE;
    pthread_mutex_unlock(&q_lock);
  }
  return NULL;
}


// ---------------------------------------------------------------- H.264
// RTP depacketizer -> access-unit queue -> V4L2 hardware decoder -> YUV to
// framebuffer conversion on 3 threads.
static int is_pi5_family(void);
static volatile int h264_ok = 0;           // decoder is up (announced to the remote)
static volatile unsigned kf_req = 1;        // bumped to ask the remote for a keyframe
static FILE *h264_dump;                     // test mode: write the byte stream to a file
static volatile double h264_last_pkt, h264_last_pic, h264_first_fed;
static char h264_err[160] = "not started";
static volatile int h264_sw;              // 1 = software decoder (FFmpeg)

typedef struct { uint8_t *data; size_t len, cap; int idr; int state; uint64_t seq; } AU;  // state: 0 free 1 fill 2 ready
#define NAU 16  // ~0.6 s of frames, so a short decoder stall doesn't throw frames away
static AU aus[NAU];
static pthread_mutex_t au_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t au_cond = PTHREAD_COND_INITIALIZER;

static void au_append(AU *a, const void *d, size_t n) {
  if (a->len + n > a->cap) {
    size_t nc = a->cap ? a->cap : 256 * 1024;
    while (nc < a->len + n) nc *= 2;
    a->data = realloc(a->data, nc);
    a->cap = nc;
  }
  memcpy(a->data + a->len, d, n);
  a->len += n;
}
static void au_sc(AU *a) { static const uint8_t sc[4] = {0, 0, 0, 1}; au_append(a, sc, 4); }

// After a lost packet: conceal = keep decoding the following frames (brief
// smearing until the next keyframe); otherwise freeze until the next keyframe,
// which some webcams only send every 10+ seconds and can't send on request.
static void h264_on_loss(int *waiting_idr) {
  kf_req++;
  if (!cfg_conceal) *waiting_idr = 1;
}

static void h264_rtp(const uint8_t *p, size_t n, uint16_t seq, uint32_t ts, int marker) {
  static int have_seq, broken, waiting_idr = 1, fu_active;
  static uint16_t last_seq;
  static uint32_t cur_ts;
  static AU *cur;
  static uint64_t auseq;

  pthread_mutex_lock(&q_lock);
  st_pkts++;
  st_bytes += n + 12;
  pthread_mutex_unlock(&q_lock);
  h264_last_pkt = now_s();

  if (have_seq && seq != (uint16_t)(last_seq + 1)) {  // packet loss
    broken = 1;
    if (!waiting_idr) h264_on_loss(&waiting_idr);
  }
  last_seq = seq; have_seq = 1;

  if (cur && ts != cur_ts) {  // the previous AU never got its marker
    pthread_mutex_lock(&au_lock); cur->state = 0; pthread_mutex_unlock(&au_lock);
    cur = NULL;
    pthread_mutex_lock(&q_lock); st_lost++; pthread_mutex_unlock(&q_lock);
    if (!waiting_idr) h264_on_loss(&waiting_idr);
  }
  if (!cur) {
    pthread_mutex_lock(&au_lock);
    for (int i = 0; i < NAU && !cur; i++) if (aus[i].state == 0) { cur = &aus[i]; cur->state = 1; }
    pthread_mutex_unlock(&au_lock);
    if (!cur) {  // decoder is behind: this frame is lost, and so is the reference chain
      static uint32_t skip_ts;
      static int skip_any;
      if (!waiting_idr) h264_on_loss(&waiting_idr);
      if (!skip_any || ts != skip_ts) {  // count frames, not packets
        skip_any = 1; skip_ts = ts;
        pthread_mutex_lock(&q_lock); st_skipped++; pthread_mutex_unlock(&q_lock);
      }
      return;
    }
    cur->len = 0; cur->idr = 0; cur_ts = ts; fu_active = 0;
    if (broken && marker == 0) { /* this AU may have lost its start */ }
  }

  uint8_t t = p[0] & 0x1F;
  if (t >= 1 && t <= 23) {
    au_sc(cur); au_append(cur, p, n);
    if (t == 5) cur->idr = 1;
  } else if (t == 24) {  // STAP-A
    size_t i = 1;
    while (i + 2 <= n) {
      size_t L = (p[i] << 8) | p[i + 1];
      i += 2;
      if (L == 0 || i + L > n) break;
      au_sc(cur); au_append(cur, p + i, L);
      if ((p[i] & 0x1F) == 5) cur->idr = 1;
      i += L;
    }
  } else if (t == 28 && n >= 2) {  // FU-A
    uint8_t fh = p[1], nt = fh & 0x1F;
    if (fh & 0x80) {
      uint8_t hdr = (p[0] & 0xE0) | nt;
      au_sc(cur); au_append(cur, &hdr, 1);
      fu_active = 1;
    } else if (!fu_active) broken = 1;  // missed the start of this NAL
    if (fu_active) au_append(cur, p + 2, n - 2);
    if (fh & 0x40) fu_active = 0;
    if (nt == 5) cur->idr = 1;
  }

  if (marker) {
    int keep = !broken && (!waiting_idr || cur->idr);
    pthread_mutex_lock(&au_lock);
    if (keep) {
      if (cur->idr) waiting_idr = 0;
      cur->seq = ++auseq;
      cur->state = 2;
      pthread_cond_signal(&au_cond);
    } else cur->state = 0;
    pthread_mutex_unlock(&au_lock);
    if (!keep) { pthread_mutex_lock(&q_lock); st_lost++; pthread_mutex_unlock(&q_lock); }
    cur = NULL;
    broken = 0;
  }
}

// --- YUV -> framebuffer, split across worker threads
#define NCONV 3
typedef struct { const YuvPic *pic; int ox, oy, tw, th; const int *xmap; int band; } ConvJob;
static ConvJob conv_job;
static pthread_mutex_t conv_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t conv_go = PTHREAD_COND_INITIALIZER, conv_done = PTHREAD_COND_INITIALIZER;
static unsigned conv_gen, conv_left;
static int ytab[256], rv[256], gu[256], gv[256], bu[256];

static inline uint8_t clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static void convert_rows(const ConvJob *j, int y0, int y1) {
  const YuvPic *p = j->pic;
  int nv = p->fourcc == V4L2_PIX_FMT_NV12, nv21 = p->fourcc == V4L2_PIX_FMT_NV21;
  for (int y = y0; y < y1; y++) {
    int sy = (int)((long)y * p->h / j->th);
    const uint8_t *Y = p->y + (size_t)sy * p->ystride;
    const uint8_t *U = p->u + (size_t)(sy >> 1) * p->cstride;
    const uint8_t *V = p->v ? p->v + (size_t)(sy >> 1) * p->cstride : NULL;
    uint8_t *row = scr + (size_t)(j->oy + y) * scr_stride;
    int xs = video_x0(j->oy + y) - j->ox;
    if (xs < 0) xs = 0;
    for (int x = xs; x < j->tw; x++) {
      int sx = j->xmap[x], cx = sx >> 1;
      int u, v;
      if (nv) { u = U[cx * 2]; v = U[cx * 2 + 1]; }
      else if (nv21) { v = U[cx * 2]; u = U[cx * 2 + 1]; }
      else { u = U[cx]; v = V[cx]; }
      int yy = ytab[Y[sx]];
      int r = clamp8((yy + rv[v]) >> 8), g = clamp8((yy - gu[u] - gv[v]) >> 8), b = clamp8((yy + bu[u]) >> 8);
      if (scr_bpp == 32) ((uint32_t *)row)[j->ox + x] = (uint32_t)r << 16 | g << 8 | b;
      else ((uint16_t *)row)[j->ox + x] = (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
    }
  }
}

static void *conv_thread(void *arg) {
  int idx = (int)(intptr_t)arg;
  unsigned seen = 0;
  for (;;) {
    pthread_mutex_lock(&conv_lock);
    while (conv_gen == seen) pthread_cond_wait(&conv_go, &conv_lock);
    seen = conv_gen;
    ConvJob j = conv_job;
    pthread_mutex_unlock(&conv_lock);
    int y0 = j.th * idx / NCONV, y1 = j.th * (idx + 1) / NCONV;
    convert_rows(&j, y0, y1);
    pthread_mutex_lock(&conv_lock);
    if (--conv_left == 0) pthread_cond_signal(&conv_done);
    pthread_mutex_unlock(&conv_lock);
  }
  return NULL;
}

// KMS path for decoded H.264 pictures: copy the planes into a video-plane
// buffer (a plain memcpy, no colour conversion) and flip.
static int kms_yuv(const YuvPic *pic, int tw, int th) {
  uint32_t fmt = pic->fourcc == V4L2_PIX_FMT_NV12 ? DRM_FORMAT_NV12 : pic->fourcc == V4L2_PIX_FMT_NV21 ? DRM_FORMAT_NV21
               : pic->fourcc == V4L2_PIX_FMT_YVU420 ? DRM_FORMAT_YVU420 : DRM_FORMAT_YUV420;
  if (!kms_supports(fmt)) return 0;
  KmsBuf *b = kms_get_buf(pic->w, pic->h, fmt);
  if (!b) return 0;
  uint8_t *pl[3]; int pitch[3];
  kms_buf_planes(b, pl, pitch);
  int w = pic->w, h = pic->h, cw = (w + 1) / 2, ch = (h + 1) / 2;
  for (int y = 0; y < h; y++) memcpy(pl[0] + (size_t)y * pitch[0], pic->y + (size_t)y * pic->ystride, w);
  if (fmt == DRM_FORMAT_NV12 || fmt == DRM_FORMAT_NV21) {
    for (int y = 0; y < ch; y++) memcpy(pl[1] + (size_t)y * pitch[1], pic->u + (size_t)y * pic->cstride, cw * 2);
  } else {
    for (int y = 0; y < ch; y++) {
      memcpy(pl[1] + (size_t)y * pitch[1], pic->u + (size_t)y * pic->cstride, cw);
      memcpy(pl[2] + (size_t)y * pitch[2], pic->v + (size_t)y * pic->cstride, cw);
    }
  }
  kms_flip(b, w, h, tw, th, 0, 0);
  return 1;
}

static void show_yuv(const YuvPic *pic) {
  static int *xmap, xmap_tw, xmap_sw;
  h264_last_pic = now_s();
  int fw = pic->w, fh = pic->h;
  int tw = out_w, th = (int)((long)fh * out_w / fw);
  if (th > out_h) { th = out_h; tw = (int)((long)fw * out_h / fh); }
  if (use_kms && kms_video_ok() && kms_yuv(pic, tw, th)) return;
  if (xmap_tw != tw || xmap_sw != fw) {
    free(xmap);
    xmap = malloc(sizeof(int) * tw);
    for (int x = 0; x < tw; x++) xmap[x] = (int)((long)x * fw / tw);
    xmap_tw = tw; xmap_sw = fw;
  }
  Layout L = {(out_w - tw) / 2, (out_h - th) / 2, tw, th};
  char sline[200], sline2[200];
  pthread_mutex_lock(&q_lock);
  memcpy(sline, stats_line, sizeof sline);
  memcpy(sline2, stats_line2, sizeof sline2);
  st_w = fw; st_h = fh;
  pthread_mutex_unlock(&q_lock);

  pthread_mutex_lock(&disp_lock);
  if (memcmp(&L, &cur_layout, sizeof L)) { fill_rect(0, 0, scr_w, scr_h, 0); cur_layout = L; box_drawn = 0; }
  stats_box_update(sline, sline2);
  pthread_mutex_lock(&conv_lock);
  conv_job = (ConvJob){pic, L.ox, L.oy, tw, th, xmap, 0};
  conv_left = NCONV;
  conv_gen++;
  pthread_cond_broadcast(&conv_go);
  while (conv_left) pthread_cond_wait(&conv_done, &conv_lock);
  pthread_mutex_unlock(&conv_lock);
  last_frame_time = now_s();
  pthread_mutex_unlock(&disp_lock);
  pthread_mutex_lock(&q_lock);
  st_shown++;
  pthread_mutex_unlock(&q_lock);
}

static void *h264_thread(void *arg) {
  (void)arg;
  for (int i = 0; i < 256; i++) {  // BT.601 limited range, 8.8 fixed point
    ytab[i] = 298 * (i - 16) + 128;
    rv[i] = 409 * (i - 128);
    gu[i] = 100 * (i - 128);
    gv[i] = 208 * (i - 128);
    bu[i] = 516 * (i - 128);
  }
  pthread_t t;
  for (int i = 0; i < NCONV; i++) pthread_create(&t, NULL, conv_thread, (void *)(intptr_t)i);

  if (!h264_dump) {
    // Pi 5 family: no H.264 hardware, but plenty of CPU -> FFmpeg.
    // Zero 2W / 3 / 4: V4L2 hardware decoder (too slow in software).
    int want_sw = !strcmp(cfg_decoder, "sw") || (!strcmp(cfg_decoder, "auto") && is_pi5_family());
    int ready = 0;
    if (!strcmp(cfg_decoder, "off")) { snprintf(h264_err, sizeof h264_err, "turned off (decoder=off)"); }
    else if (want_sw) {
      if (swdec_open(2, h264_err, sizeof h264_err) == 0) {
        h264_sw = ready = 1;
        logf_("H.264 software decoder (FFmpeg %s), 2 threads", swdec_version());
      }
    } else {
      // The decoder device can appear a little after we start at boot: retry.
      int ok = 0;
      for (int tries = 0; tries < 30 && !ok; tries++) {
        ok = v4l2dec_open(h264_err, sizeof h264_err) == 0;
        if (!ok) sleep(1);
      }
      if (ok) { ready = 1; logf_("H.264 hardware decoder: %s", v4l2dec_name()); }
    }
    if (!ready) {
      logf_("H.264 disabled: %s (MJPEG only)", h264_err);
      return NULL;
    }
  }
  h264_ok = 1;
  for (;;) {
    AU *a = NULL;
    pthread_mutex_lock(&au_lock);
    for (int i = 0; i < NAU; i++)
      if (aus[i].state == 2 && (!a || aus[i].seq < a->seq)) a = &aus[i];
    if (!a && h264_dump) pthread_cond_wait(&au_cond, &au_lock);
    pthread_mutex_unlock(&au_lock);
    if (a) {
      if (h264_dump) { fwrite(a->data, 1, a->len, h264_dump); fflush(h264_dump); h264_last_pic = now_s(); }
      else {
        if (!h264_first_fed) h264_first_fed = now_s();
        if (h264_sw) {
          if (swdec_feed(a->data, a->len, show_yuv) != 0) kf_req++;  // decode error: get a fresh keyframe
        } else {
          int r = v4l2dec_feed(a->data, a->len, 200);
          if (r != 0) { kf_req++; logf_("H.264: decoder input %s", r == -1 ? "stalled" : "error"); }
        }
      }
      pthread_mutex_lock(&au_lock); a->state = 0; pthread_mutex_unlock(&au_lock);
    }
    if (h264_sw && !a) {  // nothing queued: wait for the next access unit
      pthread_mutex_lock(&au_lock);
      int any = 0;
      for (int i = 0; i < NAU; i++) any |= aus[i].state == 2;
      if (!any) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 20 * 1000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&au_cond, &au_lock, &ts);
      }
      pthread_mutex_unlock(&au_lock);
    }
    if (!h264_dump) {
      int r = h264_sw ? 0 : v4l2dec_service(show_yuv, a ? 0 : 5);
      if (r == -2) { snprintf(h264_err, sizeof h264_err, "decoder setup failed"); h264_ok = 0; return NULL; }
      // Fed frames for a while but nothing ever came out: give up, use MJPEG.
      double t = now_s();
      if (h264_first_fed && h264_last_pic < h264_first_fed && t - h264_first_fed > 6.0 && t - h264_last_pkt < 1.0) {
        snprintf(h264_err, sizeof h264_err, "decoder produced no pictures");
        logf_("H.264 disabled: %s (asking the remote for MJPEG)", h264_err);
        h264_ok = 0;
        return NULL;
      }
    }
  }
  return NULL;
}

// Board model from the device tree, e.g. "Raspberry Pi Zero 2 W Rev 1.0".
static char board_model[96] = "";
static void read_model(void) {
  FILE *f = fopen("/proc/device-tree/model", "r");
  if (!f) return;
  size_t n = fread(board_model, 1, sizeof board_model - 1, f);
  fclose(f);
  board_model[n] = 0;
}
static int is_pi5_family(void) {  // no H.264 hardware decoder on these
  return strstr(board_model, "Raspberry Pi 5") || strstr(board_model, "Compute Module 5") ||
         strstr(board_model, "Raspberry Pi 500");
}

static volatile unsigned wd_reconnects, wd_reloads;  // link watchdog counters (see below)

// Tell the remote what we can decode and when we need a keyframe.
static int hello_fd = -1;
static char remote_ip[32] = "";
static void find_remote(char *ip, size_t n) {
  if (remote_ip[0]) { snprintf(ip, n, "%s", remote_ip); return; }
  snprintf(ip, n, "192.168.4.1");
  FILE *f = fopen("/proc/net/route", "r");
  if (!f) return;
  char line[256], ifn[32];
  unsigned long dst, gw;
  while (fgets(line, sizeof line, f))
    if (sscanf(line, "%31s %lx %lx", ifn, &dst, &gw) == 3 && dst == 0 && gw) {
      struct in_addr a = {(in_addr_t)gw};
      inet_ntop(AF_INET, &a, ip, n);
      break;
    }
  fclose(f);
}
static void send_hello(void) {
  if (hello_fd < 0) hello_fd = socket(AF_INET, SOCK_DGRAM, 0);
  char ip[32], msg[96];
  find_remote(ip, sizeof ip);
  struct sockaddr_in d = {0};
  d.sin_family = AF_INET;
  d.sin_port = htons(5005);
  inet_pton(AF_INET, ip, &d.sin_addr);
  int n = snprintf(msg, sizeof msg, "WXR1 h264=%d jpeg=1 kf=%u wd=%u/%u ver=%s", h264_ok, kf_req,
                   wd_reconnects, wd_reloads, VERSION);
  sendto(hello_fd, msg, n, 0, (struct sockaddr *)&d, sizeof d);
}

// Settings sent back by the remote (from its CONFIG.TXT): "WXS1 show_stats=1 ver=0.4.0"
static char remote_ver[16] = "";
// Remote 0.8.1+: cam=0 test patterns, 1 camera picture, 2 camera open but sending nothing
static volatile int remote_cam = -1;
static volatile double remote_seen;
static void read_remote_settings(void) {
  if (hello_fd < 0) return;
  char buf[160];
  int n;
  while ((n = recv(hello_fd, buf, sizeof buf - 1, MSG_DONTWAIT)) > 0) {
    buf[n] = 0;
    if (strncmp(buf, "WXS1", 4)) continue;
    // The remote's reply proves the link works even while no video comes
    // (camera starting or silent), so the link watchdog leaves Wi-Fi alone.
    remote_seen = last_rx_time = now_s();
    const char *c = strstr(buf, "cam=");
    if (c) {
      int v = atoi(c + 4);
      if (v != remote_cam) logf_("remote: %s", v == 2 ? "camera connected but sending no picture"
                                               : v == 1 ? "camera picture" : "test patterns (no camera)");
      remote_cam = v;
    }
    const char *p = strstr(buf, "show_stats=");
    if (p) {
      int v = atoi(p + 11);
      if (v != cfg_stats) logf_("remote setting: show_stats=%d", v);
      cfg_stats = v;
    }
    const char *v = strstr(buf, "ver=");
    if (v) snprintf(remote_ver, sizeof remote_ver, "%.15s", v + 4);
  }
}


// ---------------------------------------------------------------- audio
// ADPCM packets -> 48 kHz stereo -> ring -> aplay (HDMI). The audio thread
// writes silence when nothing has arrived, so the HDMI audio stays open.
#define AR_FRAMES (48000)           // 1 s ring (stereo frames)
static int16_t aring[AR_FRAMES * 2];
static size_t ar_head, ar_tail;     // frames
static pthread_mutex_t ar_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile double audio_last;
static volatile int audio_rate, audio_ch, audio_codec;
static unsigned st_apkts;
static FILE *audio_file;            // test mode: write PCM here instead of aplay

static size_t ar_fill(void) { return (ar_head + AR_FRAMES - ar_tail) % AR_FRAMES; }

// USB microphone (Pi data port as a USB audio device): its own ring, fed with
// the same 48 kHz stereo frames; usbmic_thread drains it at the computer's pace.
#define UR_FRAMES (48000)
static int16_t uring[UR_FRAMES * 2];
static size_t ur_head, ur_tail;
static volatile int usbmic_on;      // the thread found the USB audio device
static volatile double usbmic_last; // last successful write to it
static size_t ur_fill(void) { return (ur_head + UR_FRAMES - ur_tail) % UR_FRAMES; }
static void ur_push(int16_t l, int16_t r) {
  uring[ur_head * 2] = l;
  uring[ur_head * 2 + 1] = r;
  ur_head = (ur_head + 1) % UR_FRAMES;
  if (ur_head == ur_tail) ur_tail = (ur_tail + 1) % UR_FRAMES;
}

static void ar_push(int16_t l, int16_t r) {
  aring[ar_head * 2] = l;
  aring[ar_head * 2 + 1] = r;
  ar_head = (ar_head + 1) % AR_FRAMES;
  if (ar_head == ar_tail) ar_tail = (ar_tail + 1) % AR_FRAMES;
}

static void audio_rtp(const uint8_t *p, size_t n) {
  static int16_t pcm[2 * 2048];
  static double pos;          // resampler position (input frames)
  static int16_t prevL, prevR;
  static int lastRate;
  int ch, rate, codec;
  int frames = audio_packet_decode(p, (int)n, pcm, 2048, &ch, &rate, &codec);
  if (frames <= 0) return;
  audio_last = now_s();
  audio_rate = rate; audio_ch = ch; audio_codec = codec;
  pthread_mutex_lock(&q_lock); st_apkts++; st_bytes += n + 12; pthread_mutex_unlock(&q_lock);
  if (rate != lastRate) { pos = 0; lastRate = rate; }
  double step = (double)rate / 48000.0;
  pthread_mutex_lock(&ar_lock);
  // Linear interpolation from the packet's rate to 48 kHz. pos runs from
  // -1 (the previous packet's last frame) to frames-1.
  while (pos < frames - 1) {
    int i = (int)(pos < 0 ? -1 : pos);
    double f = pos - i;
    int16_t l0 = i < 0 ? prevL : pcm[i * ch], r0 = i < 0 ? prevR : pcm[i * ch + (ch - 1)];
    int16_t l1 = pcm[(i + 1) * ch], r1 = pcm[(i + 1) * ch + (ch - 1)];
    int16_t l = (int16_t)(l0 + (l1 - l0) * f), r = (int16_t)(r0 + (r1 - r0) * f);
    ar_push(l, r);
    if (usbmic_on) ur_push(l, r);
    pos += step;
  }
  pos -= frames;
  prevL = pcm[(frames - 1) * ch];
  prevR = pcm[(frames - 1) * ch + (ch - 1)];
  // Keep latency bounded: if more than 250 ms is queued, drop to 120 ms.
  if (!audio_file && ar_fill() > 48000 / 4) ar_tail = (ar_head + AR_FRAMES - 48000 * 12 / 100) % AR_FRAMES;
  pthread_mutex_unlock(&ar_lock);
}

static void *audio_thread(void *arg) {
  (void)arg;
  // Zero 2W/3/4: card "vc4hdmi"; Pi 5: "vc4hdmi0" and "vc4hdmi1" (one per HDMI port).
  static const char *devices[] = {"default:CARD=vc4hdmi", "default:CARD=vc4hdmi0", "hdmi:CARD=vc4hdmi,DEV=0",
                                  "default:CARD=vc4hdmi1", "default"};
  const int ndev = (int)(sizeof devices / sizeof devices[0]);
  int16_t buf[480 * 2];  // 10 ms
  FILE *out = NULL;
  int dev = 0;
  signal(SIGPIPE, SIG_IGN);
  for (;;) {
    if (audio_file) {  // test mode: no pacing, no silence
      usleep(5000);
      pthread_mutex_lock(&ar_lock);
      while (ar_fill()) { fwrite(&aring[ar_tail * 2], 4, 1, audio_file); ar_tail = (ar_tail + 1) % AR_FRAMES; }
      pthread_mutex_unlock(&ar_lock);
      fflush(audio_file);
      continue;
    }
    if (!out) {
      if (now_s() - audio_last > 1.0) { usleep(100000); continue; }  // start on the first audio
      char cmd[200];
      snprintf(cmd, sizeof cmd,
               "exec aplay -q -D '%s' -t raw -f S16_LE -r 48000 -c 2 --buffer-time=100000 --period-time=20000 -",
               devices[dev]);
      out = popen(cmd, "w");
      if (!out) { sleep(2); continue; }
      logf_("audio: playing to HDMI via aplay -D %s", devices[dev]);
    }
    pthread_mutex_lock(&ar_lock);
    size_t n = ar_fill() >= 480 ? 480 : 0;
    for (size_t i = 0; i < n; i++) {
      buf[2 * i] = aring[ar_tail * 2];
      buf[2 * i + 1] = aring[ar_tail * 2 + 1];
      ar_tail = (ar_tail + 1) % AR_FRAMES;
    }
    pthread_mutex_unlock(&ar_lock);
    if (!n) memset(buf, 0, sizeof buf);  // nothing queued: silence keeps HDMI audio running
    if (fwrite(buf, sizeof buf, 1, out) != 1 || fflush(out) != 0) {
      int st = pclose(out);
      out = NULL;
      logf_("audio: aplay -D %s stopped (status %d)", devices[dev], st);
      dev = (dev + 1) % ndev;
      sleep(2);
    }
    if (now_s() - audio_last > 10.0 && out) {  // no audio for a while: release the device
      pclose(out);
      out = NULL;
      logf_("audio: stream ended");
    }
  }
  return NULL;
}

// ---------------------------------------------------------------- USB microphone
// webcamext-usbmic (at boot) turns the Pi's USB data port into a USB audio
// device ("Webcam Mic <link>", 48 kHz stereo). Writing to its ALSA card sends
// sound to the computer, which reads it at its own clock. The resampler below
// follows that clock: it keeps about 60 ms queued by adjusting the playback
// speed by up to 0.1 %, so there are no clicks from drift between the
// remote's microphone and the computer.
static volatile double usbmic_ppm;   // current speed adjustment
static volatile int usbmic_fill_ms;  // smoothed queue
static int usbmic_card(char *id, size_t n) {
  FILE *f = fopen("/proc/asound/cards", "r");
  if (!f) return 0;
  char line[256];
  int found = 0;
  while (!found && fgets(line, sizeof line, f)) {
    int num;
    char cid[64];
    if (sscanf(line, " %d [%63[^] ]", &num, cid) == 2 && strstr(line, "UAC2")) { snprintf(id, n, "%s", cid); found = 1; }
  }
  fclose(f);
  return found;
}
static void *usbmic_thread(void *arg) {
  (void)arg;
  if (!cfg_usb_mic) { logf_("usb mic: off (usb_mic=0)"); return NULL; }
  const size_t target = 48000 * 60 / 1000;  // 60 ms
  int16_t buf[480 * 2];                    // 10 ms
  int logged_missing = 0;
  signal(SIGPIPE, SIG_IGN);
  for (;;) {
    char id[64];
    if (!usbmic_card(id, sizeof id)) {
      if (!logged_missing) { logf_("usb mic: no USB audio device (board without a USB device port, or not set up)"); logged_missing = 1; }
      usbmic_on = 0;
      sleep(10);
      continue;
    }
    char cmd[200];
    snprintf(cmd, sizeof cmd, "exec aplay -q -D 'hw:CARD=%s,DEV=0' -t raw -f S16_LE -r 48000 -c 2 "
             "--buffer-time=40000 --period-time=10000 - 2>/dev/null", id);
    FILE *out = popen(cmd, "w");
    if (!out) { sleep(5); continue; }
    logf_("usb mic: ready on %s (Webcam Mic %d)", id, cfg_link);
    pthread_mutex_lock(&ar_lock);
    ur_head = ur_tail = 0;
    pthread_mutex_unlock(&ar_lock);
    usbmic_on = 1;
    double pos = 0, avg = (double)target;
    int primed = 0;
    for (;;) {
      pthread_mutex_lock(&ar_lock);
      size_t fill = ur_fill();
      if (fill > target * 4) {  // the computer was not reading: drop the backlog
        ur_tail = (ur_head + UR_FRAMES - target) % UR_FRAMES;
        fill = target; pos = 0; avg = (double)target;
      }
      avg += (fill - avg) * 0.01;
      double ppm = (avg - (double)target) / 480.0 * 100.0;  // 10 ms off target -> 100 ppm
      if (ppm > 1000) ppm = 1000;
      if (ppm < -1000) ppm = -1000;
      double step = 1.0 + ppm * 1e-6;
      if (!primed && fill >= target) primed = 1;
      int i;
      for (i = 0; i < 480; i++) {
        if (!primed || ur_fill() < 2) {  // nothing queued: silence, and wait for the queue to refill
          primed = 0;
          buf[2 * i] = buf[2 * i + 1] = 0;
          continue;
        }
        size_t a = ur_tail, b = (ur_tail + 1) % UR_FRAMES;
        double f = pos;
        buf[2 * i] = (int16_t)(uring[a * 2] + (uring[b * 2] - uring[a * 2]) * f);
        buf[2 * i + 1] = (int16_t)(uring[a * 2 + 1] + (uring[b * 2 + 1] - uring[a * 2 + 1]) * f);
        pos += step;
        while (pos >= 1.0 && ur_fill() >= 2) { pos -= 1.0; ur_tail = (ur_tail + 1) % UR_FRAMES; }
      }
      pthread_mutex_unlock(&ar_lock);
      usbmic_ppm = ppm;
      usbmic_fill_ms = (int)(avg * 1000 / 48000);
      if (fwrite(buf, sizeof buf, 1, out) != 1 || fflush(out) != 0) break;
      usbmic_last = now_s();
    }
    usbmic_on = 0;
    int st = pclose(out);
    logf_("usb mic: stopped (status %d), retrying", st);
    sleep(5);
  }
  return NULL;
}

// ---------------------------------------------------------------- link watchdog
// The Pi's Wi-Fi chip can occasionally stop passing traffic while it still
// reports "connected"; NetworkManager only reacts to real disconnects.
// The remote streams all the time (test pattern if no camera), so silence
// means the link is stuck:
//   connected, no packets for 10 s     -> reconnect (nmcli)
//   still nothing 30 s later           -> reload the Wi-Fi driver
//   still nothing                      -> alternate every 2 min, then 5 min
//   not connected at all for 2 min     -> reload the driver (in case the chip
//                                         stopped scanning), then every 5 min
// Counters survive service restarts (kept in /run, cleared at reboot).
static volatile int wd_active;   // 0 idle, 1 reconnecting, 2 resetting adapter
static int wlan_ip(char *ip, size_t n) {
  ip[0] = 0;
#ifdef WD_TEST
  if (getenv("WD_UP") && atoi(getenv("WD_UP"))) { snprintf(ip, n, "192.168.4.2"); return 1; }
  return 0;
#endif
  struct ifaddrs *ifa, *i;
  if (getifaddrs(&ifa) == 0) {
    for (i = ifa; i; i = i->ifa_next)
      if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && !strncmp(i->ifa_name, "wlan", 4))
        inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, ip, n);
    freeifaddrs(ifa);
  }
  return ip[0] != 0;
}
#ifdef WD_TEST
#define WD_STATE "/tmp/webcamext-wd-test"
#else
#define WD_STATE "/run/webcamext-wd"
#endif
static void wd_save(void) {
  FILE *f = fopen(WD_STATE, "w");
  if (f) { fprintf(f, "%u %u\n", wd_reconnects, wd_reloads); fclose(f); }
}
static void wd_load(void) {
  FILE *f = fopen(WD_STATE, "r");
  unsigned a, b;
  if (f) { if (fscanf(f, "%u %u", &a, &b) == 2) { wd_reconnects = a; wd_reloads = b; } fclose(f); }
}
static void wd_run(const char *cmd) {
#ifdef WD_TEST
  logf_("watchdog TEST would run: %.60s", cmd); return;
#endif
  int st = system(cmd);
  if (st != 0) logf_("watchdog: command exit status %d", st);
}
static void wd_reconnect(void) {
  wd_active = 1;
  wd_reconnects++; wd_save();
  logf_("watchdog: no data from the remote - reconnecting Wi-Fi (#%u)", wd_reconnects);
  wd_run("nmcli -w 20 connection up webcamext >/dev/null 2>&1");
}
static void wd_reload(void) {
  wd_active = 2;
  wd_reloads++; wd_save();
  logf_("watchdog: resetting the Wi-Fi adapter - reloading brcmfmac (#%u)", wd_reloads);
  wd_run("modprobe -r brcmfmac_wcc 2>/dev/null; modprobe -r brcmfmac_cyw 2>/dev/null; "
         "modprobe -r brcmfmac_bca 2>/dev/null; modprobe -r brcmfmac; sleep 1; modprobe brcmfmac; "
         "sleep 2; rfkill unblock wifi 2>/dev/null; true");
}
static void *watchdog_thread(void *arg) {
  (void)arg;
  wd_load();
  // Connected-but-silent schedule: seconds after the previous step, and action.
  static const int c_wait[] = {10, 30, 120, 120, 300};
  static const char c_reload[] = {0, 1, 0, 1, 1};
  const int nc = 5;
  double start = now_s(), outage = 0, last_action = 0;
  int step = 0;
  for (;;) {
    sleep(1);
    double t = now_s();
    double last = last_rx_time > 0 ? last_rx_time : start;
    if (t - last < 3.0) {  // data is flowing
      if (outage) logf_("watchdog: data flowing again after %.0f s", t - outage);
      outage = 0; step = 0; wd_active = 0;
      continue;
    }
    if (!outage) outage = last;
    double ref = last_action > last ? last_action : last;
    char ip[64];
    int up = wlan_ip(ip, sizeof ip);
    if (wd_active && t - last_action > 25) wd_active = 0;  // the step is done; keep waiting
    if (up) {
      int i = step < nc ? step : nc - 1;
      if (t - ref >= c_wait[i]) {
        if (c_reload[i]) wd_reload(); else wd_reconnect();
        last_action = now_s(); step++;
      }
    } else {
      // Not associated: NetworkManager keeps retrying on its own; the remote
      // may simply be off. Reset the adapter only now and then.
      if (t - ref >= (step ? 300 : 120)) { wd_reload(); last_action = now_s(); step++; }
    }
  }
  return NULL;
}
static void wd_status(char *out, size_t n) {
  out[0] = 0;
  if (wd_active == 1) snprintf(out, n, "No data from the remote - reconnecting Wi-Fi ...");
  else if (wd_active == 2) snprintf(out, n, "Resetting the Wi-Fi adapter ...");
  else if (wd_reconnects || wd_reloads)
    snprintf(out, n, "Wi-Fi recoveries since power-up: %u reconnect%s, %u adapter reset%s", wd_reconnects,
             wd_reconnects == 1 ? "" : "s", wd_reloads, wd_reloads == 1 ? "" : "s");
}

// systemd watchdog: the service is restarted if the main loop stops pinging.
static void sd_notify_(const char *msg) {
  const char *p = getenv("NOTIFY_SOCKET");
  static int fd = -1;
  if (!p || !*p) return;
  struct sockaddr_un a;
  memset(&a, 0, sizeof a);
  a.sun_family = AF_UNIX;
  size_t n = strlen(p);
  if (n >= sizeof a.sun_path) return;
  memcpy(a.sun_path, p, n);
  if (a.sun_path[0] == '@') a.sun_path[0] = 0;
  if (fd < 0) fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd >= 0) sendto(fd, msg, strlen(msg), MSG_NOSIGNAL, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + n);
}

// ---------------------------------------------------------------- link info
// Wi-Fi channel, signal and link rate from "iw dev wlan0 link", every 5 s.
static volatile int link_chan, link_dbm, link_rate, link_rxrate;  // 0 = unknown
static const char *iw_cmd = "iw dev wlan0 link 2>/dev/null";
static void *linkinfo_thread(void *arg) {
  (void)arg;
  for (;;) {
    int chan = 0, dbm = 0, rate = 0, rxrate = 0;
    FILE *f = popen(iw_cmd, "r");
    if (f) {
      char line[256];
      while (fgets(line, sizeof line, f)) {
        const char *p;
        if ((p = strstr(line, "freq:"))) {
          int mhz = (int)atof(p + 5);
          if (mhz == 2484) chan = 14;
          else if (mhz >= 2412 && mhz < 2484) chan = (mhz - 2407) / 5;
          else if (mhz >= 5000 && mhz < 6000) chan = (mhz - 5000) / 5;
        } else if ((p = strstr(line, "signal:"))) dbm = atoi(p + 7);
        else if ((p = strstr(line, "tx bitrate:"))) rate = (int)(atof(p + 11) + 0.5);
        else if ((p = strstr(line, "rx bitrate:"))) rxrate = (int)(atof(p + 11) + 0.5);
      }
      pclose(f);
    }
    if (!rxrate) {  // some drivers only report it per station
      FILE *g = popen("iw dev wlan0 station dump 2>/dev/null", "r");
      if (g) {
        char line[256];
        const char *p;
        while (fgets(line, sizeof line, g))
          if ((p = strstr(line, "rx bitrate:"))) rxrate = (int)(atof(p + 11) + 0.5);
        pclose(g);
      }
    }
    if (!dbm) {  // fall back to the kernel's table
      FILE *w = fopen("/proc/net/wireless", "r");
      char line[256];
      if (w) {
        while (fgets(line, sizeof line, w)) {
          char ifn[32]; int st; float q, lv;
          if (sscanf(line, " %31[^:]: %x %f %f", ifn, &st, &q, &lv) == 4 && !strncmp(ifn, "wlan", 4)) dbm = (int)lv;
        }
        fclose(w);
      }
    }
    link_chan = chan; link_dbm = dbm; link_rate = rate; link_rxrate = rxrate;
    sleep(5);
  }
  return NULL;
}
static void fmt_uptime(char *out, size_t n) {
  double up = 0;
  FILE *f = fopen("/proc/uptime", "r");
  if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
  long m = (long)(up / 60), h = m / 60, d = h / 24;
  if (d) snprintf(out, n, "%ldd%02ldh", d, h % 24);
  else if (h) snprintf(out, n, "%ldh%02ldm", h, m % 60);
  else snprintf(out, n, "%ldm", m);
}
// "Raspberry Pi Zero 2 W Rev 1.0" -> "Pi Zero 2 W"
static void short_model(char *out, size_t n) {
  const char *m = board_model;
  if (!strncmp(m, "Raspberry ", 10)) m += 10;
  snprintf(out, n, "%s", m[0] ? m : "unknown board");
  char *r = strstr(out, " Rev ");
  if (r) *r = 0;
}
// Free memory (MemAvailable) in MB, and the lowest value seen since start-up.
static long mem_free_mb = -1, mem_min_mb = -1;
static void read_mem(void) {
  FILE *f = fopen("/proc/meminfo", "r");
  if (!f) return;
  char line[128];
  long kb = -1;
  while (fgets(line, sizeof line, f))
    if (sscanf(line, "MemAvailable: %ld kB", &kb) == 1) break;
  fclose(f);
  if (kb < 0) return;
  mem_free_mb = kb / 1024;
  if (mem_min_mb < 0 || mem_free_mb < mem_min_mb) mem_min_mb = mem_free_mb;
}
// Second stats line: link and system info, the things support needs to see.
static void build_line2(char *out, size_t n) {
  char up[24], model[64], sig[40] = "", rate[40] = "", mem[48] = "";
  read_mem();
  if (mem_free_mb >= 0) snprintf(mem, sizeof mem, "  mem %ld MB free (min %ld)", mem_free_mb, mem_min_mb);
  fmt_uptime(up, sizeof up);
  short_model(model, sizeof model);
  if (link_dbm) snprintf(sig, sizeof sig, "  %d dBm", link_dbm);
  if (link_rate && link_rxrate) snprintf(rate, sizeof rate, "  in %d / out %d Mbit/s", link_rxrate, link_rate);
  else if (link_rate) snprintf(rate, sizeof rate, "  %d Mbit/s", link_rate);
  char ch[16] = "?";
  if (link_chan) snprintf(ch, sizeof ch, "%d", link_chan);
  snprintf(out, n, "Wi-Fi ch %s%s%s  fixes %u/%u  up %s%s  local %s  remote %s  %s", ch, sig, rate, wd_reconnects,
           wd_reloads, up, mem, VERSION, remote_ver[0] ? remote_ver : "?", model);
}

// ---------------------------------------------------------------- status screen
static void wifi_status(char *out, size_t n) {
  char ip[64];
  wlan_ip(ip, sizeof ip);
  if (ip[0] && link_dbm)
    snprintf(out, n, "Connected to %s  (this Pi: %s)  ch %d  signal %d dBm", cfg_ssid, ip, link_chan, link_dbm);
  else if (ip[0]) snprintf(out, n, "Connected to %s  (this Pi: %s)", cfg_ssid, ip);
  else snprintf(out, n, "Looking for Wi-Fi network %s ...", cfg_ssid);
}

// Waiting screen. The first call paints everything; later calls repaint only
// the text rows, so changing numbers (signal, uptime) don't flicker the screen.
static void waiting_row(int y, int h, const char *s, uint32_t rgb, int scale, int center) {
  fill_rect(0, y - 2, scr_w, h + 4, 0x101820);
  if (center) draw_center(y, s, rgb, scale);
  else draw_text(12, y, s, rgb, scale);
}
static void draw_waiting(const char *wifi, const char *wd, const char *footer, double since, int full) {
  pthread_mutex_lock(&disp_lock);
  if (use_kms && full) { kms_hide_video(); kms_stats_hide(); }
  if (full) fill_rect(0, 0, scr_w, scr_h, 0x101820);
  int s = scr_h >= 900 ? 2 : 1;
  int y = scr_h / 2 - FONT_H * s * 3;
  if (full) draw_center(y, "WebcamExt local", 0x7FD0FF, s);
  y += FONT_H * s * 2;
  const char *msg = since > 0 ? "Video stopped - waiting for the remote" : "Waiting for the remote";
  if (now_s() - remote_seen < 3.0)
    msg = remote_cam == 2 ? "Remote connected - the camera is sending no picture"
                          : "Remote connected - waiting for video";
  waiting_row(y, FONT_H * s, msg, 0xFFFFFF, s, 1);
  y += FONT_H * s * 2;
  waiting_row(y, FONT_H, wifi, 0xB0B0B0, 1, 1);
  waiting_row(y + FONT_H * 2, FONT_H, wd, wd_active ? 0xFFC060 : 0x909090, 1, 1);
  waiting_row(scr_h - FONT_H - 10, FONT_H, footer, 0x808080, 1, 0);
  memset(&cur_layout, 0, sizeof cur_layout);
  box_on = 0; box_drawn = 0;
  pthread_mutex_unlock(&disp_lock);
}

// ---------------------------------------------------------------- main
static int tty_fd = -1;
static void restore_tty(void) {
  if (tty_fd >= 0) ioctl(tty_fd, KDSETMODE, KD_TEXT);
}
static void on_signal(int sig) {
  (void)sig;
  restore_tty();
  _exit(0);
}

static void write_ppm(const char *path) {
  char tmp[512];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return;
  fprintf(f, "P6\n%d %d\n255\n", scr_w, scr_h);
  pthread_mutex_lock(&disp_lock);
  for (int y = 0; y < scr_h; y++)
    for (int x = 0; x < scr_w; x++) {
      uint32_t c = get_px(x, y);
      fputc(c >> 16, f); fputc(c >> 8, f); fputc(c, f);
    }
  pthread_mutex_unlock(&disp_lock);
  fclose(f);
  rename(tmp, path);
}

// Kernel messages about the display, Wi-Fi and errors, copied into the log.
static void *kmsg_thread(void *arg) {
  (void)arg;
  int k = open("/dev/kmsg", O_RDONLY);
  if (k < 0) { logf_("kernel: cannot read /dev/kmsg (%s)", strerror(errno)); return NULL; }
  static const char *keys[] = {"vc4", "drm", "hvs", "v3d", "brcmf", "wlan", "ieee80211", "underrun",
                               "error", "fail", "timeout", "hdmi", "HDMI", "cma", "CMA", "oom", "Out of memory"};
  char buf[2048];
  for (;;) {
    ssize_t n = read(k, buf, sizeof buf - 1);
    if (n < 0) { if (errno == EPIPE) continue; sleep(1); continue; }
    buf[n] = 0;
    char *msg = strchr(buf, ';');
    if (!msg) continue;
    msg++;
    char *nl = strchr(msg, '\n');
    if (nl) *nl = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
      if (strstr(msg, keys[i])) { logf_("kernel: %s", msg); break; }
  }
  return NULL;
}

int main(int argc, char **argv) {
  const char *cfg = "/boot/firmware/webcamext.txt", *fbdev = "/dev/fb0", *dump = NULL;
  int sim_w = 0, sim_h = 0, port_override = 0, stats_override = -1;
  const char *decoder_override = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--config") && i + 1 < argc) cfg = argv[++i];
    else if (!strcmp(argv[i], "--fb") && i + 1 < argc) fbdev = argv[++i];
    else if (!strcmp(argv[i], "--sim") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &sim_w, &sim_h);
    else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
    else if (!strcmp(argv[i], "--port") && i + 1 < argc) port_override = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--stats") && i + 1 < argc) stats_override = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--dump-h264") && i + 1 < argc) h264_dump = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "--audio-out") && i + 1 < argc) audio_file = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "--iw-cmd") && i + 1 < argc) iw_cmd = argv[++i];  // test: fake link info
    else if (!strcmp(argv[i], "--decoder") && i + 1 < argc) decoder_override = argv[++i];
    else if (!strcmp(argv[i], "--remote") && i + 1 < argc) snprintf(remote_ip, sizeof remote_ip, "%s", argv[++i]);
    else if (!strcmp(argv[i], "--version")) { puts(VERSION); return 0; }
    else { fprintf(stderr, "usage: %s [--config f] [--fb dev] [--sim WxH --dump f.ppm] [--port n] [--remote ip] [--dump-h264 f] [--audio-out f.raw]\n", argv[0]); return 1; }
  }
  read_model();
  logf_("webcamext-rx v%s on %s", VERSION, board_model[0] ? board_model : "unknown board");
  load_config(cfg);
  if (port_override) cfg_port = port_override;
  if (stats_override >= 0) cfg_stats = stats_override;
  if (decoder_override) snprintf(cfg_decoder, sizeof cfg_decoder, "%s", decoder_override);
  if (sim_w <= 0 && cfg_logfile && geteuid() == 0) {
    logfile = fopen(logfile_path, "w");  // a fresh log every start
    if (logfile) {
      logf_("webcamext-rx v%s on %s -- log file (log_file=0 in webcamext.txt turns it off)", VERSION,
            board_model[0] ? board_model : "unknown board");
      pthread_t kt;
      pthread_create(&kt, NULL, kmsg_thread, NULL);
      pthread_detach(kt);
    }
  }

  if (sim_w > 0) {
    sim_mode = 1;
    scr_w = sim_w; scr_h = sim_h; scr_bpp = 32; scr_stride = sim_w * 4;
    scr = calloc(1, (size_t)scr_stride * scr_h);
  } else {
    // KMS display planes first (hardware scaling); the old framebuffer
    // drawing is the fallback. The HDMI driver may still be loading at boot.
    char kerr[160] = "";
    if (strcmp(cfg_display, "fb")) {
      for (int tries = 0; tries < 15 && !use_kms; tries++) {
        if (kms_init(kerr, sizeof kerr) == 0) use_kms = 1;
        else sleep(1);
      }
      if (use_kms) {
        scr = kms_canvas(&scr_w, &scr_h, &scr_stride);
        scr_bpp = 32;
        if (!strcmp(cfg_display, "overlay")) kms_set_canvas_hide(0);
        logf_("display: %s%s", kms_info(), strcmp(cfg_display, "overlay") ? "" : " (canvas kept on)");
        if (!kms_video_ok()) logf_("display: no video plane, drawing video on the CPU");
      } else logf_("display: KMS not available (%s), using %s", kerr, fbdev);
    }
    for (int tries = 0; !use_kms && open_fb(fbdev) != 0; tries++) {
      if (tries > 60) return 1;
      sleep(1);
    }
    tty_fd = open("/dev/tty1", O_RDWR);
    if (tty_fd >= 0) ioctl(tty_fd, KDSETMODE, KD_GRAPHICS);  // stop console text/cursor
  }
  signal(SIGTERM, on_signal);
  signal(SIGINT, on_signal);
  atexit(restore_tty);

  sock_fd = socket(AF_INET, SOCK_DGRAM, 0);
  int rb = 8 * 1024 * 1024;
  setsockopt(sock_fd, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
  int one = 1;
  setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in a = {0};
  a.sin_family = AF_INET;
  a.sin_port = htons(cfg_port);
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(sock_fd, (struct sockaddr *)&a, sizeof a)) { logf_("bind: %s", strerror(errno)); return 1; }
  out_w = scr_w; out_h = scr_h;
  logf_("listening on UDP %d, network %s, stats %s", cfg_port, cfg_ssid, cfg_stats ? "on" : "off");

  pthread_t th;
  pthread_create(&th, NULL, rx_thread, NULL);
  for (int i = 0; i < NDEC; i++) pthread_create(&th, NULL, dec_thread, NULL);
  pthread_create(&th, NULL, h264_thread, NULL);
  pthread_create(&th, NULL, audio_thread, NULL);
  if (!sim_mode) pthread_create(&th, NULL, usbmic_thread, NULL);
  pthread_create(&th, NULL, linkinfo_thread, NULL);
#ifdef WD_TEST
  if (cfg_watchdog) {
#else
  if (!sim_mode && cfg_watchdog && !remote_ip[0] && geteuid() == 0 && access("/usr/bin/nmcli", X_OK) == 0) {
#endif
    pthread_create(&th, NULL, watchdog_thread, NULL);
    logf_("link watchdog on");
  } else logf_("link watchdog off");
  sd_notify_("READY=1");

  char wifi[160] = "", shown_wifi[160] = "x", wd[160] = "", shown_wd[160] = "", foot[200] = "", shown_foot[200] = "";
  int shown_since = -1;
  int waiting_drawn = 0;
  double ever_video = 0, last_stat = now_s(), last_dump = now_s();
  for (;;) {
    usleep(200 * 1000);
    double t = now_s();
    int video = last_frame_time > 0 && t - last_frame_time < 2.0;
    if (video) { ever_video = 1; waiting_drawn = 0; }
    else {
      wifi_status(wifi, sizeof wifi);
      wd_status(wd, sizeof wd);
      {
        char up[24], model[64];
        fmt_uptime(up, sizeof up);
        short_model(model, sizeof model);
        snprintf(foot, sizeof foot, "local %s   remote %s   UDP port %d   screen %dx%d   up %s   Wi-Fi fixes %u/%u   %s",
                 VERSION, remote_ver[0] ? remote_ver : "?", cfg_port, scr_w, scr_h, up, wd_reconnects, wd_reloads, model);
      }
      int since = (ever_video > 0) | (now_s() - remote_seen < 3.0 ? 2 + 2 * (remote_cam == 2) : 0);
      if (!waiting_drawn || strcmp(wifi, shown_wifi) || strcmp(wd, shown_wd) || strcmp(foot, shown_foot) ||
          since != shown_since) {
        if (strcmp(wifi, shown_wifi)) logf_("status: %s", wifi);
        draw_waiting(wifi, wd, foot, ever_video, !waiting_drawn);
        strcpy(shown_wifi, wifi);
        strcpy(shown_wd, wd);
        strcpy(shown_foot, foot);
        shown_since = since;
        waiting_drawn = 1;
      }
    }
    if (t - last_stat >= 1.0) {
      double dt = t - last_stat;
      last_stat = t;
      read_remote_settings();
      send_hello();
      sd_notify_("WATCHDOG=1");
      pthread_mutex_lock(&q_lock);
      if (st_pkts) {
        int is264 = t - h264_last_pkt < 1.5;
        if (is264)
          snprintf(stats_line, sizeof stats_line, "H.264%s  %dx%d  %.1f fps  %.1f Mbps  lost %u  skipped %u",
                   h264_sw ? " (sw)" : "", st_w, st_h, st_shown / dt, st_bytes * 8 / dt / 1e6, st_lost, st_skipped);
        else
          snprintf(stats_line, sizeof stats_line,
                   "MJPEG  %dx%d  %.1f fps  %.1f Mbps  lost %u  skipped %u  decode %.0f ms",
                   st_w, st_h, st_shown / dt, st_bytes * 8 / dt / 1e6, st_lost, st_skipped + st_late,
                   st_shown + st_late ? st_dec_ms_sum / (st_shown + st_late) : 0.0);
        if (st_apkts && strlen(stats_line) + 24 < sizeof stats_line)
          snprintf(stats_line + strlen(stats_line), sizeof stats_line - strlen(stats_line), "  audio %dk %s %s",
                   audio_rate / 1000, audio_ch == 2 ? "stereo" : "mono",
                   audio_codec == AUDIO_CODEC_PCM16 ? "none" : audio_codec == AUDIO_CODEC_ULAW ? "low" : "high");
        if (usbmic_on && now_s() - usbmic_last < 1.0 && strlen(stats_line) + 12 < sizeof stats_line)
          snprintf(stats_line + strlen(stats_line), sizeof stats_line - strlen(stats_line), "  usb mic");
        if (use_kms) {
          static long uf0 = -2;
          long uf = kms_underruns();
          if (uf0 == -2) uf0 = uf;
          if (uf >= 0 && strlen(stats_line) + 24 < sizeof stats_line)
            snprintf(stats_line + strlen(stats_line), sizeof stats_line - strlen(stats_line), "  underruns %ld", uf - uf0);
          double fms; int fbusy;
          kms_flip_stats(&fms, &fbusy);
          if (fms >= 0 && strlen(stats_line) + 32 < sizeof stats_line)
            snprintf(stats_line + strlen(stats_line), sizeof stats_line - strlen(stats_line), "  flip %.0f ms%s%s", fms,
                     kms_atomic() ? "" : " (legacy)", fbusy ? "  BUSY" : "");
        }
        build_line2(stats_line2, sizeof stats_line2);
        {  // for the log only: processor speed, temperature, throttling flags
          static char hw[160];
          long mhz = -1, mc = -1; unsigned long thr = 0; int have_thr = 0;
          FILE *g = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "r");
          if (g) { if (fscanf(g, "%ld", &mhz) == 1) mhz /= 1000; fclose(g); }
          g = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
          if (g) { if (fscanf(g, "%ld", &mc) != 1) mc = -1; fclose(g); }
          g = fopen("/sys/devices/platform/soc/soc:firmware/get_throttled", "r");
          if (g) { have_thr = fscanf(g, "%lx", &thr) == 1; fclose(g); }
          snprintf(hw, sizeof hw, "cpu %ld MHz %.1f C%s%s", mhz, mc / 1000.0, have_thr ? " throttled 0x" : "", "");
          if (have_thr) snprintf(hw + strlen(hw), sizeof hw - strlen(hw), "%lx", thr);
          if (usbmic_on)
            snprintf(hw + strlen(hw), sizeof hw - strlen(hw), "  usbmic %s %d ms %+.0f ppm",
                     now_s() - usbmic_last < 1.0 ? "live" : "idle", usbmic_fill_ms, usbmic_ppm);
          logf_("hw: %s", hw);
        }
        logf_("%s | %s", stats_line, stats_line2);
      }
      st_apkts = 0;
      st_pkts = st_bytes = st_ok = st_lost = st_skipped = st_shown = st_late = 0;
      st_dec_ms_sum = 0;
      pthread_mutex_unlock(&q_lock);
    }
    if (sim_mode && dump && t - last_dump >= 1.0) { last_dump = t; write_ppm(dump); }
  }
}
