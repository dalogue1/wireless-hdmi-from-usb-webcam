// Shared code for every wireless-hdmi-from-usb-webcam remote board.
// Include this first in a board sketch so the build picks up the library.
#pragma once
#include "adpcm.h"
#include "rtp_jpeg.h"
#include "rtp_h264.h"
#include "settings.h"
#include "fat12.h"
#include "drive.h"
#include "tempsense.h"

#define WEBCAMHDMI_COMMON_VERSION "1.0.0"
