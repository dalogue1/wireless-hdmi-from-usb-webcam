// H.264 hardware decoding through a V4L2 stateful mem2mem decoder
// (bcm2835-codec on Raspberry Pi Zero 2W / 3 / 4: /dev/video10).
#pragma once
#include <stddef.h>
#include <stdint.h>

// Decoded picture handed to the display callback (valid only during the call).
typedef struct {
  int w, h;               // visible size
  uint32_t fourcc;        // V4L2_PIX_FMT_YUV420 / YVU420 / NV12 / NV21
  const uint8_t *y, *u, *v;  // for NV12/NV21: u = interleaved chroma, v = NULL
  int ystride, cstride;
} YuvPic;

typedef void (*YuvCallback)(const YuvPic *pic);

int v4l2dec_open(char *errbuf, size_t errlen);  // 0 = ready
// Queue one access unit. Returns 0 on success, -1 if no input buffer
// became free within timeout_ms, -2 on a device error.
int v4l2dec_feed(const uint8_t *au, size_t len, int timeout_ms);
// Service the device: dequeue finished input buffers, handle resolution
// changes, deliver decoded pictures to cb. Waits up to timeout_ms.
int v4l2dec_service(YuvCallback cb, int timeout_ms);
const char *v4l2dec_name(void);
