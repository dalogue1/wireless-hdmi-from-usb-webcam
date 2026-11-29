#include "rtp_jpeg.h"

#include <string.h>

namespace rtpjpeg {

static inline uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

const char *parseResultName(ParseResult r) {
  switch (r) {
    case PARSE_OK: return "ok";
    case PARSE_NOT_JPEG: return "not a JPEG";
    case PARSE_TRUNCATED: return "truncated";
    case PARSE_NOT_BASELINE: return "not baseline";
    case PARSE_BAD_SAMPLING: return "unsupported chroma sampling";
    case PARSE_RESTART_MARKERS: return "restart markers not supported";
    case PARSE_SIZE: return "unsupported size";
    case PARSE_NO_QTABLE: return "missing quantization table";
  }
  return "?";
}

ParseResult parse(const uint8_t *jpg, size_t len, JpegInfo &out) {
  out.dri = 0;
  if (len < 4 || jpg[0] != 0xFF || jpg[1] != 0xD8) return PARSE_NOT_JPEG;
  const uint8_t *tables[4] = {nullptr, nullptr, nullptr, nullptr};
  uint8_t compQ[3] = {0, 1, 1};
  bool haveSof = false;
  size_t i = 2;
  while (i + 4 <= len) {
    if (jpg[i] != 0xFF) return PARSE_TRUNCATED;
    uint8_t m = jpg[i + 1];
    if (m == 0xFF) { i++; continue; }  // fill byte
    if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { i += 2; continue; }
    if (m == 0xD9) return PARSE_TRUNCATED;  // EOI before SOS
    uint16_t seglen = be16(&jpg[i + 2]);
    if (seglen < 2 || i + 2 + seglen > len) return PARSE_TRUNCATED;
    const uint8_t *seg = &jpg[i + 4];
    size_t n = seglen - 2;
    switch (m) {
      case 0xDB: {  // DQT: one or more tables
        size_t k = 0;
        while (k < n) {
          uint8_t pq = seg[k] >> 4, tq = seg[k] & 0x0F;
          if (pq != 0) return PARSE_NOT_BASELINE;  // 16-bit tables
          if (k + 65 > n || tq > 3) return PARSE_TRUNCATED;
          tables[tq] = &seg[k + 1];
          k += 65;
        }
        break;
      }
      case 0xC0:    // SOF0 baseline
      case 0xC1: {  // SOF1 extended sequential, Huffman, 8-bit: decodes the same
        if (n < 6 + 3 * 3 || seg[0] != 8) return PARSE_NOT_BASELINE;
        out.height = be16(&seg[1]);
        out.width = be16(&seg[3]);
        if (seg[5] != 3) return PARSE_BAD_SAMPLING;
        uint8_t s0 = seg[6 + 1], s1 = seg[9 + 1], s2 = seg[12 + 1];
        if (s1 != 0x11 || s2 != 0x11) return PARSE_BAD_SAMPLING;
        if (s0 == 0x21) out.type = 0;
        else if (s0 == 0x22) out.type = 1;
        else return PARSE_BAD_SAMPLING;
        compQ[0] = seg[6 + 2] & 3;
        compQ[1] = seg[9 + 2] & 3;
        compQ[2] = seg[12 + 2] & 3;
        haveSof = true;
        break;
      }
      case 0xC2: case 0xC3: case 0xC5: case 0xC6: case 0xC7:
      case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
        return PARSE_NOT_BASELINE;
      case 0xDD:  // DRI: restart markers in the scan (some camera sensors use them)
        if (n >= 2) out.dri = be16(seg);
        break;
      case 0xDA: {  // SOS: scan data follows this segment
        if (!haveSof) return PARSE_NOT_BASELINE;
        if (out.width == 0 || out.height == 0 || out.width > 2040 || out.height > 2040 ||
            (out.width & 7) || (out.height & 7))
          return PARSE_SIZE;
        out.qtab[0] = tables[compQ[0]];
        out.qtab[1] = tables[compQ[1]];
        if (!out.qtab[0] || !out.qtab[1]) return PARSE_NO_QTABLE;
        size_t start = i + 2 + seglen;
        size_t end = len;
        // Trim the trailing EOI (and any padding after it). Some webcams
        // omit EOI or pad the buffer: search only the last 4 KB, and if no
        // EOI is found send everything after SOS.
        if (start >= len) return PARSE_TRUNCATED;
        size_t lim = len - start > 4096 ? len - 4096 : start;
        while (end >= lim + 2 && !(jpg[end - 2] == 0xFF && jpg[end - 1] == 0xD9)) end--;
        out.scan = &jpg[start];
        out.scanLen = (end >= lim + 2) ? end - 2 - start : len - start;
        return PARSE_OK;
      }
      default:
        break;  // APPn, COM, DHT (standard tables assumed), etc.
    }
    i += 2 + seglen;
  }
  return PARSE_TRUNCATED;
}

Sender::Sender(uint32_t ssrc, size_t maxPacket)
    : ssrc_(ssrc), seq_((uint16_t)(ssrc * 2654435761u >> 16)),
      maxPacket_(maxPacket > sizeof(buf_) ? sizeof(buf_) : maxPacket) {}

int Sender::sendFrame(const JpegInfo &info, uint32_t ts, SendFn send, void *ctx) {
  const size_t RTP_HDR = 12, JPEG_HDR = 8, RST_HDR = 4, QT_HDR = 4 + 128;
  size_t off = 0;
  int packets = 0;
  while (off < info.scanLen) {
    uint8_t *p = buf_;
    // RTP header
    p[0] = 0x80;  // V=2
    p[1] = 26;    // PT=26 (JPEG); marker set below
    p[2] = seq_ >> 8; p[3] = seq_ & 0xFF;
    p[4] = ts >> 24; p[5] = ts >> 16; p[6] = ts >> 8; p[7] = ts;
    p[8] = ssrc_ >> 24; p[9] = ssrc_ >> 16; p[10] = ssrc_ >> 8; p[11] = ssrc_;
    // JPEG main header
    uint8_t *j = p + RTP_HDR;
    j[0] = 0;  // type-specific
    j[1] = off >> 16; j[2] = off >> 8; j[3] = off;
    j[4] = info.type + (info.dri ? 64 : 0);  // types 64-127: restart marker header follows
    j[5] = 255;  // Q >= 128: quantization tables sent in-band
    j[6] = info.width / 8;
    j[7] = info.height / 8;
    size_t hdr = RTP_HDR + JPEG_HDR;
    if (info.dri) {  // RFC 2435 restart marker header: F = L = 1, count 0x3FFF (any split)
      uint8_t *r = p + hdr;
      r[0] = info.dri >> 8; r[1] = info.dri; r[2] = 0xFF; r[3] = 0xFF;
      hdr += RST_HDR;
    }
    if (off == 0) {
      uint8_t *q = p + hdr;
      q[0] = 0;    // MBZ
      q[1] = 0;    // precision: 8-bit tables
      q[2] = 0; q[3] = 128;
      memcpy(q + 4, info.qtab[0], 64);
      memcpy(q + 4 + 64, info.qtab[1], 64);
      hdr += QT_HDR;
    }
    size_t room = maxPacket_ - hdr;
    size_t chunk = info.scanLen - off < room ? info.scanLen - off : room;
    memcpy(p + hdr, info.scan + off, chunk);
    off += chunk;
    if (off >= info.scanLen) p[1] |= 0x80;  // marker: last packet of frame
    if (!send(p, hdr + chunk, ctx)) return -1;
    seq_++;
    packets++;
  }
  return packets;
}

}  // namespace rtpjpeg
