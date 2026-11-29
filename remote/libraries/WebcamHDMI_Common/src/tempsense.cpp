#include "tempsense.h"

#include <math.h>
#include <driver/temperature_sensor.h>

static temperature_sensor_handle_t gTs = nullptr;

bool tempOpen() {
  if (gTs) return true;
  // Widest useful range first (outdoor case: cold mornings to hot afternoons).
  static const int ranges[][2] = {{-10, 80}, {20, 100}, {10, 50}};
  for (auto &r : ranges) {
    temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(r[0], r[1]);
    if (temperature_sensor_install(&cfg, &gTs) == ESP_OK) {
      if (temperature_sensor_enable(gTs) == ESP_OK) return true;
      temperature_sensor_uninstall(gTs);
    }
    gTs = nullptr;
  }
  return false;
}

float tempRead() {
  float c = NAN;
  if (!gTs || temperature_sensor_get_celsius(gTs, &c) != ESP_OK) return NAN;
  return c;
}

void tempClose() {
  if (!gTs) return;
  temperature_sensor_disable(gTs);
  temperature_sensor_uninstall(gTs);
  gTs = nullptr;
}

float tempReadOnce() {
  bool wasOpen = gTs != nullptr;
  if (!tempOpen()) return NAN;
  float c = tempRead();
  if (!wasOpen) tempClose();
  return c;
}
