// RTP payload format for JPEG (RFC 2435) -- sender side.
// Portable C++: no Arduino/ESP-IDF dependencies, so it also builds on a PC
// for testing. Reusable later for webcam MJPEG frames.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace rtpjpeg {

// Result of parsing one baseline JPEG frame.
struct JpegInfo {
  uint8_t type;           // RFC 2435 type: 0 = 4:2:2, 1 = 4:2:0
  uint16_t dri;           // restart interval in MCUs (0 = none); sent as type + 64
  uint16_t width, height; // pixels (must be multiples of 8, <= 2040)
  const uint8_t *qtab[2]; // luma / chroma quantization tables (64 bytes each, zig-zag)
  const uint8_t *scan;    // entropy-coded scan data (after SOS header)
  size_t scanLen;         // excluding the EOI marker
};

enum ParseResult {
  PARSE_OK = 0,
  PARSE_NOT_JPEG,
  PARSE_TRUNCATED,
  PARSE_NOT_BASELINE,   // progressive / arithmetic / 12-bit
  PARSE_BAD_SAMPLING,   // not 4:2:0 or 4:2:2 with 3 components
  PARSE_RESTART_MARKERS,// (no longer returned: restart markers are supported)
  PARSE_SIZE,           // dimensions not representable
  PARSE_NO_QTABLE,
};

ParseResult parse(const uint8_t *jpg, size_t len, JpegInfo &out);
const char *parseResultName(ParseResult r);

// Callback that transmits one complete RTP packet. Return false on failure.
typedef bool (*SendFn)(const uint8_t *pkt, size_t len, void *ctx);

class Sender {
 public:
  explicit Sender(uint32_t ssrc, size_t maxPacket = 1400);
  // Packetizes and sends one frame. timestamp90k is the RTP timestamp
  // (90 kHz clock). Returns packets sent, or -1 if a send failed.
  int sendFrame(const JpegInfo &info, uint32_t timestamp90k, SendFn send, void *ctx);
  uint16_t seq() const { return seq_; }

 private:
  uint32_t ssrc_;
  uint16_t seq_;
  size_t maxPacket_;
  uint8_t buf_[1500];
};

}  // namespace rtpjpeg
