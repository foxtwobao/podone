#include "wifi_station.h"
#include <cstring>
#include <algorithm>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <esp_idf_version.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <nvs.h>
#include "nvs_flash.h"
#include <esp_netif.h>
#include <esp_system.h>
#include "ssid_manager.h"

#define TAG "WifiStation"
#define WIFI_EVENT_CONNECTED BIT0
#define WIFI_EVENT_STOPPED BIT1
#define WIFI_EVENT_SCAN_DONE_BIT BIT2
#define MAX_RECONNECT_COUNT 5

WifiStation::WifiStation() {
    // Create the event group
    event_group_ = xEventGroupCreate();

    // 读取配置
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("wifi", NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        max_tx_power_ = 0;
        remember_bssid_ = 0;
    } else {
        err = nvs_get_i8(nvs, "max_tx_power", &max_tx_power_);
        if (err != ESP_OK) {
            max_tx_power_ = 0;
        }
        err = nvs_get_u8(nvs, "remember_bssid", &remember_bssid_);
        if (err != ESP_OK) {
            remember_bssid_ = 0;
        }
        nvs_close(nvs);
    }
}

WifiStation::~WifiStation() {
    Stop();
    if (event_group_) {
        vEventGroupDelete(event_group_);
        event_group_ = nullptr;
    }
}

void WifiStation::AddAuth(const std::string &&ssid, const std::string &&password) {
    auto& ssid_manager = SsidManager::GetInstance();
    ssid_manager.AddSsid(ssid, password);
}

void WifiStation::Stop() {
    ESP_LOGI(TAG, "Stopping WiFi station");
    
    // Unregister event handlers FIRST to prevent scan done from triggering connect
    if (instance_any_id_ != nullptr) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id_);
        instance_any_id_ = nullptr;
    }
    if (instance_got_ip_ != nullptr) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, instance_got_ip_);
        instance_got_ip_ = nullptr;
    }

    // Stop timer
    if (timer_handle_ != nullptr) {
        esp_timer_stop(timer_handle_);
        esp_timer_delete(timer_handle_);
        timer_handle_ = nullptr;
    }

    // Now safe to stop scan, disconnect and stop WiFi (no event callbacks will fire)
    esp_wifi_scan_stop();
    esp_wifi_disconnect();
    esp_wifi_stop();

    if (station_netif_ != nullptr) {
        esp_netif_destroy_default_wifi(station_netif_);
        station_netif_ = nullptr;
    }
    
    // Reset was_connected_ flag to prevent stale state from affecting subsequent sessions
    was_connected_ = false;

    // Clear connected bit
    xEventGroupClearBits(event_group_, WIFI_EVENT_CONNECTED);
    
    // Set stopped event AFTER cleanup is complete to unblock WaitForConnected
    // This ensures no race condition with subsequent WiFi operations
    xEventGroupSetBits(event_group_, WIFI_EVENT_STOPPED);
}

void WifiStation::OnScanBegin(std::function<void()> on_scan_begin) {
    on_scan_begin_ = on_scan_begin;
}

void WifiStation::OnConnect(std::function<void(const std::string& ssid)> on_connect) {
    on_connect_ = on_connect;
}

void WifiStation::OnConnected(std::function<void(const std::string& ssid)> on_connected) {
    on_connected_ = on_connected;
}

void WifiStation::OnDisconnected(std::function<void(int reason)> on_disconnected) {
    on_disconnected_ = on_disconnected;
}

void WifiStation::OnConnectFailed(std::function<void(const std::string& ssid)> on_connect_failed) {
    on_connect_failed_ = on_connect_failed;
}

std::vector<WifiScanEntry> WifiStation::GetLastScanEntries() const {
    std::lock_guard<std::mutex> lock(scan_mutex_);
    return last_scan_entries_;
}

bool WifiStation::RequestScan(std::function<void(const std::vector<WifiScanEntry>&)> callback) {
    {
        std::lock_guard<std::mutex> lock(scan_mutex_);
        on_ui_scan_done_ = std::move(callback);
    }
    ui_scan_pending_.store(true);
    esp_err_t err = esp_wifi_scan_start(nullptr, false);
    if (err == ESP_ERR_WIFI_STATE) {
        // Scan already in progress; WIFI_EVENT_SCAN_DONE will deliver results to callback.
        return true;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UI RequestScan failed: %s", esp_err_to_name(err));
        ui_scan_pending_.store(false);
        return false;
    }
    return true;
}

bool WifiStation::ConnectToSavedSsid(const std::string& ssid) {
    auto& ssid_manager = SsidManager::GetInstance();
    const auto& list = ssid_manager.GetSsidList();
    int found_idx = -1;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].ssid == ssid) {
            found_idx = static_cast<int>(i);
            break;
        }
    }
    if (found_idx < 0) {
        ESP_LOGW(TAG, "ConnectToSavedSsid: SSID %s not in SsidManager", ssid.c_str());
        return false;
    }

    const SsidItem item = list[found_idx];
    if (found_idx > 0) {
        ssid_manager.SetDefaultSsid(found_idx);
    }

    uint8_t channel = item.channel;
    {
        std::lock_guard<std::mutex> lock(scan_mutex_);
        for (const auto& entry : last_scan_entries_) {
            if (entry.ssid == ssid) {
                channel = entry.channel;
                break;
            }
        }
    }

    if (timer_handle_ != nullptr) {
        esp_timer_stop(timer_handle_);
    }
    esp_wifi_scan_stop();

    WifiApRecord rec{};
    rec.ssid = item.ssid;
    rec.password = item.password;
    rec.channel = channel;
    rec.authmode = WIFI_AUTH_WPA2_PSK;

    connect_queue_.clear();
    connect_queue_.push_back(rec);
    preferred_ssid_ = item.ssid;
    pending_save_new_ = false;
    reconnect_count_ = 0;

    if (IsConnected() || was_connected_) {
        switching_ssid_.store(true);
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK) {
            switching_ssid_.store(false);
            StartConnect();
        }
    } else {
        switching_ssid_.store(false);
        StartConnect();
    }
    return true;
}

bool WifiStation::ConnectNewSsid(const std::string& ssid, const std::string& password,
                                 uint8_t channel) {
    if (ssid.empty() || ssid.size() > 32 || password.size() > 64) {
        ESP_LOGW(TAG, "ConnectNewSsid: invalid credentials length");
        return false;
    }

    if (channel == 0) {
        std::lock_guard<std::mutex> lock(scan_mutex_);
        for (const auto& entry : last_scan_entries_) {
            if (entry.ssid == ssid) {
                channel = entry.channel;
                break;
            }
        }
    }

    if (timer_handle_ != nullptr) {
        esp_timer_stop(timer_handle_);
    }
    esp_wifi_scan_stop();

    WifiApRecord rec{};
    rec.ssid = ssid;
    rec.password = password;
    rec.channel = channel;
    rec.authmode = password.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    connect_queue_.clear();
    connect_queue_.push_back(rec);
    preferred_ssid_ = ssid;
    pending_save_new_ = true;
    pending_new_ssid_ = ssid;
    pending_new_password_ = password;
    reconnect_count_ = 0;

    if (IsConnected() || was_connected_) {
        switching_ssid_.store(true);
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK) {
            switching_ssid_.store(false);
            StartConnect();
        }
    } else {
        switching_ssid_.store(false);
        StartConnect();
    }
    return true;
}

void WifiStation::ReconnectNow() {
    if (IsConnected()) {
        return;
    }
    if (timer_handle_ != nullptr) {
        esp_timer_stop(timer_handle_);
    }
    scan_current_interval_microseconds_ = scan_min_interval_microseconds_;
    use_saved_channels_scan_ = false;
    esp_wifi_scan_stop();
    StartScan();
}

void WifiStation::Start() {
    // Note: esp_netif_init() and esp_wifi_init() should be called once before calling this method
    // WiFi driver is initialized by WifiManager::Initialize() and kept alive
    
    // Clear stopped event bit so WaitForConnected works properly
    // Clear scan done bit so Stop() can wait for scan to complete
    xEventGroupClearBits(event_group_, WIFI_EVENT_STOPPED | WIFI_EVENT_SCAN_DONE_BIT);
    use_saved_channels_scan_ = true;
    last_scan_used_saved_channels_ = false;
    
    // Create the default WiFi station interface
    station_netif_ = esp_netif_create_default_wifi_sta();
    if (!hostname_.empty()) {
        esp_err_t err = esp_netif_set_hostname(station_netif_, hostname_.c_str());
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Station DHCP hostname: %s", hostname_.c_str());
        } else {
            ESP_LOGW(TAG, "Failed to set station DHCP hostname: %s", esp_err_to_name(err));
        }
    }

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &WifiStation::WifiEventHandler,
                                                        this,
                                                        &instance_any_id_));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &WifiStation::IpEventHandler,
                                                        this,
                                                        &instance_got_ip_));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    if (max_tx_power_ != 0) {
        ESP_ERROR_CHECK(esp_wifi_set_max_tx_power(max_tx_power_));
    }

    // Setup the timer to scan WiFi.
    // skip_unhandled_events = false so the timer can wake the CPU from light
    // sleep on its own; otherwise an idle device that failed to connect would
    // never retry the scan, because esp_timer_get_next_alarm_for_wake_up
    // (components/esp_timer/src/esp_timer.c) excludes timers with this flag
    // from light-sleep wakeup sources.
    esp_timer_create_args_t timer_args = {
        .callback = [](void* arg) {
            static_cast<WifiStation*>(arg)->StartScan();
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "WiFiScanTimer",
        .skip_unhandled_events = false
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &timer_handle_));
}

bool WifiStation::WaitForConnected(int timeout_ms) {
    // Wait for either connected or stopped event
    auto bits = xEventGroupWaitBits(event_group_, WIFI_EVENT_CONNECTED | WIFI_EVENT_STOPPED, 
                                    pdFALSE, pdFALSE, timeout_ms / portTICK_PERIOD_MS);
    // Return true only if connected (not if stopped)
    return (bits & WIFI_EVENT_CONNECTED) != 0;
}

void WifiStation::StartScan() {
    std::vector<uint8_t> channels;
    if (use_saved_channels_scan_) {
        channels = SsidManager::GetInstance().GetSavedChannels();
    }

    if (channels.empty()) {
        last_scan_used_saved_channels_ = false;
        ESP_LOGI(TAG, "Scanning all channels");
        esp_wifi_scan_start(nullptr, false);
        return;
    }

    wifi_scan_config_t scan_config = {};
    last_scan_used_saved_channels_ = true;

    if (channels.size() == 1) {
        scan_config.channel = channels[0];
        ESP_LOGI(TAG, "Scanning saved channel %u", channels[0]);
    } else {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
        for (uint8_t ch : channels) {
            if (CHANNEL_TO_BIT_NUMBER(ch) == 0) {
                continue;
            }
            if (ch >= 1 && ch <= 14) {
                scan_config.channel_bitmap.ghz_2_channels |= CHANNEL_TO_BIT(ch);
            } else {
                scan_config.channel_bitmap.ghz_5_channels |= CHANNEL_TO_BIT(ch);
            }
        }
        ESP_LOGI(TAG, "Scanning %d saved channels", static_cast<int>(channels.size()));
#else
        scan_config.channel = channels[0];
        ESP_LOGI(TAG, "Scanning first saved channel %u", channels[0]);
#endif
    }

    esp_err_t err = esp_wifi_scan_start(&scan_config, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Saved-channel scan failed: %s, falling back to full scan",
                 esp_err_to_name(err));
        last_scan_used_saved_channels_ = false;
        use_saved_channels_scan_ = false;
        esp_wifi_scan_start(nullptr, false);
    }
}

void WifiStation::HandleScanResult() {
    uint16_t ap_num = 0;
    esp_wifi_scan_get_ap_num(&ap_num);
    wifi_ap_record_t *ap_records = (wifi_ap_record_t *)malloc(ap_num * sizeof(wifi_ap_record_t));
    esp_wifi_scan_get_ap_records(&ap_num, ap_records);
    // sort by rssi descending
    std::sort(ap_records, ap_records + ap_num, [](const wifi_ap_record_t& a, const wifi_ap_record_t& b) {
        return a.rssi > b.rssi;
    });

    // Build deduplicated scan entry cache for UI
    {
        std::vector<WifiScanEntry> entries;
        entries.reserve(ap_num);
        for (int i = 0; i < ap_num; i++) {
            const char* name = reinterpret_cast<const char*>(ap_records[i].ssid);
            if (!name || name[0] == '\0') {
                continue;
            }
            bool dup = false;
            for (const auto& existing : entries) {
                if (existing.ssid == name) {
                    dup = true;
                    break;
                }
            }
            if (dup) {
                continue;
            }
            entries.push_back(WifiScanEntry{
                .ssid = name,
                .rssi = ap_records[i].rssi,
                .authmode = ap_records[i].authmode,
                .channel = ap_records[i].primary,
            });
        }
        std::function<void(const std::vector<WifiScanEntry>&)> ui_cb;
        {
            std::lock_guard<std::mutex> lock(scan_mutex_);
            last_scan_entries_ = std::move(entries);
            if (ui_scan_pending_.exchange(false)) {
                ui_cb = on_ui_scan_done_;
            }
        }
        if (ui_cb) {
            ui_cb(GetLastScanEntries());
        }
    }

    // If already connected or explicitly switching SSIDs, do not disturb active connection.
    if (IsConnected() || switching_ssid_.load()) {
        free(ap_records);
        return;
    }

    auto& ssid_manager = SsidManager::GetInstance();
    auto ssid_list = ssid_manager.GetSsidList();
    for (int i = 0; i < ap_num; i++) {
        auto ap_record = ap_records[i];
        auto it = std::find_if(ssid_list.begin(), ssid_list.end(), [ap_record](const SsidItem& item) {
            return strcmp((char *)ap_record.ssid, item.ssid.c_str()) == 0;
        });
        if (it != ssid_list.end()) {
            ESP_LOGI(TAG, "Found AP: %s, BSSID: %02x:%02x:%02x:%02x:%02x:%02x, RSSI: %d, Channel: %d, Authmode: %d",
                (char *)ap_record.ssid, 
                ap_record.bssid[0], ap_record.bssid[1], ap_record.bssid[2],
                ap_record.bssid[3], ap_record.bssid[4], ap_record.bssid[5],
                ap_record.rssi, ap_record.primary, ap_record.authmode);
            WifiApRecord record = {
                .ssid = it->ssid,
                .password = it->password,
                .channel = ap_record.primary,
                .authmode = ap_record.authmode,
                .bssid = {0}
            };
            memcpy(record.bssid, ap_record.bssid, 6);
            if (!preferred_ssid_.empty() && it->ssid == preferred_ssid_) {
                connect_queue_.insert(connect_queue_.begin(), record);
            } else {
                connect_queue_.push_back(record);
            }
        }
    }
    free(ap_records);

    if (connect_queue_.empty()) {
        if (last_scan_used_saved_channels_) {
            ESP_LOGI(TAG, "No AP on saved channels, starting full scan");
            use_saved_channels_scan_ = false;
            last_scan_used_saved_channels_ = false;
            StartScan();
            return;
        }
        ESP_LOGI(TAG, "No AP found, next scan in %d seconds", scan_current_interval_microseconds_ / 1000 / 1000);
        esp_timer_start_once(timer_handle_, scan_current_interval_microseconds_);
        UpdateScanInterval();
        return;
    }

    StartConnect();
}

void WifiStation::StartConnect() {
    auto ap_record = connect_queue_.front();
    connect_queue_.erase(connect_queue_.begin());
    ssid_ = ap_record.ssid;
    password_ = ap_record.password;

    if (on_connect_) {
        on_connect_(ssid_);
    }

    wifi_config_t wifi_config;
    bzero(&wifi_config, sizeof(wifi_config));
    size_t ssid_len = ap_record.ssid.size();
    if (ssid_len > sizeof(wifi_config.sta.ssid)) {
        ssid_len = sizeof(wifi_config.sta.ssid);
    }
    memcpy(wifi_config.sta.ssid, ap_record.ssid.data(), ssid_len);

    size_t password_len = ap_record.password.size();
    if (password_len > sizeof(wifi_config.sta.password)) {
        password_len = sizeof(wifi_config.sta.password);
    }
    memcpy(wifi_config.sta.password, ap_record.password.data(), password_len);

    if (ap_record.channel != 0) {
        // We just found this AP; start on its channel instead of scanning all.
        wifi_config.sta.channel = ap_record.channel;
    }

    if (remember_bssid_) {
        // Explicit opt-in: pin to this exact AP (BSSID + channel) for the fastest
        // reconnect. This intentionally disables roaming between same-SSID APs.
        memcpy(wifi_config.sta.bssid, ap_record.bssid, 6);
        wifi_config.sta.bssid_set = true;
    } else if (ap_record.channel == 0) {
        // Channel unknown: ask the driver to scan every channel and connect to
        // the same-SSID AP with the strongest signal.
        wifi_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        wifi_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        wifi_config.sta.failure_retry_cnt = failure_retry_cnt_;
    } else {
        // Channel is already known from our scan. Use a fast scan on that
        // channel so connect does not walk the whole band again.
        wifi_config.sta.scan_method = WIFI_FAST_SCAN;
        wifi_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        wifi_config.sta.failure_retry_cnt = failure_retry_cnt_;
    }
    wifi_config.sta.listen_interval = 10;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));

    reconnect_count_ = 0;
    ESP_ERROR_CHECK(esp_wifi_connect());
}

int8_t WifiStation::GetRssi() {
    // Check if connected first
    if (!IsConnected()) {
        return 0;  // Return 0 if not connected
    }
    
    // Get station info
    wifi_ap_record_t ap_info;
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap_info);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to get AP info: %s", esp_err_to_name(err));
        return 0;
    }
    return ap_info.rssi;
}

uint8_t WifiStation::GetChannel() {
    // Check if connected first
    if (!IsConnected()) {
        return 0;  // Return 0 if not connected
    }
    
    // Get station info
    wifi_ap_record_t ap_info;
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap_info);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to get AP info: %s", esp_err_to_name(err));
        return 0;
    }
    return ap_info.primary;
}

bool WifiStation::IsConnected() {
    return xEventGroupGetBits(event_group_) & WIFI_EVENT_CONNECTED;
}

void WifiStation::SetScanIntervalRange(int min_interval_seconds, int max_interval_seconds) {
    scan_min_interval_microseconds_ = min_interval_seconds * 1000 * 1000;
    scan_max_interval_microseconds_ = max_interval_seconds * 1000 * 1000;
    scan_current_interval_microseconds_ = scan_min_interval_microseconds_;
}


void WifiStation::SetPowerSaveLevel(WifiPowerSaveLevel level) {
    wifi_ps_type_t ps_type;
    switch (level) {
        case WifiPowerSaveLevel::LOW_POWER:
            ps_type = WIFI_PS_MAX_MODEM;  // Maximum power saving
            ESP_LOGI(TAG, "Setting WiFi power save level: LOW_POWER (MAX_MODEM)");
            break;
        case WifiPowerSaveLevel::BALANCED:
            ps_type = WIFI_PS_MIN_MODEM;  // Minimum power saving
            ESP_LOGI(TAG, "Setting WiFi power save level: BALANCED (MIN_MODEM)");
            break;
        case WifiPowerSaveLevel::PERFORMANCE:
        default:
            ps_type = WIFI_PS_NONE;       // No power saving
            ESP_LOGI(TAG, "Setting WiFi power save level: PERFORMANCE (NONE)");
            break;
    }
    ESP_ERROR_CHECK(esp_wifi_set_ps(ps_type));
}

void WifiStation::UpdateScanInterval() {
    // Apply exponential backoff: double the interval, up to max
    if (scan_current_interval_microseconds_ < scan_max_interval_microseconds_) {
        scan_current_interval_microseconds_ *= 2;
        if (scan_current_interval_microseconds_ > scan_max_interval_microseconds_) {
            scan_current_interval_microseconds_ = scan_max_interval_microseconds_;
        }
    }
}

// Static event handler functions
void WifiStation::WifiEventHandler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    auto* this_ = static_cast<WifiStation*>(arg);
    if (event_id == WIFI_EVENT_STA_START) {
        this_->StartScan();
        if (this_->on_scan_begin_) {
            this_->on_scan_begin_();
        }
    } else if (event_id == WIFI_EVENT_SCAN_DONE) {
        xEventGroupSetBits(this_->event_group_, WIFI_EVENT_SCAN_DONE_BIT);
        this_->HandleScanResult();
    } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(this_->event_group_, WIFI_EVENT_CONNECTED);
        
        // Notify disconnected callback only once when transitioning from connected to disconnected
        bool was_connected = this_->was_connected_;
        this_->was_connected_ = false;
        wifi_event_sta_disconnected_t* event = static_cast<wifi_event_sta_disconnected_t*>(event_data);
        ESP_LOGI(TAG, "WiFi disconnected, reason: %d", event->reason);
        if (was_connected && this_->on_disconnected_) {
            this_->on_disconnected_(event->reason);
        }
        
        if (this_->switching_ssid_.exchange(false)) {
            if (!this_->connect_queue_.empty()) {
                this_->StartConnect();
                return;
            }
        }

        if (this_->reconnect_count_ < MAX_RECONNECT_COUNT) {
            esp_wifi_connect();
            this_->reconnect_count_++;
            ESP_LOGI(TAG, "Reconnecting %s (attempt %d / %d)", this_->ssid_.c_str(), this_->reconnect_count_, MAX_RECONNECT_COUNT);
            return;
        }

        if (!this_->preferred_ssid_.empty() && this_->ssid_ == this_->preferred_ssid_) {
            const std::string failed = this_->preferred_ssid_;
            this_->preferred_ssid_.clear();
            this_->pending_save_new_ = false;
            this_->pending_new_ssid_.clear();
            this_->pending_new_password_.clear();
            if (this_->on_connect_failed_) {
                this_->on_connect_failed_(failed);
            }
        }

        if (!this_->connect_queue_.empty()) {
            this_->StartConnect();
            return;
        }
        
        ESP_LOGI(TAG, "No more AP to connect, next scan in %d seconds", 
                 this_->scan_current_interval_microseconds_ / 1000 / 1000);
        esp_timer_start_once(this_->timer_handle_, this_->scan_current_interval_microseconds_);
        this_->UpdateScanInterval();
    } else if (event_id == WIFI_EVENT_STA_CONNECTED) {
    }
}

void WifiStation::IpEventHandler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    auto* this_ = static_cast<WifiStation*>(arg);
    auto* event = static_cast<ip_event_got_ip_t*>(event_data);

    char ip_address[16];
    esp_ip4addr_ntoa(&event->ip_info.ip, ip_address, sizeof(ip_address));
    this_->ip_address_ = ip_address;
    ESP_LOGI(TAG, "Got IP: %s", this_->ip_address_.c_str());
    
    xEventGroupSetBits(this_->event_group_, WIFI_EVENT_CONNECTED);
    this_->was_connected_ = true;  // Mark as connected for disconnect notification
    if (this_->on_connected_) {
        this_->on_connected_(this_->ssid_);
    }
    this_->connect_queue_.clear();
    this_->preferred_ssid_.clear();
    this_->switching_ssid_.store(false);
    this_->reconnect_count_ = 0;
    this_->use_saved_channels_scan_ = true;

    wifi_ap_record_t ap_info;
    uint8_t connected_channel = 0;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        connected_channel = ap_info.primary;
    }
    if (this_->pending_save_new_ && this_->ssid_ == this_->pending_new_ssid_) {
        SsidManager::GetInstance().AddSsid(this_->pending_new_ssid_, this_->pending_new_password_,
                                           connected_channel);
        this_->pending_save_new_ = false;
        this_->pending_new_ssid_.clear();
        this_->pending_new_password_.clear();
    } else if (connected_channel != 0) {
        SsidManager::GetInstance().UpdateSsidChannel(this_->ssid_, connected_channel);
    }

    // Reset scan interval to minimum for fast reconnect if disconnected later
    this_->scan_current_interval_microseconds_ = this_->scan_min_interval_microseconds_;
}
