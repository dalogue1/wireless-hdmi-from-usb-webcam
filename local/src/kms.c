// KMS/DRM display for the local unit. Plain ioctls, no libdrm.
#include "kms.h"

#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <poll.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define NVBUF 7
// Values of the plane "type" property.
enum { PLANE_OVERLAY = 0, PLANE_PRIMARY = 1, PLANE_CURSOR = 2 };

struct KmsBuf {
  int used;          // 0 free, 1 being filled, 2 on screen, 3 just replaced
  int w, h;
  uint32_t fourcc, handle, fb_id;
  uint8_t *map;
  size_t size;
  int pitch[3], offset[3], nplanes;
};

static int fd = -1;
static uint32_t crtc_id, conn_id, crtc_index;
static struct drm_mode_modeinfo mode;
static uint32_t video_plane, stats_plane, stats_alt;
static uint32_t video_formats[64];
static int n_video_formats;
static char info[200];

static uint32_t canvas_handle, canvas_fb;
static uint8_t *canvas_map;
static int canvas_stride;

static KmsBuf vbufs[NVBUF];
static KmsBuf *on_screen, *retiring;
static uint32_t primary_plane;
static int primary_off, canvas_hide = 1;

// Atomic mode setting: each frame is one complete change, applied at a
// screen refresh, and the next one waits until the display reports it is up.
static int atomic_ok;
enum { P_FB, P_CRTC, P_SX, P_SY, P_SW, P_SH, P_CX, P_CY, P_CW, P_CH, NPP };
static const char *pp_names[NPP] = {"FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H",
                                    "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H"};
static uint32_t vprops[NPP], pprops[NPP];
static int flip_pending;
static KmsBuf *flip_buf;  // committed, not yet on screen
static pthread_mutex_t buf_lock = PTHREAD_MUTEX_INITIALIZER;

static KmsBuf sbufs[2];  // stats box, double-buffered
static int sbuf_next, stats_ok = 1, stats_shown;

void kms_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static int xioctl(unsigned long req, void *arg) {
  int r;
  do r = ioctl(fd, req, arg);
  while (r == -1 && (errno == EINTR || errno == EAGAIN));
  return r;
}

// ---------------------------------------------------------------- buffers
static void free_buf(KmsBuf *b) {
  if (b->fb_id) { uint32_t id = b->fb_id; xioctl(DRM_IOCTL_MODE_RMFB, &id); }
  if (b->map) munmap(b->map, b->size);
  if (b->handle) { struct drm_mode_destroy_dumb d = {.handle = b->handle}; xioctl(DRM_IOCTL_MODE_DESTROY_DUMB, &d); }
  b->fb_id = b->handle = 0; b->map = NULL; b->size = 0; b->w = b->h = 0;
}

static int alloc_buf(KmsBuf *b, int w, int h, uint32_t fourcc) {
  int cw = (w + 1) / 2, ch = (h + 1) / 2;
  int hw = h;  // luma rows
  struct drm_mode_create_dumb c = {0};
  memset(b->pitch, 0, sizeof b->pitch);
  memset(b->offset, 0, sizeof b->offset);
  if (fourcc == DRM_FORMAT_XRGB8888 || fourcc == DRM_FORMAT_ARGB8888) {
    c.bpp = 32; c.width = w; c.height = h;
  } else {
    int yp = (w + 127) & ~127;  // chroma pitch = yp/2 stays 64-aligned
    int crows = (fourcc == DRM_FORMAT_YUV422 || fourcc == DRM_FORMAT_YVU422) ? h : ch;
    size_t total;
    if (fourcc == DRM_FORMAT_NV12 || fourcc == DRM_FORMAT_NV21) total = (size_t)yp * hw + (size_t)yp * ch;
    else total = (size_t)yp * hw + 2 * (size_t)(yp / 2) * crows;
    c.bpp = 8; c.width = yp; c.height = (uint32_t)((total + yp - 1) / yp);
    b->pitch[0] = yp; b->offset[0] = 0;
    if (fourcc == DRM_FORMAT_NV12 || fourcc == DRM_FORMAT_NV21) {
      b->pitch[1] = yp; b->offset[1] = yp * hw; b->nplanes = 2;
    } else {
      b->pitch[1] = b->pitch[2] = yp / 2;
      b->offset[1] = yp * hw;
      b->offset[2] = b->offset[1] + (yp / 2) * crows;
      b->nplanes = 3;
    }
  }
  (void)cw;
  if (xioctl(DRM_IOCTL_MODE_CREATE_DUMB, &c)) return -1;
  b->handle = c.handle;
  b->size = c.size;
  if (c.bpp == 32) { b->pitch[0] = c.pitch; b->offset[0] = 0; b->nplanes = 1; }
  struct drm_mode_map_dumb m = {.handle = c.handle};
  if (xioctl(DRM_IOCTL_MODE_MAP_DUMB, &m)) { free_buf(b); return -1; }
  b->map = mmap(NULL, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
  if (b->map == MAP_FAILED) { b->map = NULL; free_buf(b); return -1; }
  struct drm_mode_fb_cmd2 f = {0};
  f.width = w; f.height = h; f.pixel_format = fourcc;
  for (int i = 0; i < b->nplanes; i++) {
    f.handles[i] = c.handle; f.pitches[i] = b->pitch[i]; f.offsets[i] = b->offset[i];
  }
  if (xioctl(DRM_IOCTL_MODE_ADDFB2, &f)) { free_buf(b); return -1; }
  b->fb_id = f.fb_id;
  b->w = w; b->h = h; b->fourcc = fourcc;
  return 0;
}

// ---------------------------------------------------------------- properties
static int find_prop(uint32_t obj, uint32_t type, const char *name, uint32_t *prop_id, uint64_t *val,
                     uint64_t *pmin, uint64_t *pmax, int *immutable) {
  struct drm_mode_obj_get_properties gp = {.obj_id = obj, .obj_type = type};
  if (xioctl(DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &gp) || !gp.count_props) return -1;
  uint32_t *ids = calloc(gp.count_props, 4);
  uint64_t *vals = calloc(gp.count_props, 8);
  gp.props_ptr = (uintptr_t)ids; gp.prop_values_ptr = (uintptr_t)vals;
  int found = -1;
  if (!xioctl(DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &gp)) {
    for (uint32_t i = 0; i < gp.count_props && found < 0; i++) {
      struct drm_mode_get_property p = {.prop_id = ids[i]};
      if (xioctl(DRM_IOCTL_MODE_GETPROPERTY, &p)) continue;
      if (strcmp(p.name, name)) continue;
      *prop_id = ids[i]; if (val) *val = vals[i];
      if (immutable) *immutable = !!(p.flags & DRM_MODE_PROP_IMMUTABLE);
      if ((pmin || pmax) && p.count_values >= 2) {
        uint64_t v[2] = {0};
        struct drm_mode_get_property p2 = {.prop_id = ids[i], .count_values = 2, .values_ptr = (uintptr_t)v};
        if (!xioctl(DRM_IOCTL_MODE_GETPROPERTY, &p2)) {
          if (pmin) *pmin = v[0];
          if (pmax) *pmax = v[1];
        }
      }
      found = 0;
    }
  }
  free(ids); free(vals);
  return found;
}

// Sets an enum property (e.g. COLOR_RANGE) by the name of its value.
static int set_enum(uint32_t obj, const char *prop, const char *value) {
  uint32_t pid; int imm = 1;
  if (find_prop(obj, DRM_MODE_OBJECT_PLANE, prop, &pid, NULL, NULL, NULL, &imm) || imm) return -1;
  struct drm_mode_get_property p = {.prop_id = pid};
  if (xioctl(DRM_IOCTL_MODE_GETPROPERTY, &p) || !p.count_enum_blobs) return -1;
  struct drm_mode_property_enum *en = calloc(p.count_enum_blobs, sizeof *en);
  struct drm_mode_get_property p2 = {.prop_id = pid, .count_enum_blobs = p.count_enum_blobs, .enum_blob_ptr = (uintptr_t)en};
  int r = -1;
  if (!xioctl(DRM_IOCTL_MODE_GETPROPERTY, &p2))
    for (uint32_t i = 0; i < p2.count_enum_blobs; i++)
      if (!strcmp(en[i].name, value)) {
        struct drm_mode_obj_set_property sp = {.value = en[i].value, .prop_id = pid, .obj_id = obj, .obj_type = DRM_MODE_OBJECT_PLANE};
        r = xioctl(DRM_IOCTL_MODE_OBJ_SETPROPERTY, &sp);
        break;
      }
  free(en);
  return r;
}

static void set_zpos(uint32_t plane, uint64_t z) {
  uint32_t pid; uint64_t mn = 0, mx = 0; int imm = 1;
  if (find_prop(plane, DRM_MODE_OBJECT_PLANE, "zpos", &pid, NULL, &mn, &mx, &imm) || imm) return;
  if (z < mn) z = mn;
  if (z > mx) z = mx;
  struct drm_mode_obj_set_property sp = {.value = z, .prop_id = pid, .obj_id = plane, .obj_type = DRM_MODE_OBJECT_PLANE};
  xioctl(DRM_IOCTL_MODE_OBJ_SETPROPERTY, &sp);
}

// ---------------------------------------------------------------- setup
static int try_card(const char *path, char *err, size_t errlen) {
  fd = open(path, O_RDWR | O_CLOEXEC);
  if (fd < 0) { snprintf(err, errlen, "%s: %s", path, strerror(errno)); return -1; }
  struct drm_get_cap cap = {.capability = DRM_CAP_DUMB_BUFFER};
  if (xioctl(DRM_IOCTL_GET_CAP, &cap) || !cap.value) goto fail;
  struct drm_set_client_cap cc = {.capability = DRM_CLIENT_CAP_UNIVERSAL_PLANES, .value = 1};
  xioctl(DRM_IOCTL_SET_CLIENT_CAP, &cc);

  struct drm_mode_card_res res = {0};
  if (xioctl(DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs) goto fail;
  uint32_t *conns = calloc(res.count_connectors, 4), *crtcs = calloc(res.count_crtcs, 4);
  uint32_t *encs = calloc(res.count_encoders ? res.count_encoders : 1, 4), *fbs = calloc(res.count_fbs ? res.count_fbs : 1, 4);
  res.connector_id_ptr = (uintptr_t)conns; res.crtc_id_ptr = (uintptr_t)crtcs;
  res.encoder_id_ptr = (uintptr_t)encs; res.fb_id_ptr = (uintptr_t)fbs;
  int ok = 0;
  if (!xioctl(DRM_IOCTL_MODE_GETRESOURCES, &res)) {
    for (uint32_t i = 0; i < res.count_connectors && !ok; i++) {
      struct drm_mode_get_connector gc = {.connector_id = conns[i]};
      if (xioctl(DRM_IOCTL_MODE_GETCONNECTOR, &gc)) continue;
      if (gc.connection != 1 || !gc.count_modes) continue;  // 1 = connected
      struct drm_mode_modeinfo *modes = calloc(gc.count_modes, sizeof *modes);
      uint32_t *cencs = calloc(gc.count_encoders ? gc.count_encoders : 1, 4);
      uint32_t np = gc.count_props;
      uint32_t *pids = calloc(np ? np : 1, 4); uint64_t *pvals = calloc(np ? np : 1, 8);
      struct drm_mode_get_connector g2 = {.connector_id = conns[i], .count_modes = gc.count_modes,
                                          .modes_ptr = (uintptr_t)modes, .count_encoders = gc.count_encoders,
                                          .encoders_ptr = (uintptr_t)cencs, .count_props = np,
                                          .props_ptr = (uintptr_t)pids, .prop_values_ptr = (uintptr_t)pvals};
      if (!xioctl(DRM_IOCTL_MODE_GETCONNECTOR, &g2) && g2.count_modes) {
        // CRTC: the one already driving this connector (keeps the mode set
        // by video= on the kernel command line), else the first possible.
        uint32_t cid = 0;
        struct drm_mode_modeinfo cur = {0};
        int have_cur = 0;
        if (g2.encoder_id) {
          struct drm_mode_get_encoder ge = {.encoder_id = g2.encoder_id};
          if (!xioctl(DRM_IOCTL_MODE_GETENCODER, &ge) && ge.crtc_id) {
            struct drm_mode_crtc gcr = {.crtc_id = ge.crtc_id};
            if (!xioctl(DRM_IOCTL_MODE_GETCRTC, &gcr)) {
              cid = ge.crtc_id;
              if (gcr.mode_valid) { cur = gcr.mode; have_cur = 1; }
            }
          }
        }
        if (!cid) {
          for (uint32_t e = 0; e < g2.count_encoders && !cid; e++) {
            struct drm_mode_get_encoder ge = {.encoder_id = cencs[e]};
            if (xioctl(DRM_IOCTL_MODE_GETENCODER, &ge)) continue;
            for (uint32_t c = 0; c < res.count_crtcs; c++)
              if (ge.possible_crtcs & (1u << c)) { cid = crtcs[c]; break; }
          }
        }
        if (cid) {
          if (have_cur) mode = cur;
          else {
            mode = modes[0];
            for (uint32_t m = 0; m < g2.count_modes; m++)
              if (modes[m].type & DRM_MODE_TYPE_PREFERRED) { mode = modes[m]; break; }
          }
          crtc_id = cid; conn_id = conns[i];
          for (uint32_t c = 0; c < res.count_crtcs; c++) if (crtcs[c] == cid) crtc_index = c;
          ok = 1;
        }
      }
      free(modes); free(cencs); free(pids); free(pvals);
    }
  }
  free(conns); free(crtcs); free(encs); free(fbs);
  if (!ok) { snprintf(err, errlen, "%s: no connected display", path); close(fd); fd = -1; return -1; }
  return 0;
fail:
  snprintf(err, errlen, "%s: not a display device", path);
  close(fd); fd = -1;
  return -1;
}

static void pick_planes(void) {
  struct drm_mode_get_plane_res pr = {0};
  if (xioctl(DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) || !pr.count_planes) return;
  uint32_t *ids = calloc(pr.count_planes, 4);
  pr.plane_id_ptr = (uintptr_t)ids;
  if (xioctl(DRM_IOCTL_MODE_GETPLANERESOURCES, &pr)) { free(ids); return; }
  uint32_t overlay2 = 0, cursor = 0, primary = 0;
  for (uint32_t i = 0; i < pr.count_planes; i++) {
    struct drm_mode_get_plane gp = {.plane_id = ids[i]};
    if (xioctl(DRM_IOCTL_MODE_GETPLANE, &gp)) continue;
    if (!(gp.possible_crtcs & (1u << crtc_index))) continue;
    uint32_t nf = gp.count_format_types;
    uint32_t *fm = calloc(nf ? nf : 1, 4);
    struct drm_mode_get_plane g2 = {.plane_id = ids[i], .count_format_types = nf, .format_type_ptr = (uintptr_t)fm};
    if (xioctl(DRM_IOCTL_MODE_GETPLANE, &g2)) { free(fm); continue; }
    uint32_t pid; uint64_t type = 0;
    find_prop(ids[i], DRM_MODE_OBJECT_PLANE, "type", &pid, &type, NULL, NULL, NULL);
    int yuv = 0, argb = 0;
    for (uint32_t f = 0; f < nf; f++) {
      if (fm[f] == DRM_FORMAT_YUV420) yuv = 1;
      if (fm[f] == DRM_FORMAT_ARGB8888 || fm[f] == DRM_FORMAT_XRGB8888) argb = 1;
    }
    if (type == PLANE_PRIMARY) primary = ids[i];
    else if (type == PLANE_CURSOR) { if (argb && !cursor) cursor = ids[i]; }
    else if (type == PLANE_OVERLAY) {
      if (yuv && !video_plane) {
        video_plane = ids[i];
        n_video_formats = nf < 64 ? (int)nf : 64;
        memcpy(video_formats, fm, n_video_formats * 4);
      } else if (argb && !overlay2) overlay2 = ids[i];
    }
    free(fm);
  }
  free(ids);
  stats_plane = cursor ? cursor : overlay2;
  stats_alt = cursor ? overlay2 : 0;
  // Order: canvas (primary) < video < stats.
  if (video_plane) set_zpos(video_plane, 64);
  if (stats_plane) set_zpos(stats_plane, 127);
  if (stats_alt) set_zpos(stats_alt, 126);
  primary_plane = primary;
}

int kms_init(char *err, size_t errlen) {
  char e1[120] = "";
  for (int c = 0; c < 4; c++) {
    char path[32];
    snprintf(path, sizeof path, "/dev/dri/card%d", c);
    if (try_card(path, e1, sizeof e1) == 0) break;
  }
  if (fd < 0) { snprintf(err, errlen, "%s", e1[0] ? e1 : "no /dev/dri/card*"); return -1; }

  KmsBuf cb = {0};
  if (alloc_buf(&cb, mode.hdisplay, mode.vdisplay, DRM_FORMAT_XRGB8888)) {
    snprintf(err, errlen, "canvas buffer: %s", strerror(errno)); close(fd); fd = -1; return -1;
  }
  canvas_handle = cb.handle; canvas_fb = cb.fb_id; canvas_map = cb.map; canvas_stride = cb.pitch[0];
  memset(canvas_map, 0, (size_t)canvas_stride * mode.vdisplay);

  struct drm_mode_crtc sc = {0};
  sc.crtc_id = crtc_id; sc.fb_id = canvas_fb;
  sc.set_connectors_ptr = (uintptr_t)&conn_id; sc.count_connectors = 1;
  sc.mode = mode; sc.mode_valid = 1;
  if (xioctl(DRM_IOCTL_MODE_SETCRTC, &sc)) {
    snprintf(err, errlen, "set mode %dx%d: %s", mode.hdisplay, mode.vdisplay, strerror(errno));
    free_buf(&cb); close(fd); fd = -1; return -1;
  }
  pick_planes();
  if (video_plane) {
    struct drm_set_client_cap cc = {.capability = DRM_CLIENT_CAP_ATOMIC, .value = 1};
    if (ioctl(fd, DRM_IOCTL_SET_CLIENT_CAP, &cc) == 0) {
      atomic_ok = 1;
      for (int i = 0; i < NPP; i++) {
        if (find_prop(video_plane, DRM_MODE_OBJECT_PLANE, pp_names[i], &vprops[i], NULL, NULL, NULL, NULL)) {
          kms_logf("video plane has no %s property: atomic off", pp_names[i]);
          atomic_ok = 0;
        }
        if (primary_plane &&
            find_prop(primary_plane, DRM_MODE_OBJECT_PLANE, pp_names[i], &pprops[i], NULL, NULL, NULL, NULL)) {
          kms_logf("primary plane has no %s property: background stays on", pp_names[i]);
          primary_plane = 0;
        }
      }
    } else kms_logf("driver refused atomic mode setting: %s", strerror(errno));
  }
  snprintf(info, sizeof info, "KMS %dx%d@%d, video plane %u, stats plane %u, %s", mode.hdisplay, mode.vdisplay,
           mode.vrefresh, video_plane, stats_plane, atomic_ok ? "atomic flips" : "legacy updates");
  return 0;
}

uint8_t *kms_canvas(int *w, int *h, int *stride) {
  *w = mode.hdisplay; *h = mode.vdisplay; *stride = canvas_stride;
  return canvas_map;
}
const char *kms_info(void) { return info; }
int kms_video_ok(void) { return video_plane != 0; }
int kms_supports(uint32_t f) {
  for (int i = 0; i < n_video_formats; i++) if (video_formats[i] == f) return 1;
  return 0;
}

// ---------------------------------------------------------------- video
KmsBuf *kms_get_buf(int w, int h, uint32_t fourcc) {
  if (!video_plane) return NULL;
  pthread_mutex_lock(&buf_lock);
  KmsBuf *b = NULL;
  for (int i = 0; i < NVBUF && !b; i++)
    if (!vbufs[i].used && vbufs[i].fb_id && vbufs[i].w == w && vbufs[i].h == h && vbufs[i].fourcc == fourcc) b = &vbufs[i];
  if (!b)
    for (int i = 0; i < NVBUF && !b; i++)
      if (!vbufs[i].used) b = &vbufs[i];
  if (b) b->used = 1;
  pthread_mutex_unlock(&buf_lock);
  if (!b) return NULL;
  if (!(b->fb_id && b->w == w && b->h == h && b->fourcc == fourcc)) {
    free_buf(b);
    if (alloc_buf(b, w, h, fourcc)) {
      pthread_mutex_lock(&buf_lock); b->used = 0; pthread_mutex_unlock(&buf_lock);
      return NULL;
    }
  }
  return b;
}

void kms_buf_planes(KmsBuf *b, uint8_t *planes[3], int pitches[3]) {
  for (int i = 0; i < 3; i++) {
    planes[i] = i < b->nplanes ? b->map + b->offset[i] : NULL;
    pitches[i] = i < b->nplanes ? b->pitch[i] : 0;
  }
}

void kms_release_buf(KmsBuf *b) {
  if (!b) return;
  pthread_mutex_lock(&buf_lock); b->used = 0; pthread_mutex_unlock(&buf_lock);
}

static int cur_range = -1;
void kms_set_full_range(int full) {
  if (!video_plane || full == cur_range) return;
  if (set_enum(video_plane, "COLOR_ENCODING", "ITU-R BT.601 YCbCr")) kms_logf("COLOR_ENCODING not set");
  if (set_enum(video_plane, "COLOR_RANGE", full ? "YCbCr full range" : "YCbCr limited range"))
    kms_logf("COLOR_RANGE not set");
  cur_range = full;
}

// The canvas sits on the primary plane under the video. While video is on
// screen it is fully covered, but the display hardware still reads all of it
// every refresh. On a Pi Zero 2W that extra full-screen read, plus scaling the
// video, can be more than the hardware manages in time, and the picture breaks
// up. So the canvas is taken off the screen while video plays.
static void canvas_off(void) {
  if (primary_off || !primary_plane) return;
  struct drm_mode_set_plane sp = {.plane_id = primary_plane, .crtc_id = crtc_id};
  if (xioctl(DRM_IOCTL_MODE_SETPLANE, &sp) == 0) primary_off = 1;
  else { kms_logf("background off refused: %s", strerror(errno)); primary_plane = 0; }
}
static void canvas_on(void) {
  if (!primary_off) return;
  struct drm_mode_set_plane sp = {0};
  sp.plane_id = primary_plane; sp.crtc_id = crtc_id; sp.fb_id = canvas_fb;
  sp.crtc_w = mode.hdisplay; sp.crtc_h = mode.vdisplay;
  sp.src_w = (uint32_t)mode.hdisplay << 16; sp.src_h = (uint32_t)mode.vdisplay << 16;
  if (xioctl(DRM_IOCTL_MODE_SETPLANE, &sp)) {
    struct drm_mode_crtc sc = {0};
    sc.crtc_id = crtc_id; sc.fb_id = canvas_fb;
    sc.set_connectors_ptr = (uintptr_t)&conn_id; sc.count_connectors = 1;
    sc.mode = mode; sc.mode_valid = 1;
    xioctl(DRM_IOCTL_MODE_SETCRTC, &sc);
  }
  primary_off = 0;
}

// Waits for the last atomic flip to reach the screen, then frees the frame
// it replaced. Called with buf_lock NOT held.
static void wait_flip(void) {
  while (flip_pending) {
    struct pollfd pf = {.fd = fd, .events = POLLIN};
    int r = poll(&pf, 1, 200);
    if (r <= 0) { flip_pending = 0; break; }  // no event: don't hang the video
    char ev[1024];
    ssize_t n = read(fd, ev, sizeof ev);
    for (ssize_t o = 0; o + (ssize_t)sizeof(struct drm_event) <= n;) {
      struct drm_event *e = (struct drm_event *)(ev + o);
      if (e->type == DRM_EVENT_FLIP_COMPLETE) flip_pending = 0;
      if (e->length == 0) break;
      o += e->length;
    }
  }
  pthread_mutex_lock(&buf_lock);
  if (flip_buf) {
    if (on_screen && on_screen != flip_buf) on_screen->used = 0;
    on_screen = flip_buf; flip_buf = NULL;
  }
  if (retiring) { retiring->used = 0; retiring = NULL; }
  pthread_mutex_unlock(&buf_lock);
}

static void add_prop(uint32_t *props, uint64_t *vals, int *n, uint32_t id, uint64_t v) {
  props[*n] = id; vals[*n] = v; (*n)++;
}

static int atomic_show(KmsBuf *b, int x, int y, int w, int h) {
  uint32_t objs[2], counts[2], props[2 * NPP];
  uint64_t vals[2 * NPP];
  int nobj = 0, n = 0, n0;
  objs[nobj] = video_plane; n0 = n;
  add_prop(props, vals, &n, vprops[P_FB], b->fb_id);
  add_prop(props, vals, &n, vprops[P_CRTC], crtc_id);
  add_prop(props, vals, &n, vprops[P_SX], 0);
  add_prop(props, vals, &n, vprops[P_SY], 0);
  add_prop(props, vals, &n, vprops[P_SW], (uint64_t)b->w << 16);
  add_prop(props, vals, &n, vprops[P_SH], (uint64_t)b->h << 16);
  add_prop(props, vals, &n, vprops[P_CX], (uint64_t)(int64_t)x);
  add_prop(props, vals, &n, vprops[P_CY], (uint64_t)(int64_t)y);
  add_prop(props, vals, &n, vprops[P_CW], w);
  add_prop(props, vals, &n, vprops[P_CH], h);
  counts[nobj++] = n - n0;
  int off_now = canvas_hide && primary_plane && !primary_off;
  if (off_now) {
    objs[nobj] = primary_plane; n0 = n;
    add_prop(props, vals, &n, pprops[P_FB], 0);
    add_prop(props, vals, &n, pprops[P_CRTC], 0);
    counts[nobj++] = n - n0;
  }
  struct drm_mode_atomic a = {0};
  a.flags = 0;  // blocking: returns once the new frame is on screen
  a.count_objs = nobj;
  a.objs_ptr = (uintptr_t)objs; a.count_props_ptr = (uintptr_t)counts;
  a.props_ptr = (uintptr_t)props; a.prop_values_ptr = (uintptr_t)vals;
  int r = ioctl(fd, DRM_IOCTL_MODE_ATOMIC, &a);
  for (int t = 0; r && errno == EBUSY && t < 12; t++) { usleep(4000); r = ioctl(fd, DRM_IOCTL_MODE_ATOMIC, &a); }
  if (r && errno == EBUSY) return -2;  // display still busy: skip this frame
  if (r && off_now) {  // the driver may refuse a screen without the background: keep it
    kms_logf("atomic commit with the background off refused (%s): keeping it on", strerror(errno));
    primary_plane = 0;
    a.count_objs = 1;
    r = ioctl(fd, DRM_IOCTL_MODE_ATOMIC, &a);
  }
  if (r) {
    kms_logf("atomic commit refused: %s (frame %dx%d fourcc %.4s, at %d,%d size %dx%d)", strerror(errno), b->w, b->h,
             (char *)&b->fourcc, x, y, w, h);
    return -1;
  }
  if (off_now) primary_off = 1;
  return 0;
}

static pthread_mutex_t flip_lock = PTHREAD_MUTEX_INITIALIZER;

static double flip_ms_sum; static int flip_n, flip_busy;
void kms_flip_stats(double *avg_ms, int *busy) {
  pthread_mutex_lock(&flip_lock);
  *avg_ms = flip_n ? flip_ms_sum / flip_n : -1;
  *busy = flip_busy;
  flip_ms_sum = 0; flip_n = 0; flip_busy = 0;
  pthread_mutex_unlock(&flip_lock);
}
static double mono_ms(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

int kms_show_video(KmsBuf *b, int x, int y, int w, int h) {
  pthread_mutex_lock(&flip_lock);
  if (atomic_ok) {
    double t0 = mono_ms();
    int ar = atomic_show(b, x, y, w, h);
    if (ar == -2) { flip_busy++; pthread_mutex_unlock(&flip_lock); kms_release_buf(b); return -1; }
    if (ar == 0) {
      flip_ms_sum += mono_ms() - t0; flip_n++;
      // The commit has finished: the previous frame is no longer read.
      pthread_mutex_lock(&buf_lock);
      if (on_screen && on_screen != b) on_screen->used = 0;
      on_screen = b; b->used = 2;
      pthread_mutex_unlock(&buf_lock);
      pthread_mutex_unlock(&flip_lock);
      return 0;
    }
    atomic_ok = 0;  // fall back to the legacy call for good
    kms_logf("switching to legacy plane updates");
  }
  double tl = mono_ms();
  struct drm_mode_set_plane sp = {0};
  sp.plane_id = video_plane; sp.crtc_id = crtc_id; sp.fb_id = b->fb_id;
  sp.crtc_x = x; sp.crtc_y = y; sp.crtc_w = w; sp.crtc_h = h;
  sp.src_x = 0; sp.src_y = 0; sp.src_w = (uint32_t)b->w << 16; sp.src_h = (uint32_t)b->h << 16;
  if (xioctl(DRM_IOCTL_MODE_SETPLANE, &sp)) {
    static int nerr;
    if (nerr++ < 20) kms_logf("legacy SETPLANE refused: %s (frame %dx%d, size %dx%d)", strerror(errno), b->w, b->h, w, h);
    pthread_mutex_unlock(&flip_lock); kms_release_buf(b); return -1;
  }
  flip_ms_sum += mono_ms() - tl; flip_n++;
  pthread_mutex_lock(&buf_lock);
  if (retiring && retiring != b) retiring->used = 0;
  retiring = NULL;
  if (on_screen && on_screen != b) { on_screen->used = 3; retiring = on_screen; }
  on_screen = b; b->used = 2;
  pthread_mutex_unlock(&buf_lock);
  if (canvas_hide) canvas_off();
  pthread_mutex_unlock(&flip_lock);
  return 0;
}

void kms_hide_video(void) {
  if (!video_plane) return;
  pthread_mutex_lock(&flip_lock);
  wait_flip();
  canvas_on();
  struct drm_mode_set_plane sp = {.plane_id = video_plane, .crtc_id = crtc_id};
  xioctl(DRM_IOCTL_MODE_SETPLANE, &sp);
  pthread_mutex_lock(&buf_lock);
  if (on_screen) on_screen->used = 0;
  if (retiring) retiring->used = 0;
  on_screen = retiring = NULL;
  pthread_mutex_unlock(&buf_lock);
  pthread_mutex_unlock(&flip_lock);
}

void kms_set_canvas_hide(int on) { canvas_hide = on; }
int kms_atomic(void) { return atomic_ok; }

// Count of display underruns (the hardware ran out of time to build a line),
// from the vc4 driver's debugfs file. -1 if not available.
long kms_underruns(void) {
  static int bad;
  if (bad) return -1;
  for (int c = 0; c < 4; c++) {
    char p[64];
    snprintf(p, sizeof p, "/sys/kernel/debug/dri/%d/hvs_underrun", c);
    FILE *f = fopen(p, "r");
    if (!f) continue;
    long n = -1;
    if (fscanf(f, "%ld", &n) != 1) n = -1;
    fclose(f);
    if (n >= 0) return n;
  }
  bad = 1;
  return -1;
}

// ---------------------------------------------------------------- stats
uint8_t *kms_stats_begin(int w, int h, int *stride) {
  if (!stats_plane || !stats_ok) return NULL;
  KmsBuf *b = &sbufs[sbuf_next];
  if (!(b->fb_id && b->w == w && b->h == h)) {
    free_buf(b);
    if (alloc_buf(b, w, h, DRM_FORMAT_XRGB8888)) { stats_ok = 0; return NULL; }
  }
  *stride = b->pitch[0];
  return b->map;
}

int kms_stats_show(int x, int y) {
  KmsBuf *b = &sbufs[sbuf_next];
  struct drm_mode_set_plane sp = {0};
  sp.plane_id = stats_plane; sp.crtc_id = crtc_id; sp.fb_id = b->fb_id;
  sp.crtc_x = x; sp.crtc_y = y; sp.crtc_w = b->w; sp.crtc_h = b->h;
  sp.src_w = (uint32_t)b->w << 16; sp.src_h = (uint32_t)b->h << 16;
  if (xioctl(DRM_IOCTL_MODE_SETPLANE, &sp)) {
    // Some cursor planes only take small sizes: try the spare overlay once.
    kms_logf("stats plane %u refused %dx%d: %s", stats_plane, b->w, b->h, strerror(errno));
    if (!stats_alt) { stats_ok = 0; return -1; }
    stats_plane = stats_alt; stats_alt = 0;
    sp.plane_id = stats_plane;
    if (xioctl(DRM_IOCTL_MODE_SETPLANE, &sp)) { kms_logf("spare plane refused too: %s", strerror(errno)); stats_ok = 0; return -1; }
  }
  sbuf_next ^= 1;
  stats_shown = 1;
  return 0;
}

void kms_stats_hide(void) {
  if (!stats_plane || !stats_shown) return;
  struct drm_mode_set_plane sp = {.plane_id = stats_plane, .crtc_id = crtc_id};
  xioctl(DRM_IOCTL_MODE_SETPLANE, &sp);
  stats_shown = 0;
}
