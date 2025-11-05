#pragma once
#include <Adafruit_SCD30.h>

namespace Sensors
{
    bool SCD30_begin(uint16_t interval_sec = 2, bool enable_auto_cal = true);
    bool SCD30_read(float &co2_ppm, float &temp_c, float &rh_pct); // return true if new data
}
