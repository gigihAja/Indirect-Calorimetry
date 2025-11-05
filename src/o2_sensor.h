#pragma once
#include <Arduino.h>

namespace Sensors
{
    bool O2_begin(uint8_t i2c_addr = 0x73);
    bool O2_read(float &o2_percent, uint8_t avg_samples = 20);
    void O2_calibrate(float ref_percent = 20.9f);
}
