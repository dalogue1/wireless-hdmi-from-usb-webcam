// H.264 software decoder (libavcodec). See swdec.h.
#include "swdec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/videodev2.h>
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
#include <libavcodec/version.h>

const char *swdec_version(void) { return LIBAVCODEC_IDENT; }

static AVCodecContext *ctx;
static AVPacket *pkt;
static AVFrame *frm;
static uint8_t *buf;
static size_t bufcap;

int swdec_open(int threads, char *err, size_t errlen) {
  av_log_set_level(AV_LOG_FATAL);  // corrupt-frame chatter after packet loss is expected
  const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_H264);
  if (!c) { snprintf(err, errlen, "libavcodec has no H.264 decoder"); return -1; }
  ctx = avcodec_alloc_context3(c);
  pkt = av_packet_alloc();
  frm = av_frame_alloc();
  if (!ctx || !pkt || !frm) { snprintf(err, errlen, "out of memory"); return -1; }
  // Frame threading: each extra thread adds one frame (~33 ms) of delay.
  ctx->thread_count = threads > 0 ? threads : 2;
  ctx->thread_type = FF_THREAD_FRAME;
  if (avcodec_open2(ctx, c, NULL) < 0) { snprintf(err, errlen, "avcodec_open2 failed"); return -1; }
  return 0;
}

static int deliver(YuvCallback cb) {
  for (;;) {
    int r = avcodec_receive_frame(ctx, frm);
    if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return 0;
    if (r < 0) return -1;
    if (frm->format == AV_PIX_FMT_YUV420P || frm->format == AV_PIX_FMT_YUVJ420P) {
      YuvPic p = {frm->width, frm->height, V4L2_PIX_FMT_YUV420, frm->data[0], frm->data[1], frm->data[2],
                  frm->linesize[0], frm->linesize[1]};
      cb(&p);
    } else {
      static int warned;
      if (!warned++) fprintf(stderr, "H.264 (software): unsupported picture format %d\n", frm->format);
    }
    av_frame_unref(frm);
  }
}

int swdec_feed(const uint8_t *au, size_t len, YuvCallback cb) {
  // libavcodec needs zeroed padding after the data.
  if (len + AV_INPUT_BUFFER_PADDING_SIZE > bufcap) {
    bufcap = (len + AV_INPUT_BUFFER_PADDING_SIZE) * 2;
    buf = realloc(buf, bufcap);
    if (!buf) { bufcap = 0; return -1; }
  }
  memcpy(buf, au, len);
  memset(buf + len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
  pkt->data = buf;
  pkt->size = (int)len;
  int r = avcodec_send_packet(ctx, pkt);
  int d = deliver(cb);
  return (r < 0 && r != AVERROR(EAGAIN)) || d < 0 ? -1 : 0;
}
