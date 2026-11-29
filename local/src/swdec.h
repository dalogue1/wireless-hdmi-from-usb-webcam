// H.264 software decoding with FFmpeg's libavcodec, for boards without a
// hardware H.264 decoder (Raspberry Pi 5 family). Delivers pictures through
// the same YuvPic callback as the V4L2 hardware decoder.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "v4l2dec.h"

int swdec_open(int threads, char *err, size_t errlen);  // 0 = ready
// Decode one access unit; each finished picture is passed to cb.
// Returns 0 on success, -1 if the decoder reported an error (ask for a keyframe).
int swdec_feed(const uint8_t *au, size_t len, YuvCallback cb);
const char *swdec_version(void);  // e.g. "Lavc61.19.101"
