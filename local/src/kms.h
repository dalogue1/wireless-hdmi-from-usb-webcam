// Display through the kernel's KMS/DRM interface (vc4 on Raspberry Pi):
// a full-screen XRGB "canvas" on the primary plane for the status screens,
// the video on its own plane (YUV, scaled by the display hardware for free),
// and the stats box on a plane above the video.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct KmsBuf KmsBuf;

// Opens the display, sets the current (or preferred) mode and shows a black
// canvas. Returns 0 on success.
int kms_init(char *err, size_t errlen);
uint8_t *kms_canvas(int *w, int *h, int *stride);
const char *kms_info(void);              // one line for the log
int kms_video_ok(void);                  // a video plane was found
int kms_supports(uint32_t drm_fourcc);   // the video plane can show this format

// Video buffers (thread-safe). Returns NULL if none is free or memory ran out.
KmsBuf *kms_get_buf(int w, int h, uint32_t drm_fourcc);
void kms_buf_planes(KmsBuf *b, uint8_t *planes[3], int pitches[3]);
void kms_release_buf(KmsBuf *b);
// Shows b scaled into the screen rectangle; the previous buffer is released.
// Call with the display lock held. Returns 0 on success.
int kms_show_video(KmsBuf *b, int x, int y, int w, int h);
void kms_hide_video(void);
void kms_set_canvas_hide(int on);  // take the canvas off while video plays (default on)
long kms_underruns(void);
int kms_atomic(void);  // 1 while atomic flips are in use
void kms_flip_stats(double *avg_ms, int *busy);  // since the last call; avg -1 = none          // display underrun count, -1 if unknown
// JPEG is full-range YCbCr, H.264 from webcams limited-range. Lock held.
void kms_set_full_range(int full);

// Stats box: draw into the returned XRGB buffer, then show it. Call with the
// display lock held. Returns NULL if there is no plane for it.
uint8_t *kms_stats_begin(int w, int h, int *stride);
int kms_stats_show(int x, int y);
void kms_stats_hide(void);
