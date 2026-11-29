// H.264 hardware decoding through a V4L2 stateful mem2mem decoder.
// Handles both the single-planar and multi-planar V4L2 APIs.

#define _GNU_SOURCE
#include "v4l2dec.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define NOUT 6
#define MAXCAP 16

static int fd = -1, mp;
static enum v4l2_buf_type otype, ctype;
static char devname[64] = "";

typedef struct { void *p[VIDEO_MAX_PLANES]; size_t len[VIDEO_MAX_PLANES]; int nplanes; } MBuf;
static MBuf obufs[NOUT], cbufs[MAXCAP];
static int ofree[NOUT];
static int ncap, cap_on, out_on;
static int cw, ch, cbpl, cheight;  // capture: visible w/h, bytes per line, allocated height
static uint32_t cfourcc;
static int vis_w, vis_h;

static int xioctl(int f, unsigned long req, void *arg) {
  int r;
  do r = ioctl(f, req, arg); while (r < 0 && errno == EINTR);
  return r;
}

const char *v4l2dec_name(void) { return devname; }

static int supports_h264(int f, enum v4l2_buf_type t) {
  struct v4l2_fmtdesc d;
  for (int i = 0;; i++) {
    memset(&d, 0, sizeof d);
    d.index = i;
    d.type = t;
    if (xioctl(f, VIDIOC_ENUM_FMT, &d) < 0) return 0;
    if (d.pixelformat == V4L2_PIX_FMT_H264) return 1;
  }
}

static void unmap_bufs(MBuf *b, int n) {
  for (int i = 0; i < n; i++)
    for (int j = 0; j < b[i].nplanes; j++)
      if (b[i].p[j] && b[i].p[j] != MAP_FAILED) munmap(b[i].p[j], b[i].len[j]);
  memset(b, 0, sizeof(MBuf) * n);
}

static int map_bufs(enum v4l2_buf_type t, MBuf *b, int n) {
  for (int i = 0; i < n; i++) {
    struct v4l2_buffer vb;
    struct v4l2_plane pl[VIDEO_MAX_PLANES];
    memset(&vb, 0, sizeof vb);
    memset(pl, 0, sizeof pl);
    vb.type = t;
    vb.memory = V4L2_MEMORY_MMAP;
    vb.index = i;
    if (mp) { vb.m.planes = pl; vb.length = VIDEO_MAX_PLANES; }
    if (xioctl(fd, VIDIOC_QUERYBUF, &vb) < 0) return -1;
    if (mp) {
      b[i].nplanes = vb.length;
      for (unsigned j = 0; j < vb.length; j++) {
        b[i].len[j] = pl[j].length;
        b[i].p[j] = mmap(NULL, pl[j].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[j].m.mem_offset);
        if (b[i].p[j] == MAP_FAILED) return -1;
      }
    } else {
      b[i].nplanes = 1;
      b[i].len[0] = vb.length;
      b[i].p[0] = mmap(NULL, vb.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, vb.m.offset);
      if (b[i].p[0] == MAP_FAILED) return -1;
    }
  }
  return 0;
}

static int qbuf(enum v4l2_buf_type t, int i, size_t bytes) {
  struct v4l2_buffer vb;
  struct v4l2_plane pl[VIDEO_MAX_PLANES];
  memset(&vb, 0, sizeof vb);
  memset(pl, 0, sizeof pl);
  vb.type = t;
  vb.memory = V4L2_MEMORY_MMAP;
  vb.index = i;
  if (mp) {
    vb.m.planes = pl;
    vb.length = (t == otype) ? 1 : cbufs[i].nplanes;
    if (t == otype) pl[0].bytesused = bytes;
  } else if (t == otype) {
    vb.bytesused = bytes;
  }
  return xioctl(fd, VIDIOC_QBUF, &vb);
}

// Returns buffer index, or -1 if none ready.
static int dqbuf(enum v4l2_buf_type t, size_t *bytes, int *flags) {
  struct v4l2_buffer vb;
  struct v4l2_plane pl[VIDEO_MAX_PLANES];
  memset(&vb, 0, sizeof vb);
  memset(pl, 0, sizeof pl);
  vb.type = t;
  vb.memory = V4L2_MEMORY_MMAP;
  if (mp) { vb.m.planes = pl; vb.length = VIDEO_MAX_PLANES; }
  if (xioctl(fd, VIDIOC_DQBUF, &vb) < 0) return -1;
  if (bytes) *bytes = mp ? pl[0].bytesused : vb.bytesused;
  if (flags) *flags = vb.flags;
  return vb.index;
}

int v4l2dec_open(char *err, size_t errlen) {
  char path[32];
  for (int i = 0; i < 64 && fd < 0; i++) {
    snprintf(path, sizeof path, "/dev/video%d", i);
    int f = open(path, O_RDWR | O_NONBLOCK);
    if (f < 0) continue;
    struct v4l2_capability cap;
    memset(&cap, 0, sizeof cap);
    if (xioctl(f, VIDIOC_QUERYCAP, &cap) == 0) {
      uint32_t c = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
      if ((c & V4L2_CAP_VIDEO_M2M_MPLANE) && supports_h264(f, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE)) {
        mp = 1; fd = f;
      } else if ((c & V4L2_CAP_VIDEO_M2M) && supports_h264(f, V4L2_BUF_TYPE_VIDEO_OUTPUT)) {
        mp = 0; fd = f;
      }
      if (fd == f) snprintf(devname, sizeof devname, "%s (%s)", path, (char *)cap.card);
    }
    if (fd != f) close(f);
  }
  if (fd < 0) { snprintf(err, errlen, "no V4L2 H.264 decoder found"); return -1; }
  otype = mp ? V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE : V4L2_BUF_TYPE_VIDEO_OUTPUT;
  ctype = mp ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_CAPTURE;

  struct v4l2_format f;
  memset(&f, 0, sizeof f);
  f.type = otype;
  if (mp) {
    f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264;
    f.fmt.pix_mp.width = 1920;
    f.fmt.pix_mp.height = 1088;
    f.fmt.pix_mp.num_planes = 1;
    f.fmt.pix_mp.plane_fmt[0].sizeimage = 1024 * 1024;
  } else {
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_H264;
    f.fmt.pix.width = 1920;
    f.fmt.pix.height = 1088;
    f.fmt.pix.sizeimage = 1024 * 1024;
  }
  if (xioctl(fd, VIDIOC_S_FMT, &f) < 0) { snprintf(err, errlen, "%s: S_FMT H.264 failed: %s", devname, strerror(errno)); return -1; }

  struct v4l2_requestbuffers rb;
  memset(&rb, 0, sizeof rb);
  rb.count = NOUT;
  rb.type = otype;
  rb.memory = V4L2_MEMORY_MMAP;
  if (xioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) { snprintf(err, errlen, "%s: REQBUFS output failed", devname); return -1; }
  if (map_bufs(otype, obufs, rb.count)) { snprintf(err, errlen, "%s: mmap output failed", devname); return -1; }
  for (unsigned i = 0; i < NOUT; i++) ofree[i] = i < rb.count;

  struct v4l2_event_subscription sub;
  memset(&sub, 0, sizeof sub);
  sub.type = V4L2_EVENT_SOURCE_CHANGE;
  xioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
  memset(&sub, 0, sizeof sub);
  sub.type = V4L2_EVENT_EOS;
  xioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub);

  int t = otype;
  if (xioctl(fd, VIDIOC_STREAMON, &t) < 0) { snprintf(err, errlen, "%s: STREAMON output failed", devname); return -1; }
  out_on = 1;
  return 0;
}

static void reclaim_outputs(void) {
  int i;
  while ((i = dqbuf(otype, NULL, NULL)) >= 0)
    if (i < NOUT) ofree[i] = 1;
}

int v4l2dec_feed(const uint8_t *au, size_t len, int timeout_ms) {
  for (int waited = 0;; waited += 2) {
    reclaim_outputs();
    for (int i = 0; i < NOUT; i++) {
      if (!ofree[i]) continue;
      if (len > obufs[i].len[0]) return -2;  // too big for the buffer
      memcpy(obufs[i].p[0], au, len);
      if (qbuf(otype, i, len) < 0) return -2;
      ofree[i] = 0;
      return 0;
    }
    if (waited >= timeout_ms) return -1;
    struct pollfd p = {fd, POLLOUT, 0};
    poll(&p, 1, 2);
  }
}

static int setup_capture(void) {
  // Tear down the old capture queue (resolution change).
  if (cap_on) {
    int t = ctype;
    xioctl(fd, VIDIOC_STREAMOFF, &t);
    cap_on = 0;
  }
  if (ncap) {
    unmap_bufs(cbufs, ncap);
    struct v4l2_requestbuffers rb = {0};
    rb.type = ctype;
    rb.memory = V4L2_MEMORY_MMAP;
    rb.count = 0;
    xioctl(fd, VIDIOC_REQBUFS, &rb);
    ncap = 0;
  }
  struct v4l2_format f;
  memset(&f, 0, sizeof f);
  f.type = ctype;
  if (xioctl(fd, VIDIOC_G_FMT, &f) < 0) return -1;
  uint32_t pf = mp ? f.fmt.pix_mp.pixelformat : f.fmt.pix.pixelformat;
  if (pf != V4L2_PIX_FMT_YUV420 && pf != V4L2_PIX_FMT_NV12 && pf != V4L2_PIX_FMT_YVU420 && pf != V4L2_PIX_FMT_NV21) {
    if (mp) f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_YUV420; else f.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420;
    if (xioctl(fd, VIDIOC_S_FMT, &f) < 0) return -1;
  }
  if (mp) {
    cfourcc = f.fmt.pix_mp.pixelformat;
    cw = f.fmt.pix_mp.width; cheight = f.fmt.pix_mp.height;
    cbpl = f.fmt.pix_mp.plane_fmt[0].bytesperline;
  } else {
    cfourcc = f.fmt.pix.pixelformat;
    cw = f.fmt.pix.width; cheight = f.fmt.pix.height;
    cbpl = f.fmt.pix.bytesperline;
  }
  ch = cheight;
  vis_w = cw; vis_h = ch;
  struct v4l2_selection sel;
  memset(&sel, 0, sizeof sel);
  sel.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;  // selection API uses the non-MPLANE type
  sel.target = V4L2_SEL_TGT_COMPOSE;
  if (xioctl(fd, VIDIOC_G_SELECTION, &sel) == 0 && sel.r.width && sel.r.height) {
    vis_w = sel.r.width; vis_h = sel.r.height;
  } else {
    struct v4l2_crop crop;
    memset(&crop, 0, sizeof crop);
    crop.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd, VIDIOC_G_CROP, &crop) == 0 && crop.c.width) { vis_w = crop.c.width; vis_h = crop.c.height; }
  }
  if (vis_w > cw) vis_w = cw;
  if (vis_h > ch) vis_h = ch;

  int want = 6;
  struct v4l2_control ctl = {V4L2_CID_MIN_BUFFERS_FOR_CAPTURE, 0};
  if (xioctl(fd, VIDIOC_G_CTRL, &ctl) == 0 && ctl.value + 3 > want) want = ctl.value + 3;
  if (want > MAXCAP) want = MAXCAP;
  struct v4l2_requestbuffers rb;
  memset(&rb, 0, sizeof rb);
  rb.count = want;
  rb.type = ctype;
  rb.memory = V4L2_MEMORY_MMAP;
  if (xioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count == 0) return -1;
  ncap = rb.count > MAXCAP ? MAXCAP : rb.count;
  if (map_bufs(ctype, cbufs, ncap)) return -1;
  for (int i = 0; i < ncap; i++)
    if (qbuf(ctype, i, 0) < 0) return -1;
  int t = ctype;
  if (xioctl(fd, VIDIOC_STREAMON, &t) < 0) return -1;
  cap_on = 1;
  fprintf(stderr, "h264: decoding %dx%d (buffer %dx%d, %d bytes/line, %.4s, %d buffers)\n",
          vis_w, vis_h, cw, cheight, cbpl, (char *)&cfourcc, ncap);
  return 0;
}

int v4l2dec_service(YuvCallback cb, int timeout_ms) {
  struct pollfd p = {fd, POLLIN | POLLPRI, 0};
  if (poll(&p, 1, timeout_ms) < 0) return 0;
  if (p.revents & POLLPRI) {
    struct v4l2_event ev;
    while (xioctl(fd, VIDIOC_DQEVENT, &ev) == 0) {
      if (ev.type == V4L2_EVENT_SOURCE_CHANGE)
        if (setup_capture() < 0) { fprintf(stderr, "h264: capture setup failed: %s\n", strerror(errno)); return -2; }
    }
  }
  reclaim_outputs();
  int got = 0;
  if (cap_on) {
    size_t bytes;
    int flags, i;
    while ((i = dqbuf(ctype, &bytes, &flags)) >= 0) {
      if (i < ncap && bytes > 0 && !(flags & V4L2_BUF_FLAG_ERROR)) {
        YuvPic pic;
        memset(&pic, 0, sizeof pic);
        pic.w = vis_w; pic.h = vis_h; pic.fourcc = cfourcc;
        pic.ystride = cbpl;
        const uint8_t *base = cbufs[i].p[0];
        pic.y = base;
        int planes = cbufs[i].nplanes;
        if (cfourcc == V4L2_PIX_FMT_NV12 || cfourcc == V4L2_PIX_FMT_NV21) {
          pic.cstride = cbpl;
          pic.u = planes > 1 ? cbufs[i].p[1] : base + (size_t)cbpl * cheight;
        } else {
          pic.cstride = cbpl / 2;
          if (planes > 2) { pic.u = cbufs[i].p[1]; pic.v = cbufs[i].p[2]; }
          else {
            pic.u = base + (size_t)cbpl * cheight;
            pic.v = pic.u + (size_t)(cbpl / 2) * (cheight / 2);
          }
          if (cfourcc == V4L2_PIX_FMT_YVU420) { const uint8_t *t = pic.u; pic.u = pic.v; pic.v = t; }
        }
        cb(&pic);
        got++;
      }
      qbuf(ctype, i, 0);
    }
  }
  return got;
}
