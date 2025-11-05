#include "scd30_sensor.h"

static Adafruit_SCD30 g_scd30;

namespace Sensors
{

    bool SCD30_begin(uint16_t interval_sec, bool enable_auto_cal)
    {
        // scd30.begin() akan pakai Wire default (I2C sudah diinit oleh kode lain)
        if (!g_scd30.begin())
            return false;
        g_scd30.setMeasurementInterval(interval_sec);
        g_scd30.selfCalibrationEnabled(enable_auto_cal);
        return true;
    }

    bool SCD30_read(float &co2_ppm, float &temp_c, float &rh_pct)
    {
        if (!g_scd30.dataReady())
            return false;
        if (!g_scd30.read())
            return false;
        co2_ppm = g_scd30.CO2;
        temp_c = g_scd30.temperature;
        rh_pct = g_scd30.relative_humidity;
        return true;
    }

} // namespace Sensors
