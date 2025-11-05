#include "o2_sensor.h"
#include <Wire.h>
#include "DFRobot_OxygenSensor.h"

static DFRobot_OxygenSensor g_o2;

namespace Sensors
{

    bool O2_begin(uint8_t i2c_addr)
    {
        return g_o2.begin(i2c_addr);
    }

    bool O2_read(float &o2_percent, uint8_t avg_samples)
    {
        o2_percent = g_o2.getOxygenData(avg_samples);
        return true;
    }

    void O2_calibrate(float ref_percent)
    {
        g_o2.calibrate(ref_percent);
    }

} // namespace Sensors
