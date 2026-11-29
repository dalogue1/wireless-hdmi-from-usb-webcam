// RTP payload format for H.264 (RFC 6184), packetization-mode 1:
// single NAL unit packets and FU-A fragments. Portable C++ (also builds on
// a PC for testing).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace rtph264 {

typedef bool (*SendFn)(const uint8_t *pkt, size_t len, void *ctx);

class Sender {
 public:
  explicit Sender(uint32_t ssrc, uint8_t payloadType = 96, size_t maxPacket = 1400);
  // Sends one access unit (Annex-B byte stream: NAL units with 00 00 01 /
  // 00 00 00 01 start codes). Caches SPS/PPS and re-sends them in front of
  // an IDR frame that arrives without them. Returns packets sent, -1 on a
  // send failure, 0 if the buffer held no NAL units.
  int sendAccessUnit(const uint8_t *au, size_t len, uint32_t ts90k, SendFn send, void *ctx);
  bool lastWasKeyframe() const { return lastIdr_; }

 private:
  int sendNal(const uint8_t *nal, size_t len, bool last, uint32_t ts, SendFn send, void *ctx);
  void header(uint8_t *p, bool marker, uint32_t ts);
  uint32_t ssrc_;
  uint16_t seq_;
  uint8_t pt_;
  size_t maxPacket_;
  bool lastIdr_ = false;
  uint8_t sps_[256], pps_[128];
  size_t spsLen_ = 0, ppsLen_ = 0;
  uint8_t buf_[1500];
};

// Finds the next NAL unit after position *pos. Returns false at the end.
bool nextNal(const uint8_t *buf, size_t len, size_t *pos, const uint8_t **nal, size_t *nalLen);

}  // namespace rtph264
