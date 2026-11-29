// Chip temperature sensor (ESP32-S31 internal sensor).
// Can be left running (continuous) or used for one-off readings, so it can be
// kept switched off when it might add interference.
#pragma once

bool tempOpen();        // install + enable for continuous use; true if OK
float tempRead();       // degrees C, NAN if not open or the read failed
void tempClose();       // disable + uninstall
float tempReadOnce();   // open, read, close: for one-off readings
