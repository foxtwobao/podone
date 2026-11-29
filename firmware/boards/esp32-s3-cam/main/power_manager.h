#pragma once

// 锂电池充放电与电量 ADC 采样（移植自资料包 xiaozhi-esp32-main226/power_manager.h）。
// 适配 ESP-IDF v6.0.3：移除已废弃的 driver/adc.h，修正 ADC 初始化与定时器的启动顺序，
// 并对 Wi-Fi 并发占用 ADC2 时的偶发超时做容错处理，避免触发 ESP_ERROR_CHECK 复位。

#include <driver/gpio.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <esp_timer.h>

#include <atomic>
#include <functional>
#include <vector>

#include "config.h"

class PowerManager {
private:
    static constexpr const char* kTag = "PowerManager";
    static constexpr int kBatteryAdcInterval = 5;
    static constexpr int kBatteryAdcDataCount = 5;
    static constexpr int kLowBatteryLevel = 10;

    esp_timer_handle_t timer_handle_ = nullptr;
    adc_oneshot_unit_handle_t adc_handle_ = nullptr;
    std::function<void(bool)> on_charging_status_changed_;
    std::function<void(bool)> on_low_battery_status_changed_;

    gpio_num_t charging_pin_ = GPIO_NUM_NC;
    std::vector<uint16_t> adc_values_;
    std::atomic<uint8_t> battery_level_{100};
    std::atomic<bool> is_charging_{false};
    bool is_low_battery_ = false;
    int ticks_ = 0;

    void CheckBatteryStatus() {
        const bool new_charging_status = gpio_get_level(charging_pin_) == 0;
        if (new_charging_status != is_charging_.load(std::memory_order_relaxed)) {
            is_charging_.store(new_charging_status, std::memory_order_relaxed);
            if (on_charging_status_changed_) {
                on_charging_status_changed_(new_charging_status);
            }
            ReadBatteryAdcData();
            return;
        }

        if (adc_values_.size() < kBatteryAdcDataCount) {
            ReadBatteryAdcData();
            return;
        }

        ticks_++;
        if (ticks_ % kBatteryAdcInterval == 0) {
            ReadBatteryAdcData();
        }
    }

    void ReadBatteryAdcData() {
        if (!adc_handle_) {
            return;
        }
        int adc_value = 0;
        // ESP32-S3 上 Wi-Fi 与 ADC2 共享 SAR，偶发超时直接跳过本轮采样。
        if (adc_oneshot_read(adc_handle_, PODONE_BAT_ADC_CHANNEL, &adc_value) != ESP_OK) {
            return;
        }

        adc_values_.push_back(static_cast<uint16_t>(adc_value));
        if (adc_values_.size() > kBatteryAdcDataCount) {
            adc_values_.erase(adc_values_.begin());
        }
        uint32_t average_adc = 0;
        for (auto value : adc_values_) {
            average_adc += value;
        }
        average_adc /= adc_values_.size();

        static constexpr struct {
            uint16_t adc;
            uint8_t level;
        } kLevels[] = {
            {2600, 0},
            {2800, 20},
            {3200, 40},
            {3400, 60},
            {3550, 80},
            {3700, 100},
        };

        uint8_t level = 100;
        if (average_adc < kLevels[0].adc) {
            level = 1;
        } else if (average_adc >= kLevels[5].adc) {
            level = 100;
        } else {
            for (int i = 0; i < 5; i++) {
                if (average_adc >= kLevels[i].adc && average_adc < kLevels[i + 1].adc) {
                    const float ratio = static_cast<float>(average_adc - kLevels[i].adc) /
                                        (kLevels[i + 1].adc - kLevels[i].adc);
                    level = static_cast<uint8_t>(
                        kLevels[i].level + ratio * (kLevels[i + 1].level - kLevels[i].level));
                    break;
                }
            }
        }
        battery_level_.store(level, std::memory_order_relaxed);

        if (adc_values_.size() >= kBatteryAdcDataCount) {
            const bool new_low_battery_status = level <= kLowBatteryLevel;
            if (new_low_battery_status != is_low_battery_) {
                is_low_battery_ = new_low_battery_status;
                if (on_low_battery_status_changed_) {
                    on_low_battery_status_changed_(is_low_battery_);
                }
            }
        }

        ESP_LOGD(kTag, "ADC value: %d average: %lu level: %u", adc_value,
                 static_cast<unsigned long>(average_adc), static_cast<unsigned>(level));
    }

public:
    explicit PowerManager(gpio_num_t pin) : charging_pin_(pin) {
        gpio_config_t io_conf = {};
        io_conf.intr_type = GPIO_INTR_DISABLE;
        io_conf.mode = GPIO_MODE_INPUT;
        io_conf.pin_bit_mask = (1ULL << charging_pin_);
        io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io_conf.pull_up_en = GPIO_PULLUP_ENABLE;
        ESP_ERROR_CHECK(gpio_config(&io_conf));

        // 先初始化 ADC 再启动定时器，避免首次回调读到空句柄。
        adc_oneshot_unit_init_cfg_t init_config = {
            .unit_id = PODONE_BAT_ADC_UNIT,
            .clk_src = ADC_RTC_CLK_SRC_DEFAULT,
            .ulp_mode = ADC_ULP_MODE_DISABLE,
        };
        ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config, &adc_handle_));

        adc_oneshot_chan_cfg_t chan_config = {
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
        };
        ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle_, PODONE_BAT_ADC_CHANNEL, &chan_config));

        is_charging_.store(gpio_get_level(charging_pin_) == 0, std::memory_order_relaxed);
        ReadBatteryAdcData();

        esp_timer_create_args_t timer_args = {
            .callback = [](void* arg) {
                static_cast<PowerManager*>(arg)->CheckBatteryStatus();
            },
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "battery_check_timer",
            .skip_unhandled_events = true,
        };
        ESP_ERROR_CHECK(esp_timer_create(&timer_args, &timer_handle_));
        ESP_ERROR_CHECK(esp_timer_start_periodic(timer_handle_, 1000000));
    }

    ~PowerManager() {
        if (timer_handle_) {
            esp_timer_stop(timer_handle_);
            esp_timer_delete(timer_handle_);
        }
        if (adc_handle_) {
            adc_oneshot_del_unit(adc_handle_);
        }
    }

    bool IsCharging() const {
        if (battery_level_.load(std::memory_order_relaxed) == 100) {
            return false;
        }
        return is_charging_.load(std::memory_order_relaxed);
    }

    bool IsDischarging() const { return !is_charging_.load(std::memory_order_relaxed); }

    uint8_t GetBatteryLevel() const { return battery_level_.load(std::memory_order_relaxed); }

    void OnLowBatteryStatusChanged(std::function<void(bool)> callback) {
        on_low_battery_status_changed_ = std::move(callback);
    }

    void OnChargingStatusChanged(std::function<void(bool)> callback) {
        on_charging_status_changed_ = std::move(callback);
    }
};
