#include "rtp_h264.h"

#include <string.h>

namespace rtph264 {

// Locates a start code (00 00 01) at or after i; returns its index or len.
static size_t findStart(const uint8_t *b, size_t len, size_t i) {
  for (; i + 2 < len; i++) {
    if (b[i + 2] > 1) { i += 2; continue; }  // fast skip
    if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1) return i;
  }
  return len;
}

bool nextNal(const uint8_t *buf, size_t len, size_t *pos, const uint8_t **nal, size_t *nalLen) {
  size_t s = findStart(buf, len, *pos);
  if (s >= len) return false;
  size_t begin = s + 3;
  size_t e = findStart(buf, len, begin);
  size_t end = e;
  // Trailing zero bytes belong to the next start code (00 00 00 01) or padding.
  while (end > begin && buf[end - 1] == 0) end--;
  *pos = e;
  if (end <= begin) return nextNal(buf, len, pos, nal, nalLen);  // empty NAL: skip
  *nal = buf + begin;
  *nalLen = end - begin;
  return true;
}

Sender::Sender(uint32_t ssrc, uint8_t pt, size_t maxPacket)
    : ssrc_(ssrc), seq_((uint16_t)(ssrc * 2246822519u >> 16)), pt_(pt),
      maxPacket_(maxPacket > sizeof(buf_) ? sizeof(buf_) : maxPacket) {}

void Sender::header(uint8_t *p, bool marker, uint32_t ts) {
  p[0] = 0x80;
  p[1] = (uint8_t)((marker ? 0x80 : 0) | (pt_ & 0x7F));
  p[2] = seq_ >> 8; p[3] = seq_ & 0xFF;
  p[4] = ts >> 24; p[5] = ts >> 16; p[6] = ts >> 8; p[7] = ts;
  p[8] = ssrc_ >> 24; p[9] = ssrc_ >> 16; p[10] = ssrc_ >> 8; p[11] = ssrc_;
}

int Sender::sendNal(const uint8_t *nal, size_t len, bool last, uint32_t ts, SendFn send, void *ctx) {
  const size_t room = maxPacket_ - 12;
  if (len <= room) {  // single NAL unit packet
    header(buf_, last, ts);
    memcpy(buf_ + 12, nal, len);
    if (!send(buf_, 12 + len, ctx)) return -1;
    seq_++;
    return 1;
  }
  // FU-A
  uint8_t nri = nal[0] & 0x60, type = nal[0] & 0x1F;
  const uint8_t *p = nal + 1;
  size_t left = len - 1;
  bool first = true;
  int n = 0;
  while (left) {
    size_t chunk = left < room - 2 ? left : room - 2;
    bool end = chunk == left;
    header(buf_, last && end, ts);
    buf_[12] = nri | 28;                                         // FU indicator
    buf_[13] = (first ? 0x80 : 0) | (end ? 0x40 : 0) | type;     // FU header
    memcpy(buf_ + 14, p, chunk);
    if (!send(buf_, 14 + chunk, ctx)) return -1;
    seq_++;
    n++;
    p += chunk;
    left -= chunk;
    first = false;
  }
  return n;
}

int Sender::sendAccessUnit(const uint8_t *au, size_t len, uint32_t ts, SendFn send, void *ctx) {
  // First pass: what does this AU contain?
  bool hasSps = false, hasPps = false, hasIdr = false;
  size_t pos = 0;
  const uint8_t *nal;
  size_t nl;
  int count = 0;
  while (nextNal(au, len, &pos, &nal, &nl)) {
    uint8_t t = nal[0] & 0x1F;
    if (t == 7) { hasSps = true; if (nl <= sizeof(sps_)) { memcpy(sps_, nal, nl); spsLen_ = nl; } }
    if (t == 8) { hasPps = true; if (nl <= sizeof(pps_)) { memcpy(pps_, nal, nl); ppsLen_ = nl; } }
    if (t == 5) hasIdr = true;
    count++;
  }
  lastIdr_ = hasIdr;
  if (!count) return 0;
  int sent = 0, r;
  if (hasIdr && !hasSps && spsLen_) { if ((r = sendNal(sps_, spsLen_, false, ts, send, ctx)) < 0) return -1; sent += r; }
  if (hasIdr && !hasPps && ppsLen_) { if ((r = sendNal(pps_, ppsLen_, false, ts, send, ctx)) < 0) return -1; sent += r; }
  pos = 0;
  int i = 0;
  while (nextNal(au, len, &pos, &nal, &nl)) {
    uint8_t t = nal[0] & 0x1F;
    i++;
    if (t == 9) { if (i == count) { /* lone AUD at end: still need a marker */ } else continue; }  // drop access unit delimiters
    if ((r = sendNal(nal, nl, i == count, ts, send, ctx)) < 0) return -1;
    sent += r;
  }
  return sent;
}

}  // namespace rtph264
