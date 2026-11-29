// Settings drive: the S31's high-speed USB port appears on a PC as a small
// drive holding CONFIG.TXT (editable) and INFO.TXT (read-only report).
#pragma once
#include <stdint.h>

typedef void (*DriveSaveFn)(const char *configText);
typedef void (*DriveLedFn)(uint32_t rgb);

// Runs drive mode; never returns (restarts the S31 when the drive is ejected
// or BOOT is clicked). save() is called with the new CONFIG.TXT text.
void driveRun(const char *configText, const char *infoText, DriveSaveFn save, int bootPin, DriveLedFn led);
