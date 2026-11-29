// Tiny FAT12 RAM disk: builds a 1 MB volume holding a few text files, and
// reads a file back out after the PC has edited the volume.
// Portable C++ (also builds on a PC for testing).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace fat12 {

static const uint32_t SECTOR = 512;
static const uint32_t SECTORS = 2048;  // 1 MB
static const uint32_t BYTES = SECTOR * SECTORS;

struct File { const char *name83; const char *data; size_t len; };  // name83: "CONFIG  TXT"

// Formats img (BYTES long) and writes the files into the root directory.
void build(uint8_t *img, const char *label11, const File *files, int count);

// Finds a file by 8.3 name ("CONFIG  TXT") and copies up to cap-1 bytes into
// out (NUL-terminated). Returns the file length, or -1 if it isn't there.
long readFile(const uint8_t *img, const char *name83, char *out, size_t cap);

}  // namespace fat12
