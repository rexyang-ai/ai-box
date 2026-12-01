#ifndef _FENGCHENG_POWER_MANAGER_H
#define _FENGCHENG_POWER_MANAGER_H

#include <driver/gpio.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>

#include <cstdlib>

// 原厂固件（v1.6.6）里的 PowerManager 只有断言串可见（三参构造 + 被 strip 的符号），
// 电池分压脚是开机用 ADC1 逐个候选脚扫出来的：GPIO10 读到 ~2314（≈1.75V），
// 其余 GPIO3/6/7/8/9 都是 ~120mV 的浮空噪声。
// 百分比标定沿用原厂立即数 2048..2330（12bit、12dB）。
class FengchengPowerManager {
public:
    explicit FengchengPowerManager(gpio_num_t adc_pin) : adc_pin_(adc_pin) { InitializeAdc(); }

    ~FengchengPowerManager() {
        if (adc_handle_ != nullptr) {
            adc_oneshot_del_unit(adc_handle_);
            adc_handle_ = nullptr;
        }
    }

    int GetBatteryLevel() {
        int raw = 0;
        if (!ReadAverage(&raw)) {
            return last_level_ >= 0 ? last_level_ : 0;
        }
        // 单次采样会有±5 的抖动（实测 2313..2322），先滑动平均再换算，
        // 否则屏幕上的百分比会在 93%/97% 之间来回跳。
        if (smoothed_raw_ < 0) {
            smoothed_raw_ = raw;
        } else {
            smoothed_raw_ = (smoothed_raw_ * 3 + raw) / 4;
        }
        int level = LevelFromRaw(smoothed_raw_);
        // 1% 的迟滞，避开临界点上反复刷新
        if (last_level_ >= 0 && abs(level - last_level_) <= 1) {
            level = last_level_;
        }
        last_level_ = level;
        return level;
    }

    // 原始 ADC 平均值，用于串口校准（电量百分比只由它换算）。
    bool ReadAverage(int* out) {
        if (adc_handle_ == nullptr || out == nullptr) {
            return false;
        }
        int sum = 0;
        int valid = 0;
        for (int i = 0; i < kSamples; i++) {
            int raw = 0;
            if (adc_oneshot_read(adc_handle_, adc_channel_, &raw) == ESP_OK) {
                sum += raw;
                valid++;
            }
        }
        if (valid == 0) {
            return false;
        }
        *out = sum / valid;
        return true;
    }

private:
    static constexpr int kSamples = 8;
    static constexpr int kLevelMin = 2048;
    static constexpr int kLevelMax = 2330;

    static int LevelFromRaw(int raw) {
        if (raw <= kLevelMin) {
            return 0;
        }
        if (raw >= kLevelMax) {
            return 100;
        }
        return (raw - kLevelMin) * 100 / (kLevelMax - kLevelMin);
    }

    void InitializeAdc() {
        adc_unit_t unit = ADC_UNIT_1;
        if (adc_oneshot_io_to_channel(adc_pin_, &unit, &adc_channel_) != ESP_OK) {
            ESP_LOGE("PowerManager", "gpio%d is not an adc pin", adc_pin_);
            return;
        }
        adc_oneshot_unit_init_cfg_t unit_cfg = {};
        unit_cfg.unit_id = unit;
        unit_cfg.ulp_mode = ADC_ULP_MODE_DISABLE;
        if (adc_oneshot_new_unit(&unit_cfg, &adc_handle_) != ESP_OK) {
            ESP_LOGE("PowerManager", "adc unit init failed");
            return;
        }
        adc_oneshot_chan_cfg_t chan_cfg = {};
        chan_cfg.atten = ADC_ATTEN_DB_12;
        chan_cfg.bitwidth = ADC_BITWIDTH_12;
        if (adc_oneshot_config_channel(adc_handle_, adc_channel_, &chan_cfg) != ESP_OK) {
            ESP_LOGE("PowerManager", "adc channel config failed");
            adc_oneshot_del_unit(adc_handle_);
            adc_handle_ = nullptr;
        }
    }

    gpio_num_t adc_pin_;
    adc_channel_t adc_channel_ = ADC_CHANNEL_0;
    adc_oneshot_unit_handle_t adc_handle_ = nullptr;
    int smoothed_raw_ = -1;
    int last_level_ = -1;
};

#endif  // _FENGCHENG_POWER_MANAGER_H
