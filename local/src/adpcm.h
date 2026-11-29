/* IMA ADPCM (4 bits per sample) encoder/decoder, header-only, C and C++.
 * Shared by the S31 remote (encode) and the Pi receiver (decode).
 *
 * Audio RTP payload (payload type 97, 90 kHz timestamps -- the same clock as
 * the video so the receiver can line them up):
 *   0     version (1)
 *   1     channels (1 or 2)
 *   2-3   sample rate, Hz (little endian)
 *   4-5   samples per channel in this packet (little endian)
 *   6..   per channel: int16 predictor (LE), uint8 step index, uint8 0
 *   then  ADPCM nibbles, low nibble first. Stereo: one byte per sample frame
 *         (left = low nibble, right = high nibble). Mono: two samples per byte.
 * Every packet carries its own starting state, so a lost packet costs only
 * its own 20 ms.
 *
 * Since remote 0.8.4 the first byte also selects the coding (same 6-byte
 * header; samples interleaved left/right when stereo):
 *   1 = IMA ADPCM, as above                     (audio_compression = high)
 *   2 = 16-bit PCM, little endian               (audio_compression = none)
 *   3 = 8-bit G.711 mu-law                      (audio_compression = low)
 * Packets of type 2 and 3 are kept under 1400 bytes, so they are shorter
 * than 20 ms at high rates. Receivers before 0.8.0 decode only type 1. */
#ifndef ADPCM_H
#define ADPCM_H
#include <stdint.h>

static const int16_t adpcm_steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767};
static const int8_t adpcm_index_adj[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

typedef struct { int16_t pred; uint8_t index; } adpcm_state;

static inline int adpcm_clamp16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }

static inline uint8_t adpcm_encode1(adpcm_state *s, int16_t sample) {
  int step = adpcm_steps[s->index];
  int diff = sample - s->pred;
  uint8_t code = 0;
  if (diff < 0) { code = 8; diff = -diff; }
  int vpdiff = step >> 3;
  if (diff >= step) { code |= 4; diff -= step; vpdiff += step; }
  step >>= 1;
  if (diff >= step) { code |= 2; diff -= step; vpdiff += step; }
  step >>= 1;
  if (diff >= step) { code |= 1; vpdiff += step; }
  s->pred = (int16_t)adpcm_clamp16((code & 8) ? s->pred - vpdiff : s->pred + vpdiff);
  int idx = s->index + adpcm_index_adj[code];
  s->index = (uint8_t)(idx < 0 ? 0 : idx > 88 ? 88 : idx);
  return code;
}

static inline int16_t adpcm_decode1(adpcm_state *s, uint8_t code) {
  int step = adpcm_steps[s->index];
  int vpdiff = step >> 3;
  if (code & 4) vpdiff += step;
  if (code & 2) vpdiff += step >> 1;
  if (code & 1) vpdiff += step >> 2;
  s->pred = (int16_t)adpcm_clamp16((code & 8) ? s->pred - vpdiff : s->pred + vpdiff);
  int idx = s->index + adpcm_index_adj[code & 15];
  s->index = (uint8_t)(idx < 0 ? 0 : idx > 88 ? 88 : idx);
  return s->pred;
}

/* Encodes n sample frames of interleaved 16-bit PCM into out (the payload
 * described above). st[] holds the running state per channel. Returns bytes. */
static inline int adpcm_packet_encode(uint8_t *out, const int16_t *pcm, int n, int ch, int rate, adpcm_state *st) {
  uint8_t *p = out;
  p[0] = 1; p[1] = (uint8_t)ch;
  p[2] = rate & 0xFF; p[3] = (rate >> 8) & 0xFF;
  p[4] = n & 0xFF; p[5] = (n >> 8) & 0xFF;
  p += 6;
  for (int c = 0; c < ch; c++) {
    p[0] = st[c].pred & 0xFF; p[1] = (st[c].pred >> 8) & 0xFF; p[2] = st[c].index; p[3] = 0;
    p += 4;
  }
  if (ch == 2) {
    for (int i = 0; i < n; i++)
      *p++ = (uint8_t)(adpcm_encode1(&st[0], pcm[2 * i]) | adpcm_encode1(&st[1], pcm[2 * i + 1]) << 4);
  } else {
    for (int i = 0; i < n; i += 2) {
      uint8_t lo = adpcm_encode1(&st[0], pcm[i]);
      uint8_t hi = i + 1 < n ? adpcm_encode1(&st[0], pcm[i + 1]) : 0;
      *p++ = (uint8_t)(lo | hi << 4);
    }
  }
  return (int)(p - out);
}

/* Decodes a payload into interleaved PCM (cap = max sample frames).
 * Returns sample frames per channel, or -1 if malformed. */
static inline int adpcm_packet_decode(const uint8_t *in, int len, int16_t *pcm, int cap, int *ch_out, int *rate_out) {
  if (len < 6 || in[0] != 1) return -1;
  int ch = in[1], rate = in[2] | in[3] << 8, n = in[4] | in[5] << 8;
  if (ch < 1 || ch > 2 || n > cap || rate < 8000 || rate > 48000) return -1;
  int need = 6 + 4 * ch + (ch == 2 ? n : (n + 1) / 2);
  if (len < need) return -1;
  adpcm_state st[2];
  const uint8_t *p = in + 6;
  for (int c = 0; c < ch; c++) {
    st[c].pred = (int16_t)(p[0] | p[1] << 8);
    st[c].index = p[2] > 88 ? 88 : p[2];
    p += 4;
  }
  if (ch == 2) {
    for (int i = 0; i < n; i++, p++) {
      pcm[2 * i] = adpcm_decode1(&st[0], *p & 15);
      pcm[2 * i + 1] = adpcm_decode1(&st[1], *p >> 4);
    }
  } else {
    for (int i = 0; i < n; i += 2, p++) {
      pcm[i] = adpcm_decode1(&st[0], *p & 15);
      if (i + 1 < n) pcm[i + 1] = adpcm_decode1(&st[0], *p >> 4);
    }
  }
  *ch_out = ch;
  *rate_out = rate;
  return n;
}

/* ---- uncompressed and mu-law packets (types 2 and 3) ---- */
#define AUDIO_CODEC_ADPCM 1
#define AUDIO_CODEC_PCM16 2
#define AUDIO_CODEC_ULAW 3

static inline uint8_t ulaw_encode1(int16_t pcm) {
  const int BIAS = 0x84, CLIP = 32635;
  int sign = (pcm >> 8) & 0x80;
  int v = sign ? -(int)pcm : pcm;
  if (v > CLIP) v = CLIP;
  v += BIAS;
  int exp = 7;
  for (int mask = 0x4000; (v & mask) == 0 && exp > 0; mask >>= 1) exp--;
  int mant = (v >> (exp + 3)) & 0x0F;
  return (uint8_t)~(sign | (exp << 4) | mant);
}
static inline int16_t ulaw_decode1(uint8_t u) {
  u = (uint8_t)~u;
  int sign = u & 0x80, exp = (u >> 4) & 7, mant = u & 0x0F;
  int v = ((mant << 3) + 0x84) << exp;
  v -= 0x84;
  return (int16_t)(sign ? -v : v);
}

/* Bytes per sample frame of the coded data (ADPCM: not fixed, returns 0). */
static inline int audio_frame_bytes(int codec, int ch) {
  return codec == AUDIO_CODEC_PCM16 ? 2 * ch : codec == AUDIO_CODEC_ULAW ? ch : 0;
}

/* Encodes n frames of interleaved PCM (ch = 1 or 2) as type 2 or 3.
 * Returns the payload length. */
static inline int audio_packet_encode_raw(uint8_t *out, int codec, const int16_t *pcm, int n, int ch, int rate) {
  uint8_t *p = out;
  p[0] = (uint8_t)codec; p[1] = (uint8_t)ch;
  p[2] = rate & 0xFF; p[3] = (rate >> 8) & 0xFF;
  p[4] = n & 0xFF; p[5] = (n >> 8) & 0xFF;
  p += 6;
  for (int i = 0; i < n * ch; i++) {
    if (codec == AUDIO_CODEC_PCM16) { p[0] = pcm[i] & 0xFF; p[1] = (pcm[i] >> 8) & 0xFF; p += 2; }
    else *p++ = ulaw_encode1(pcm[i]);
  }
  return (int)(p - out);
}

/* Decodes any audio payload type. Returns frames per channel (or -1) and
 * sets *ch_out, *rate_out and *codec_out. */
static inline int audio_packet_decode(const uint8_t *in, int len, int16_t *pcm, int cap, int *ch_out, int *rate_out,
                                      int *codec_out) {
  if (len < 6) return -1;
  if (in[0] == AUDIO_CODEC_ADPCM) {
    *codec_out = AUDIO_CODEC_ADPCM;
    return adpcm_packet_decode(in, len, pcm, cap, ch_out, rate_out);
  }
  int codec = in[0];
  if (codec != AUDIO_CODEC_PCM16 && codec != AUDIO_CODEC_ULAW) return -1;
  int ch = in[1], rate = in[2] | in[3] << 8, n = in[4] | in[5] << 8;
  if (ch < 1 || ch > 2 || n > cap || rate < 8000 || rate > 48000) return -1;
  if (len < 6 + n * audio_frame_bytes(codec, ch)) return -1;
  const uint8_t *p = in + 6;
  for (int i = 0; i < n * ch; i++) {
    if (codec == AUDIO_CODEC_PCM16) { pcm[i] = (int16_t)(p[0] | p[1] << 8); p += 2; }
    else pcm[i] = ulaw_decode1(*p++);
  }
  *ch_out = ch; *rate_out = rate; *codec_out = codec;
  return n;
}
#endif
