#include <Arduino.h>
#include <math.h>
#include <Wire.h>
#include "ads_reader.h"
#include "calculate.h"
#include "scd30_sensor.h"
#include "o2_sensor.h"
#include "indirect_calorimetry.h"

IndirectCalorimetry ic;

// ===================== Geometry (SI) =====================
static constexpr float INLET_DIAMETER_M = 0.0370f;  // 3.7 cm
static constexpr float THROAT_DIAMETER_M = 0.0150f; // 1.5 cm
static constexpr float AIR_DENSITY = 1.225f;        // kg/m^3

// ===================== I2C / ADS =====================
static constexpr int SDA_PIN = 21;
static constexpr int SCL_PIN = 22;
ADSReader ads(0x48, GAIN_SIXTEEN, SDA_PIN, SCL_PIN); // A0-A1 diff

// ===================== Button (ZERO + RESET) =====================
static constexpr int CAL_BUTTON_PIN = 18; // active-LOW
static constexpr uint32_t DEBOUNCE_MS = 50;

// ===================== MPX10DP Scale =====================
static float SCALE_PA_PER_VOLT = 4000.0f; // Pa/V (placeholder)

// ===================== Filters & thresholds =====================
static constexpr float LPF_ALPHA = 0.2f;
static constexpr int MA_WINDOW = 5;
static constexpr float INACTIVITY_S = 1.0f;

// Fix zero-creep:
static constexpr float DP_DEADBAND_PA = 0.1f;
static constexpr float FLOW_IGNORE_ML_S = 20.0f;

// ===================== Calc object =====================
Calculate calc(INLET_DIAMETER_M, THROAT_DIAMETER_M, AIR_DENSITY);

// ===================== State =====================
float zeroVolt = 0.0f;
float totalVolume_L = 0.0f;
float last_Q_L_s = 0.0f;
uint32_t lastMs = 0;

float maBuf[MA_WINDOW];
int maIdx = 0;
bool maFull = false;

struct Sample
{
    float flow_mL_s;
    uint32_t ms;
};
static const size_t FLOW_BUF_MAX = 1024;
Sample breathBuf[FLOW_BUF_MAX];
size_t breathN = 0;
uint32_t lastActiveTick = 0;

float peak_mL_s_5s = 0.0f, sum_mL_s_5s = 0.0f;
int cnt_5s = 0;

// ====== Tambahan: pembacaan SCD30 & O2 ======
static uint32_t lastEnvPrintMs = 0;
static float lastCO2 = NAN, lastT = NAN, lastRH = NAN, lastO2 = NAN;

// ===================== Utils =====================
float applyMA(float x)
{
    maBuf[maIdx] = x;
    maIdx = (maIdx + 1) % MA_WINDOW;
    if (maIdx == 0)
        maFull = true;
    float s = 0;
    int n = maFull ? MA_WINDOW : maIdx;
    if (n <= 0)
        return x;
    for (int i = 0; i < n; ++i)
        s += maBuf[i];
    return s / n;
}

void clearSession()
{
    totalVolume_L = 0.0f;
    last_Q_L_s = 0.0f;
    breathN = 0;
    peak_mL_s_5s = 0.0f;
    sum_mL_s_5s = 0.0f;
    cnt_5s = 0;
    Serial.println(F("[RESET] total volume & buffers cleared"));
}

// Zero offset (avg) + RESET totals
void doZero()
{
    Serial.println(F("[ZERO] Mulai... pastikan dua port setara tekanan"));
    float sum = 0.0f;
    const int N = 1000;
    for (int i = 0; i < N; ++i)
    {
        sum += ads.readDiffVoltFiltered();
        delay(5);
    }
    zeroVolt = sum / N;
    Serial.print(F("[ZERO] zeroVolt="));
    Serial.print(zeroVolt, 6);
    Serial.println(F(" V"));
    clearSession();
}

// Span: set SCALE Pa/V using current Vdiff at known Pa
void applySpanFromPa(float known_Pa)
{
    float vdiff = ads.readDiffVoltFiltered() - zeroVolt;
    if (fabsf(vdiff) < 1e-6f)
    {
        Serial.println(F("[SPAN] Vdiff ~0 V. Naikkan ΔP lalu ulangi."));
        return;
    }
    SCALE_PA_PER_VOLT = known_Pa / vdiff;
    Serial.print(F("[SPAN] Set SCALE_PA_PER_VOLT = "));
    Serial.print(SCALE_PA_PER_VOLT, 2);
    Serial.println(F(" Pa/V"));
}

void printHelp()
{
    Serial.println();
    Serial.println(F("Commands:"));
    Serial.println(F("  ?        : help"));
    Serial.println(F("  Z        : ZERO + reset total volume"));
    Serial.println(F("  K <Pa>   : span set SCALE = Pa / Vdiff_now"));
    Serial.println(F("  R        : reset total volume only"));
    Serial.println(F("  P        : print parameters & constants"));
    Serial.println(F("  OCAL     : O2 calibrate to 20.9%"));
    Serial.println();
}

void printParams()
{
    Serial.println(F("==== PARAMETER ===="));
    Serial.print(F("Inlet Dia  (m): "));
    Serial.println(INLET_DIAMETER_M, 6);
    Serial.print(F("Throat Dia (m): "));
    Serial.println(THROAT_DIAMETER_M, 6);
    Serial.print(F("Air density  : "));
    Serial.println(AIR_DENSITY, 3);
    Serial.print(F("Scale Pa/V   : "));
    Serial.println(SCALE_PA_PER_VOLT, 2);
    Serial.print(F("K (mL/s)/sqrt(Pa): "));
    Serial.println(calc.k_mLs(), 3);
    Serial.println(F("==================="));
}

void integrateBreathIfIdle(uint32_t nowTick)
{
    float idle_s = (nowTick - lastActiveTick) * portTICK_PERIOD_MS / 1000.0f;
    if (breathN >= 2 && idle_s >= INACTIVITY_S)
    {
        double mL = 0.0;
        for (size_t i = 1; i < breathN; ++i)
        {
            double dt = (breathBuf[i].ms - breathBuf[i - 1].ms) / 1000.0;
            mL += 0.5 * (breathBuf[i - 1].flow_mL_s + breathBuf[i].flow_mL_s) * dt;
        }
        float L = mL / 1000.0f;
        totalVolume_L += L;

        float peakThis = 0.0f;
        for (size_t i = 0; i < breathN; ++i)
            if (breathBuf[i].flow_mL_s > peakThis)
                peakThis = breathBuf[i].flow_mL_s;

        Serial.print(F("[BREATH] Vol="));
        Serial.print(L, 3);
        Serial.print(F(" L, Peak="));
        Serial.print(peakThis, 0);
        Serial.println(F(" mL/s"));
        breathN = 0;
    }
}

void handleSerial()
{
    static String line;
    while (Serial.available())
    {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r')
        {
            if (line.length())
            {
                line.trim();
                if (line.equalsIgnoreCase("?"))
                    printHelp();
                else if (line.equalsIgnoreCase("Z"))
                    doZero();
                else if (line.equalsIgnoreCase("R"))
                {
                    clearSession();
                }
                else if (line.equalsIgnoreCase("P"))
                    printParams();
                else if (line.startsWith("K "))
                {
                    float pa = line.substring(2).toFloat();
                    if (pa > 0)
                        applySpanFromPa(pa);
                    else
                        Serial.println(F("[ERR] Format: K <Pa>, contoh: K 500"));
                }
                else if (line.equalsIgnoreCase("OCAL"))
                {
                    Sensors::O2_calibrate(20.9f);
                    Serial.println(F("[O2] Calibrate to 20.9% done."));
                }
                else
                {
                    Serial.println(F("[?] Tidak dikenal. Ketik '?' untuk help."));
                }
                line = "";
            }
        }
        else
            line += c;
    }
}

void setup()
{
    Serial.begin(115200);
    delay(100);
    pinMode(CAL_BUTTON_PIN, INPUT_PULLUP);

    Wire.begin(SDA_PIN, SCL_PIN);
    ads.setClock(100000);
    ads.setLPFAlpha(LPF_ALPHA);

    Serial.println();
    Serial.println(F("=== Indirect Calorimetry Reader ==="));
    Serial.println(F("HW: ESP32 + ADS1115 + MPX10DP + SCD30 + O2"));

    if (!ads.beginAuto())
    {
        Serial.println(F("[ERR] ADS1115 not found. Cek wiring & ADDR (0x48..0x4B)."));
        ads.i2cScan();
        while (1)
            delay(300);
    }

    if (!Sensors::SCD30_begin(2, true))
        Serial.println(F("[WARN] SCD30 tidak terdeteksi."));
    if (!Sensors::O2_begin(0x73))
        Serial.println(F("[WARN] O2 sensor tidak terdeteksi (addr 0x73)."));

    printParams();
    printHelp();

    doZero();
    lastMs = millis();
    last_Q_L_s = 0.0f;
    lastActiveTick = xTaskGetTickCount();
    Serial.println(F("Ready.\n"));

    ic.begin(0.2093f, 0.0004f); // udara ambien
}

// void setup()
// {
//     Serial.begin(115200);
//     delay(500);

//     Serial.println("\n=== I2C SCANNER for ESP32 ===");
//     Serial.print("SDA pin: ");
//     Serial.println(SDA_PIN);
//     Serial.print("SCL pin: ");
//     Serial.println(SCL_PIN);

//     Wire.begin(SDA_PIN, SCL_PIN);

//     // Optional: tambahkan clock I2C lebih pelan kalau kabel panjang
//     Wire.setClock(100000); // 100kHz
//     delay(500);

//     Serial.println("\nScanning for I2C devices...");
//     byte count = 0;

//     for (byte addr = 1; addr < 127; addr++)
//     {
//         Wire.beginTransmission(addr);
//         byte error = Wire.endTransmission();

//         if (error == 0)
//         {
//             Serial.printf("✅ Found device at 0x%02X\n", addr);
//             count++;
//         }
//         else if (error == 4)
//         {
//             Serial.printf("⚠️ Unknown error at 0x%02X\n", addr);
//         }
//     }

//     if (count == 0)
//     {
//         Serial.println("\n❌ No I2C devices found!");
//         Serial.println("➡️ Cek hal berikut:");
//         Serial.println("  1. Pastikan SDA/SCL benar (21/22).");
//         Serial.println("  2. Pastikan GND semua sensor tersambung ke GND ESP32.");
//         Serial.println("  3. Pastikan sensor diberi daya 3.3V/5V yang sesuai.");
//         Serial.println("  4. Kalau pakai step-up 2577, ukur output-nya 5.0V stabil.");
//     }
//     else
//     {
//         Serial.printf("\n🎯 Scan complete: %d device(s) detected.\n", count);
//     }
// }

void loop()
{
    handleSerial();

    // Button ZERO/RESET
    static bool lastBtn = HIGH;
    static uint32_t lastDeb = 0;
    bool b = digitalRead(CAL_BUTTON_PIN);
    uint32_t now = millis();
    if (b != lastBtn)
        lastDeb = now;
    if (now - lastDeb > DEBOUNCE_MS)
    {
        static bool armed = true;
        if (b == LOW && armed)
        {
            doZero();
            armed = false;
        }
        if (b == HIGH)
            armed = true;
    }
    lastBtn = b;

    // ΔP & airflow
    float vdiff = ads.readDiffVoltFiltered() - zeroVolt;
    float dP_Pa = vdiff * SCALE_PA_PER_VOLT;
    if (fabsf(dP_Pa) < DP_DEADBAND_PA)
        dP_Pa = 0.0f;
    if (dP_Pa < 0)
        dP_Pa = 0;

    float Q_mL_s = calc.airflow_mLs(dP_Pa, 0.0f);
    if (Q_mL_s < FLOW_IGNORE_ML_S)
        Q_mL_s = 0.0f;
    float Q_mL_s_view = applyMA(Q_mL_s);

    float dP_back_Pa = calc.pressure_from_Q_mLs(Q_mL_s);

    // Integrasi volume
    uint32_t nowMs = millis();
    float dt_s = (nowMs - lastMs) / 1000.0f;
    lastMs = nowMs;
    float Q_L_s = Q_mL_s / 1000.0f;
    totalVolume_L += 0.5f * (last_Q_L_s + Q_L_s) * dt_s;
    last_Q_L_s = Q_L_s;

    // Buffer nafas
    if (Q_mL_s > 0.0f && breathN < FLOW_BUF_MAX)
    {
        breathBuf[breathN++] = {Q_mL_s, nowMs};
        lastActiveTick = xTaskGetTickCount();
    }
    integrateBreathIfIdle(xTaskGetTickCount());

    // Statistik 5 detik
    peak_mL_s_5s = max(peak_mL_s_5s, Q_mL_s);
    sum_mL_s_5s += Q_mL_s;
    cnt_5s++;
    static uint32_t lastStat = 0;
    if (nowMs - lastStat >= 5000)
    {
        float avg5 = (cnt_5s > 0) ? (sum_mL_s_5s / cnt_5s) : 0.0f;
        Serial.print(F("[STAT 5s] Peak="));
        Serial.print(peak_mL_s_5s, 0);
        Serial.print(F(" mL/s, Avg="));
        Serial.print(avg5, 0);
        Serial.print(F(" mL/s, Total="));
        Serial.print(totalVolume_L, 3);
        Serial.println(F(" L"));
        peak_mL_s_5s = sum_mL_s_5s = 0;
        cnt_5s = 0;
        lastStat = nowMs;
    }

    // ======== Sensor gas ========
    float co2, t, rh;
    if (Sensors::SCD30_read(co2, t, rh))
    {
        lastCO2 = co2;
        lastT = t;
        lastRH = rh;
        ic.setCO2ppm(co2);
    }
    float o2pct;
    if (Sensors::O2_read(o2pct))
    {
        lastO2 = o2pct;
        ic.setO2Percent(o2pct);
    }

    // ======== Feed airflow ke IC ========
    ic.feedAirflow(Q_mL_s);
    ic.update(nowMs);

    // ======== Print rutin 100ms ========
    static uint32_t lastPrint = 0;
    if (nowMs - lastPrint >= 100)
    {
        lastPrint = nowMs;
        Serial.print(F("dP="));
        Serial.print(dP_Pa, 0);
        Serial.print(F("Pa "));
        Serial.print(F("Q="));
        Serial.print(Q_mL_s_view, 0);
        Serial.print(F("mL/s "));
        Serial.print(F("V="));
        Serial.print(totalVolume_L, 3);
        Serial.print(F("L"));
        Serial.print(F(" | CO2="));
        if (!isnan(lastCO2))
            Serial.print(lastCO2, 0);
        else
            Serial.print('-');
        Serial.print(F("ppm O2="));
        if (!isnan(lastO2))
            Serial.print(lastO2, 2);
        else
            Serial.print('-');
        Serial.println(F("%"));
    }

    // ======== Hasil IC tiap 1 menit ========
    if (ic.minuteReady())
    {
        CalorimetryResult r = ic.popResult();
        Serial.println(F("\n[=== INDIRECT CALORIMETRY RESULT ===]"));
        Serial.print(F("Start (ms): "));
        Serial.println(r.t_start_ms);
        Serial.print(F("VE (L/min): "));
        Serial.println(r.VE_L_min, 2);
        Serial.print(F("VO2 (L/min): "));
        Serial.println(r.VO2_L_min, 3);
        Serial.print(F("VCO2 (L/min): "));
        Serial.println(r.VCO2_L_min, 3);
        Serial.print(F("RQ: "));
        Serial.println(r.RQ, 2);
        Serial.print(F("Energy (kcal/min): "));
        Serial.println(r.kcal_per_min, 3);
        Serial.println(F("=====================================\n"));
    }

    delay(10); // ~100 Hz
}
