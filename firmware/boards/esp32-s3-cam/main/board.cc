// esp32-s3-cam 板级初始化（GOOUUU ESP32-S3-CAM + ST7789 240x320 + OV3660/OV2640）。
// 基于小智 v2.6.0 main/boards/bread-compact-wifi-s3cam 与参考固件 xiaozhi-esp32-main226 改写，
// 显示层接入 components/podone 的 EyeDisplay（240x320 竖屏无触控布局 + 拍照预览），
// 音频层封装无锁 RMS 电平以驱动实时声波嘴部动画，并保留摄像头视觉能力（self.camera.take_photo）
// 与外接锂电池充放电电量检测。

#include "wifi_board.h"
#include "codecs/no_audio_codec.h"
#include "display/lcd_display.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "mcp_server.h"
#include "led/single_led.h"
#include "esp32_camera.h"
#include "power_save_timer.h"
#include "power_manager.h"

#include <esp_log.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <driver/spi_common.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "eye_display.h"
#include <wifi_manager.h>

#include <algorithm>
#include <atomic>
#include <cmath>

#define TAG "PodoneEsp32S3Cam"

// Wraps NoAudioCodecSimplex to compute lock-free mic/speaker RMS levels for the
// zero-text voice-mouth visualizer without modifying upstream audio code.
class PodoneSimplexAudioCodec : public NoAudioCodecSimplex {
public:
    using NoAudioCodecSimplex::NoAudioCodecSimplex;

    void SetLevelCallback(std::function<void(float, float)> cb) { on_levels_ = std::move(cb); }

    bool InputData(std::vector<int16_t>& data) override {
        if (!NoAudioCodecSimplex::InputData(data))
            return false;
        in_rms_.store(ComputeRms(data), std::memory_order_relaxed);
        if (esp_timer_get_time() - last_out_us_.load(std::memory_order_relaxed) > 60000) {
            out_rms_.store(0.0f, std::memory_order_relaxed);
        }
        if (on_levels_)
            on_levels_(in_rms_.load(std::memory_order_relaxed),
                       out_rms_.load(std::memory_order_relaxed));
        return true;
    }

    void OutputData(std::vector<int16_t>& data) override {
        const float rms = ComputeRms(data);
        out_rms_.store(rms, std::memory_order_relaxed);
        if (rms > 0.01f) {
            last_out_us_.store(esp_timer_get_time(), std::memory_order_relaxed);
        }
        if (on_levels_)
            on_levels_(in_rms_.load(std::memory_order_relaxed), rms);
        NoAudioCodecSimplex::OutputData(data);
    }

private:
    std::atomic<float> in_rms_{0.0f}, out_rms_{0.0f};
    std::atomic<int64_t> last_out_us_{0};
    std::function<void(float, float)> on_levels_;

    static float ComputeRms(const std::vector<int16_t>& pcm) {
        if (pcm.empty())
            return 0.0f;
        uint64_t sum_sq = 0;
        const size_t step = pcm.size() > 256 ? 4 : 1;
        size_t count = 0;
        for (size_t i = 0; i < pcm.size(); i += step) {
            const int32_t s = pcm[i];
            sum_sq += static_cast<uint64_t>(s * s);
            ++count;
        }
        const float rms = std::sqrt(static_cast<float>(sum_sq) / std::max<size_t>(1, count));
        return std::min(1.0f, rms / 9000.0f);
    }
};

class PodoneEsp32S3Cam : public WifiBoard {
private:
    Button boot_button_;
    EyeDisplay* display_ = nullptr;
    Esp32Camera* camera_ = nullptr;
    PowerSaveTimer* power_save_timer_ = nullptr;
    PowerManager* power_manager_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    std::atomic<bool> preview_capturing_{false};

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeLcdDisplay() {
        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io_));

        ESP_LOGD(TAG, "Install ST7789 LCD driver");
        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io_, &panel_config, &panel_));

        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, DISPLAY_INVERT_COLOR));
        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel_, DISPLAY_SWAP_XY));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel_, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y));

        display_ = new EyeDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                  DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X,
                                  DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        display_->SetScreen(EyeScreen::Rect240x320(false));
        display_->OnWifiCancelConfig([]() {
            xTaskCreate(
                [](void*) {
                    WifiManager::GetInstance().SetPrefillSsid("");
                    if (WifiManager::GetInstance().IsConfigMode()) {
                        WifiManager::GetInstance().StopConfigAp();
                    }
                    vTaskDelete(nullptr);
                },
                "wifi_cfg_cancel", 4096, nullptr, 3, nullptr);
        });
    }

    void InitializeCamera() {
        camera_config_t config = {};
        config.pin_d0 = CAMERA_PIN_D0;
        config.pin_d1 = CAMERA_PIN_D1;
        config.pin_d2 = CAMERA_PIN_D2;
        config.pin_d3 = CAMERA_PIN_D3;
        config.pin_d4 = CAMERA_PIN_D4;
        config.pin_d5 = CAMERA_PIN_D5;
        config.pin_d6 = CAMERA_PIN_D6;
        config.pin_d7 = CAMERA_PIN_D7;
        config.pin_xclk = CAMERA_PIN_XCLK;
        config.pin_pclk = CAMERA_PIN_PCLK;
        config.pin_vsync = CAMERA_PIN_VSYNC;
        config.pin_href = CAMERA_PIN_HREF;
        config.pin_sccb_sda = CAMERA_PIN_SIOD;
        config.pin_sccb_scl = CAMERA_PIN_SIOC;
        config.sccb_i2c_port = 0;
        config.pin_pwdn = CAMERA_PIN_PWDN;
        config.pin_reset = CAMERA_PIN_RESET;
        config.xclk_freq_hz = XCLK_FREQ_HZ;
        config.pixel_format = PIXFORMAT_RGB565;
        config.frame_size = FRAMESIZE_QVGA;
        config.jpeg_quality = 12;
        config.fb_count = 1;
        config.fb_location = CAMERA_FB_IN_PSRAM;
        config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

        camera_ = new Esp32Camera(config);

        // 根据实际检测到的传感器型号自动设置翻转方向（OV3660 模组垂直倒置，需 vflip=1）。
        sensor_t* sensor = esp_camera_sensor_get();
        if (sensor != nullptr) {
            const bool vflip = (sensor->id.PID == OV3660_PID);
            camera_->SetHMirror(false);
            camera_->SetVFlip(vflip);
            ESP_LOGI(TAG, "Camera ready: PID=0x%04x, hmirror=0, vflip=%d",
                     static_cast<unsigned>(sensor->id.PID), vflip ? 1 : 0);
        } else {
            ESP_LOGW(TAG, "Camera sensor not detected; vision capture unavailable");
        }
    }

    void InitializePowerSaveTimer() {
        power_save_timer_ = new PowerSaveTimer(-1, 60, 300);
        power_save_timer_->OnEnterSleepMode([this]() {
            ESP_LOGI(TAG, "Enabling sleep mode");
            GetDisplay()->SetPowerSaveMode(true);
            if (auto bl = GetBacklight()) {
                bl->SetBrightness(0);
            }
        });
        power_save_timer_->OnExitSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(false);
            if (auto bl = GetBacklight()) {
                bl->RestoreBrightness();
            }
        });
        power_save_timer_->OnShutdownRequest([this]() {
            if (!Application::GetInstance().HasOnlineStandby() && power_manager_ &&
                power_manager_->IsDischarging()) {
                ESP_LOGI(TAG, "Entering deep sleep");
                if (auto bl = GetBacklight()) {
                    bl->SetBrightness(0);
                }
                if (panel_) {
                    esp_lcd_panel_disp_on_off(panel_, false);
                }
                esp_deep_sleep_start();
            }
        });
        power_save_timer_->SetEnabled(true);
    }

    void InitializePowerManager() {
        power_manager_ = new PowerManager(BATTERY_CHARGING_PIN);
        power_manager_->OnChargingStatusChanged([this](bool is_charging) {
            if (power_save_timer_) {
                power_save_timer_->SetEnabled(!is_charging);
            }
        });
        if (power_save_timer_ && power_manager_->IsCharging()) {
            power_save_timer_->SetEnabled(false);
        }
    }

    void TriggerLocalCameraPreview() {
        if (!camera_ || preview_capturing_.exchange(true)) {
            return;
        }
        auto task_ok = xTaskCreate(
            [](void* arg) {
                auto* self = static_cast<PodoneEsp32S3Cam*>(arg);
                self->camera_->Capture();
                self->preview_capturing_.store(false);
                vTaskDelete(nullptr);
            },
            "cam_preview", 4096, this, 3, nullptr);
        if (task_ok != pdPASS) {
            preview_capturing_.store(false);
        }
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            power_save_timer_->WakeUp();
            if (display_->DismissWifiUi()) {
                return;
            }
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });

        // 无触控屏板型：长按 BOOT 进入扫码配网模式。
        boot_button_.OnLongPress([this]() {
            power_save_timer_->WakeUp();
            EnterWifiConfigMode();
        });

        // 待机时双击 BOOT 抓拍一帧本地预览到屏幕，方便核对摄像头对焦与朝向。
        boot_button_.OnDoubleClick([this]() {
            power_save_timer_->WakeUp();
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateIdle) {
                TriggerLocalCameraPreview();
            }
        });
    }

    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();
        mcp_server.AddTool(
            "self.system.reconfigure_wifi",
            "End this conversation and enter WiFi configuration mode.\n"
            "**CAUTION** You must ask the user to confirm this action.",
            PropertyList(), [this](const PropertyList& properties) {
                (void)properties;
                EnterWifiConfigMode();
                return true;
            });
        mcp_server.AddTool(
            "self.screen.play_animation",
            "Play an eye animation on the screen for 12 seconds. Use when asked to sing, "
            "dance, rap or play basketball. This changes the screen, not the audio. "
            "action must be singing, dancing, rapper or basketball.",
            PropertyList({Property("action", kPropertyTypeString)}),
            [this](const PropertyList& properties) -> ReturnValue {
                const auto action = properties["action"].value<std::string>();
                if (action != "singing" && action != "dancing" && action != "rapper" &&
                    action != "basketball") {
                    return std::string("Unsupported animation action");
                }
                Application::GetInstance().Schedule(
                    [this, action]() { display_->PlayPerformance(action); });
                return true;
            });
    }

public:
    PodoneEsp32S3Cam() : boot_button_(BOOT_BUTTON_GPIO) {
        InitializePowerSaveTimer();
        InitializeSpi();
        InitializeLcdDisplay();
        InitializePowerManager();
        InitializeCamera();
        InitializeButtons();
        InitializeTools();
        if (auto bl = GetBacklight()) {
            bl->RestoreBrightness();
        }
    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }

    virtual AudioCodec* GetAudioCodec() override {
        static PodoneSimplexAudioCodec audio_codec(
            AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT,
            AUDIO_I2S_MIC_GPIO_SCK, AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
        static bool wired = false;
        if (!wired && display_) {
            wired = true;
            audio_codec.SetLevelCallback([this](float in_rms, float out_rms) {
                display_->SetAudioLevels(in_rms, out_rms);
            });
        }
        return &audio_codec;
    }

    virtual Display* GetDisplay() override { return display_; }

    virtual Backlight* GetBacklight() override {
        if (DISPLAY_BACKLIGHT_PIN != GPIO_NUM_NC) {
            static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
            return &backlight;
        }
        return nullptr;
    }

    virtual Camera* GetCamera() override { return camera_; }

    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        if (!power_manager_) {
            return false;
        }
        charging = power_manager_->IsCharging();
        discharging = power_manager_->IsDischarging();
        level = power_manager_->GetBatteryLevel();
        return true;
    }

    bool KeepWebsocketInStandby() const override { return true; }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::LOW_POWER &&
            !Application::GetInstance().IsConnectingInStandby()) {
            power_save_timer_->WakeUp();
            if (display_->ScreenSleeping()) {
                display_->SetPowerSaveMode(false);
                if (auto bl = GetBacklight()) {
                    bl->RestoreBrightness();
                }
            }
        }
        WifiBoard::SetPowerSaveLevel(level);
    }
};

DECLARE_BOARD(PodoneEsp32S3Cam);
