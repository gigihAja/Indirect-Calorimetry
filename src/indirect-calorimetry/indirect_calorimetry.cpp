#include "indirect_calorimetry.h"
#include <math.h>

// Persamaan Weir (non-protein)
// Energi (kcal/min) = 3.941 × VO₂ + 1.106 × VCO₂  [VO₂,VCO₂ dalam L/min]
static inline float weir_kcal_per_min(float VO2_L_min, float VCO2_L_min)
{
    return 3.941f * VO2_L_min + 1.106f * VCO2_L_min;
}

void IndirectCalorimetry::begin(float FiO2, float FiCO2)
{
    FiO2_ = FiO2;
    FiCO2_ = FiCO2;
    win_start_ = millis();
    minute_start_ = win_start_;
    flow_sum_mL_s_ = 0.0;
    flow_count_ = 0;
    seg_count_ = 0;
    sum_VE_L_min_ = sum_VO2_L_min_ = sum_VCO2_L_min_ = 0.0;
    minute_ready_ = false;
    last_result_ = {};
}

void IndirectCalorimetry::feedAirflow(float flow_mL_s)
{
    flow_sum_mL_s_ += flow_mL_s;
    flow_count_++;
}

void IndirectCalorimetry::setO2Percent(float o2_percent)
{
    if (!isnan(o2_percent))
        FeO2_ = o2_percent / 100.0f;
}

void IndirectCalorimetry::setCO2ppm(float co2_ppm)
{
    if (!isnan(co2_ppm))
        FeCO2_ = co2_ppm / 1e6f;
}

void IndirectCalorimetry::update(uint32_t now_ms)
{
    if (now_ms - win_start_ >= WINDOW_MS)
    {
        closeWindow20s(now_ms);
    }
}

void IndirectCalorimetry::closeWindow20s(uint32_t now_ms)
{
    // Rata-rata airflow (mL/s)
    float avg_flow_mL_s = (flow_count_ > 0)
                              ? (float)(flow_sum_mL_s_ / (double)flow_count_)
                              : 0.0f;

    // Snapshot gas ekspirasi (pakai nilai terakhir kalau belum ada)
    snap_O2_frac_ = isnan(FeO2_) ? 0.2093f : FeO2_;
    snap_CO2_frac_ = isnan(FeCO2_) ? 0.0004f : FeCO2_;

    // Konversi ke ventilasi (L/min)
    float VE_L_min = (avg_flow_mL_s * 0.001f) * 60.0f;

    // Hitung VO2 & VCO2 berdasarkan beda fraksi gas
    float VO2_L_min = VE_L_min * (FiO2_ - snap_O2_frac_);
    float VCO2_L_min = VE_L_min * (snap_CO2_frac_ - FiCO2_);

    if (VO2_L_min < 0)
        VO2_L_min = 0;
    if (VCO2_L_min < 0)
        VCO2_L_min = 0;

    // Akumulasi data untuk 1 menit
    if (seg_count_ == 0)
        minute_start_ = win_start_;

    sum_VE_L_min_ += VE_L_min;
    sum_VO2_L_min_ += VO2_L_min;
    sum_VCO2_L_min_ += VCO2_L_min;
    seg_count_++;

    // Reset akumulator 20 detik
    win_start_ = now_ms;
    flow_sum_mL_s_ = 0.0;
    flow_count_ = 0;

    // Tutup hasil per menit setelah 3 segmen (60 detik)
    finalizeMinuteIfReady();
}

void IndirectCalorimetry::finalizeMinuteIfReady()
{
    if (seg_count_ < 3)
        return;

    float VE = (float)(sum_VE_L_min_ / 3.0);
    float VO2 = (float)(sum_VO2_L_min_ / 3.0);
    float VCO2 = (float)(sum_VCO2_L_min_ / 3.0);
    float RQ = (VO2 > 1e-6f) ? (VCO2 / VO2) : NAN;
    float kcal = weir_kcal_per_min(VO2, VCO2);

    last_result_.t_start_ms = minute_start_;
    last_result_.VE_L_min = VE;
    last_result_.VO2_L_min = VO2;
    last_result_.VCO2_L_min = VCO2;
    last_result_.RQ = RQ;
    last_result_.kcal_per_min = kcal;

    minute_ready_ = true;

    // Reset untuk menit berikutnya
    seg_count_ = 0;
    sum_VE_L_min_ = sum_VO2_L_min_ = sum_VCO2_L_min_ = 0.0;
}

CalorimetryResult IndirectCalorimetry::popResult()
{
    minute_ready_ = false;
    return last_result_;
}
