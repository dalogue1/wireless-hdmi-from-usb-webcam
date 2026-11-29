#include "fat12.h"

#include <string.h>

namespace fat12 {

// Layout (sectors): 0 boot | 1-6 FAT1 | 7-12 FAT2 | 13-16 root dir (64 entries) | 17.. data
static const uint32_t FAT_SECTORS = 6, NFATS = 2, ROOT_ENTRIES = 64;
static const uint32_t FAT1 = 1;
static const uint32_t ROOT = FAT1 + NFATS * FAT_SECTORS;               // 13
static const uint32_t DATA = ROOT + ROOT_ENTRIES * 32 / SECTOR;       // 17
static const uint32_t CLUSTERS = SECTORS - DATA;                       // 1 sector per cluster

static inline void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static inline void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static inline uint16_t get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void setFat(uint8_t *fat, uint32_t n, uint16_t v) {
  uint32_t o = n + n / 2;
  if (n & 1) { fat[o] = (fat[o] & 0x0F) | (v << 4); fat[o + 1] = v >> 4; }
  else { fat[o] = v; fat[o + 1] = (fat[o + 1] & 0xF0) | ((v >> 8) & 0x0F); }
}
static uint16_t getFat(const uint8_t *fat, uint32_t n) {
  uint32_t o = n + n / 2;
  uint16_t v = fat[o] | fat[o + 1] << 8;
  return (n & 1) ? v >> 4 : v & 0x0FFF;
}

void build(uint8_t *img, const char *label, const File *files, int count) {
  memset(img, 0, BYTES);
  uint8_t *b = img;
  b[0] = 0xEB; b[1] = 0x3C; b[2] = 0x90;
  memcpy(b + 3, "MSWIN4.1", 8);
  put16(b + 11, SECTOR);
  b[13] = 1;                     // sectors per cluster
  put16(b + 14, 1);              // reserved sectors
  b[16] = NFATS;
  put16(b + 17, ROOT_ENTRIES);
  put16(b + 19, SECTORS);
  b[21] = 0xF8;                  // media: fixed disk
  put16(b + 22, FAT_SECTORS);
  put16(b + 24, 32);             // sectors per track
  put16(b + 26, 2);              // heads
  b[36] = 0x80;                  // drive number
  b[38] = 0x29;                  // extended boot signature
  put32(b + 39, 0x57584D31);     // volume serial
  memcpy(b + 43, label, 11);
  memcpy(b + 54, "FAT12   ", 8);
  b[510] = 0x55; b[511] = 0xAA;

  uint8_t *fat = img + FAT1 * SECTOR;
  setFat(fat, 0, 0xFF8);
  setFat(fat, 1, 0xFFF);

  uint8_t *dir = img + ROOT * SECTOR;
  memcpy(dir, label, 11);
  dir[11] = 0x08;                // volume label entry
  dir += 32;

  uint32_t next = 2;
  for (int f = 0; f < count; f++) {
    size_t len = files[f].len;
    uint32_t nclus = (len + SECTOR - 1) / SECTOR;
    if (next + nclus > CLUSTERS + 2) break;  // volume full
    memcpy(dir, files[f].name83, 11);
    dir[11] = 0x20;              // archive
    put16(dir + 26, nclus ? next : 0);
    put32(dir + 28, len);
    // a fixed date (2026-01-01 12:00) keeps the image deterministic
    put16(dir + 22, 12 << 11);
    put16(dir + 24, ((2026 - 1980) << 9) | (1 << 5) | 1);
    put16(dir + 14, 12 << 11);
    put16(dir + 16, ((2026 - 1980) << 9) | (1 << 5) | 1);
    put16(dir + 18, ((2026 - 1980) << 9) | (1 << 5) | 1);
    for (uint32_t c = 0; c < nclus; c++) {
      setFat(fat, next + c, c + 1 < nclus ? next + c + 1 : 0xFFF);
      size_t off = c * SECTOR, n = len - off < SECTOR ? len - off : SECTOR;
      memcpy(img + (DATA + next + c - 2) * SECTOR, files[f].data + off, n);
    }
    next += nclus;
    dir += 32;
  }
  memcpy(img + (FAT1 + FAT_SECTORS) * SECTOR, fat, FAT_SECTORS * SECTOR);  // FAT2 = FAT1
}

long readFile(const uint8_t *img, const char *name83, char *out, size_t cap) {
  // Use the volume's own geometry, in case the PC reformatted it.
  const uint8_t *b = img;
  uint32_t bps = get16(b + 11), spc = b[13], rsv = get16(b + 14), nf = b[16];
  uint32_t rootEnt = get16(b + 17), fatSz = get16(b + 22);
  uint32_t total = get16(b + 19) ? get16(b + 19) : get32(b + 32);
  if (bps != SECTOR || !spc || !nf || !fatSz || total > SECTORS || b[510] != 0x55) return -1;
  const uint8_t *fat = img + rsv * SECTOR;
  uint32_t root = rsv + nf * fatSz;
  uint32_t data = root + (rootEnt * 32 + SECTOR - 1) / SECTOR;
  const uint8_t *dir = img + root * SECTOR;
  for (uint32_t i = 0; i < rootEnt; i++, dir += 32) {
    if (dir[0] == 0) break;
    if (dir[0] == 0xE5 || (dir[11] & 0x0F) == 0x0F || (dir[11] & 0x18)) continue;  // deleted, LFN, label, dir
    if (memcmp(dir, name83, 11)) continue;
    uint32_t len = get32(dir + 28), clus = get16(dir + 26);
    size_t got = 0;
    uint32_t guard = 0;
    while (clus >= 2 && clus < 0xFF8 && got < len && got + 1 < cap && guard++ < SECTORS) {
      uint32_t sec = data + (clus - 2) * spc;
      if ((sec + spc) > total) break;
      size_t n = spc * SECTOR;
      if (n > len - got) n = len - got;
      if (n > cap - 1 - got) n = cap - 1 - got;
      memcpy(out + got, img + sec * SECTOR, n);
      got += n;
      clus = getFat(fat, clus);
    }
    out[got] = 0;
    return len;
  }
  return -1;
}

}  // namespace fat12
