#pragma once
// PodOne Round-Screen (466x466) Lightweight Wi-Fi Switching & QR Provisioning UI.
// Renders as native LVGL 9 overlays above EyeDisplay:
//   - Shade: Pull-down status shade with tappable Wi-Fi hero card + quick controls
//   - OfflineBar: Floating recovery pills beneath Sad eyes when offline
//   - List: 3-row circular-safe Wi-Fi list (connected / saved one-tap / nearby)
//   - Qr: High-contrast WIFI: QR code replacing scrolling plain text + manual toggle + cancel
//   - Connecting / Success / Error: Expressive eye-synced connection feedback

#include <lvgl.h>
#include <material_symbols.h>
#include <ssid_manager.h>
#include <wifi_manager.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

LV_FONT_DECLARE(font_material_symbols_30_4);
LV_FONT_DECLARE(lv_font_montserrat_14);
LV_FONT_DECLARE(lv_font_montserrat_20);

extern "C" {
bool qrcodegen_encodeText(const char* text, uint8_t tempBuffer[], uint8_t qrcode[],
                          int ecl, int minVersion, int maxVersion, int mask, bool boostEcl);
int qrcodegen_getSize(const uint8_t qrcode[]);
bool qrcodegen_getModule(const uint8_t qrcode[], int x, int y);
}

namespace podone {

struct WifiListItem {
    std::string ssid;
    int8_t rssi = -100;
    uint8_t channel = 0;
    bool connected = false;
    bool saved = false;
    bool open = false;
    bool in_range = false;
};

struct WifiShadeInfo {
    std::string ssid;
    bool connected = false;
    int rssi = 0;
    int battery_pct = 100;
    bool charging = false;
    bool muted = false;
    int volume_pct = 70;
    int brightness_pct = 100;
};

class PodoneWifiUi {
public:
    enum class View : uint8_t {
        None = 0,
        OfflineBar,
        Shade,
        List,
        Method,
        Keypad,
        Qr,
        Connecting,
        Success,
        Error,
    };

    struct Callbacks {
        std::function<void()> on_close;
        std::function<void()> on_scan_request;
        std::function<void(const std::string& ssid)> on_select_saved;
        std::function<void(const std::string& ssid, uint8_t channel)> on_connect_open;
        std::function<void(const std::string& ssid, const std::string& password, uint8_t channel)>
            on_connect_password;
        std::function<void(const std::string& prefill_ssid)> on_start_qr;
        std::function<void()> on_cancel_config;
        std::function<void()> on_retry;
        std::function<void()> on_volume_step;
        std::function<void()> on_brightness_step;
        std::function<void()> on_mute_toggle;
        std::function<WifiShadeInfo()> get_shade_info;
    };

    void Setup(lv_obj_t* parent, int screen_size, Callbacks callbacks, bool round = true,
               bool has_touch = true) {
        Setup(parent, screen_size, screen_size, std::move(callbacks), round, has_touch);
    }

    void Setup(lv_obj_t* parent, int screen_w, int screen_h, Callbacks callbacks,
               bool round = true, bool has_touch = true) {
        parent_ = parent;
        size_ = screen_w;
        height_ = screen_h;
        round_ = round;
        has_touch_ = has_touch;
        cb_ = std::move(callbacks);

        if (has_touch_) {
            BuildShade();
            BuildList();
            BuildMethod();
            BuildKeypad();
        }
        BuildOfflineBar();
        BuildQr();
        BuildFeedback();
        HideAll();
    }

    View CurrentView() const { return view_; }
    bool IsOpen() const { return view_ != View::None; }
    bool IsFullScreen() const {
        return view_ == View::Shade || view_ == View::List || view_ == View::Method ||
               view_ == View::Keypad || view_ == View::Qr;
    }
    bool IsBottomOverlay() const {
        return view_ == View::OfflineBar || view_ == View::Connecting ||
               view_ == View::Success || view_ == View::Error;
    }
    const std::string& TargetSsid() const { return target_ssid_; }

    void Close() {
        HideAll();
        view_ = View::None;
        if (cb_.on_close) {
            cb_.on_close();
        }
    }

    void OpenShade() {
        HideAll();
        view_ = View::Shade;
        RefreshShade();
        if (shade_root_) {
            lv_obj_remove_flag(shade_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(shade_root_);
        }
    }

    void RefreshShade() {
        if (!shade_root_ || !cb_.get_shade_info) {
            return;
        }
        const WifiShadeInfo info = cb_.get_shade_info();

        char bat_buf[24];
        snprintf(bat_buf, sizeof(bat_buf), "%s %d%%",
                 info.charging ? MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_BOLT
                               : MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_5,
                 info.battery_pct);
        lv_label_set_text(shade_bat_ico_,
                          info.charging ? MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_BOLT
                                        : MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_FULL);
        snprintf(bat_buf, sizeof(bat_buf), "%d%%", info.battery_pct);
        lv_label_set_text(shade_bat_pct_, bat_buf);
        const lv_color_t bat_col =
            info.charging ? Hex(0x4ade80)
                          : (info.battery_pct <= 20 ? Hex(0xf87171) : Hex(0x34d399));
        lv_obj_set_style_text_color(shade_bat_ico_, bat_col, 0);
        lv_obj_set_style_text_color(shade_bat_pct_, bat_col, 0);

        // Hero Wi-Fi card
        if (info.connected && !info.ssid.empty()) {
            lv_obj_set_style_border_color(shade_wifi_card_, Hex(0x38bdf8), 0);
            lv_obj_set_style_bg_color(shade_wifi_ico_bg_, Hex(0x0c2d48), 0);
            lv_obj_set_style_text_color(shade_wifi_ico_, Hex(0x38bdf8), 0);
            lv_label_set_text(shade_wifi_ico_, SignalIcon(info.rssi));
            lv_label_set_text(shade_wifi_ssid_, info.ssid.c_str());
            char rssi_buf[32];
            snprintf(rssi_buf, sizeof(rssi_buf), "%d dBm", info.rssi);
            lv_label_set_text(shade_wifi_sub_, rssi_buf);
            lv_obj_set_style_text_color(shade_wifi_arrow_, Hex(0x38bdf8), 0);
        } else {
            lv_obj_set_style_border_color(shade_wifi_card_, Hex(0xf87171), 0);
            lv_obj_set_style_bg_color(shade_wifi_ico_bg_, Hex(0x3b1620), 0);
            lv_obj_set_style_text_color(shade_wifi_ico_, Hex(0xf87171), 0);
            lv_label_set_text(shade_wifi_ico_, MATERIAL_SYMBOLS_WIFI_OFF);
            lv_label_set_text(shade_wifi_ssid_, "未连接");
            lv_label_set_text(shade_wifi_sub_, "Tap to select");
            lv_obj_set_style_text_color(shade_wifi_arrow_, Hex(0xf87171), 0);
        }

        char vbuf[16];
        snprintf(vbuf, sizeof(vbuf), "%d%%", info.volume_pct);
        lv_label_set_text(shade_vol_lbl_, vbuf);
        lv_label_set_text(shade_vol_ico_,
                          info.volume_pct == 0 ? MATERIAL_SYMBOLS_VOLUME_OFF
                                               : MATERIAL_SYMBOLS_VOLUME_UP);

        char bbuf[16];
        snprintf(bbuf, sizeof(bbuf), "%d%%", info.brightness_pct);
        lv_label_set_text(shade_bright_lbl_, bbuf);

        lv_label_set_text(shade_mute_ico_,
                          info.muted ? MATERIAL_SYMBOLS_MIC_OFF : MATERIAL_SYMBOLS_MIC);
        lv_obj_set_style_border_color(shade_mute_btn_,
                                      info.muted ? Hex(0xf87171) : Hex(0x2b3850), 0);
        lv_obj_set_style_bg_color(shade_mute_btn_,
                                  info.muted ? Hex(0x3b1620) : Hex(0x161f30), 0);
        lv_obj_set_style_text_color(shade_mute_ico_,
                                    info.muted ? Hex(0xf87171) : Hex(0xe2e8f0), 0);
    }

    void ShowOfflineBar() {
        if (view_ == View::OfflineBar) {
            return;
        }
        HideAll();
        view_ = View::OfflineBar;
        if (offline_root_) {
            lv_obj_remove_flag(offline_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(offline_root_);
        }
    }

    void OpenList(bool trigger_scan = true) {
        HideAll();
        view_ = View::List;
        scanning_ = trigger_scan;
        PopulateList(WifiManager::GetInstance().GetLastScanEntries());
        if (list_root_) {
            lv_obj_remove_flag(list_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(list_root_);
        }
        if (trigger_scan && cb_.on_scan_request) {
            cb_.on_scan_request();
        }
    }

    void UpdateScanResults(const std::vector<WifiScanEntry>& entries) {
        scanning_ = false;
        if (view_ == View::List) {
            PopulateList(entries);
        }
    }

    void OpenMethod(const std::string& ssid, uint8_t channel) {
        HideAll();
        view_ = View::Method;
        target_ssid_ = ssid;
        target_channel_ = channel;
        if (method_ssid_lbl_) {
            lv_label_set_text(method_ssid_lbl_, ssid.c_str());
        }
        if (method_root_) {
            lv_obj_remove_flag(method_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(method_root_);
        }
    }

    void OpenKeypad(const std::string& ssid, uint8_t channel) {
        HideAll();
        view_ = View::Keypad;
        target_ssid_ = ssid;
        target_channel_ = channel;
        kp_pw_.clear();
        kp_show_plain_ = false;
        kp_page_ = KpPage::Num;
        if (kp_ssid_lbl_) {
            lv_label_set_text(kp_ssid_lbl_, ssid.c_str());
        }
        RefreshKeypad();
        if (kp_root_) {
            lv_obj_remove_flag(kp_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(kp_root_);
        }
    }

    void ShowQr(const std::string& ap_ssid, const std::string& prefill_ssid, bool can_cancel) {
        HideAll();
        view_ = View::Qr;
        ap_ssid_ = ap_ssid.empty() ? "Podone" : ap_ssid;
        target_ssid_ = prefill_ssid;
        qr_manual_ = false;
        qr_joined_ = false;
        UpdateQrContent(can_cancel);
        if (qr_root_) {
            lv_obj_remove_flag(qr_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(qr_root_);
        }
    }

    void UpdateQrState(const std::string& ap_ssid, int client_count, bool can_cancel) {
        if (view_ != View::Qr) {
            return;
        }
        const bool joined = client_count > 0;
        const bool ap_changed = !ap_ssid.empty() && ap_ssid != ap_ssid_;
        if (ap_changed) {
            ap_ssid_ = ap_ssid;
            UpdateQrContent(can_cancel);
        }
        if (joined != qr_joined_) {
            qr_joined_ = joined;
            RefreshQrBadge();
        }
    }

    void ShowConnecting(const std::string& ssid) {
        HideAll();
        view_ = View::Connecting;
        target_ssid_ = ssid;
        lv_label_set_text(fb_title_, "正在连接");
        lv_obj_set_style_text_color(fb_title_, Hex(0xf8fafc), 0);
        lv_label_set_text(fb_sub_, ssid.c_str());
        if (fb_btn_primary_) {
            if (has_touch_) {
                lv_obj_remove_flag(fb_btn_primary_, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(fb_btn_primary_lbl_, "取消");
                lv_obj_set_style_bg_color(fb_btn_primary_, Hex(0x1e293b), 0);
                lv_obj_set_style_text_color(fb_btn_primary_lbl_, Hex(0xe2e8f0), 0);
            } else {
                lv_obj_add_flag(fb_btn_primary_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (fb_btn_secondary_) {
            lv_obj_add_flag(fb_btn_secondary_, LV_OBJ_FLAG_HIDDEN);
        }
        if (fb_root_) {
            lv_obj_remove_flag(fb_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(fb_root_);
        }
    }

    void ShowSuccess(const std::string& ssid) {
        HideAll();
        view_ = View::Success;
        target_ssid_ = ssid;
        lv_label_set_text(fb_title_, "已连接");
        lv_obj_set_style_text_color(fb_title_, Hex(0x34d399), 0);
        lv_label_set_text(fb_sub_, ssid.c_str());
        if (fb_btn_primary_) {
            lv_obj_add_flag(fb_btn_primary_, LV_OBJ_FLAG_HIDDEN);
        }
        if (fb_btn_secondary_) {
            lv_obj_add_flag(fb_btn_secondary_, LV_OBJ_FLAG_HIDDEN);
        }
        if (fb_root_) {
            lv_obj_remove_flag(fb_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(fb_root_);
        }
    }

    void ShowError(const std::string& ssid) {
        HideAll();
        view_ = View::Error;
        target_ssid_ = ssid;
        lv_label_set_text(fb_title_, last_connect_from_keypad_ ? "密码错误" : "连接失败");
        lv_obj_set_style_text_color(fb_title_, Hex(0xf87171), 0);
        lv_label_set_text(fb_sub_, ssid.c_str());

        if (fb_btn_primary_) {
            if (has_touch_) {
                lv_obj_remove_flag(fb_btn_primary_, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(fb_btn_primary_lbl_, last_connect_from_keypad_ ? "重输密码" : "重试");
                lv_obj_set_style_bg_color(fb_btn_primary_, Hex(0x38bdf8), 0);
                lv_obj_set_style_text_color(fb_btn_primary_lbl_, Hex(0x020617), 0);
            } else {
                lv_obj_add_flag(fb_btn_primary_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (fb_btn_secondary_) {
            if (has_touch_) {
                lv_obj_remove_flag(fb_btn_secondary_, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(fb_btn_secondary_lbl_, "换网络");
            } else {
                lv_obj_add_flag(fb_btn_secondary_, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (fb_root_) {
            lv_obj_remove_flag(fb_root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(fb_root_);
        }
    }

private:
    enum class KpPage : uint8_t { Num = 0, Low1, Low2, Low3, Up1, Up2, Up3, Sym1, Sym2 };

    bool Compact() const { return size_ < 320; }

    lv_obj_t* parent_ = nullptr;
    int size_ = 466;
    int height_ = 466;
    bool round_ = true;
    bool has_touch_ = true;
    Callbacks cb_;
    View view_ = View::None;
    bool scanning_ = false;
    bool qr_manual_ = false;
    bool qr_joined_ = false;
    bool last_connect_from_keypad_ = false;
    std::string ap_ssid_;
    std::string target_ssid_;
    uint8_t target_channel_ = 0;
    std::vector<WifiListItem> items_;

    // Method & Keypad state
    lv_obj_t* method_root_ = nullptr;
    lv_obj_t* method_ssid_lbl_ = nullptr;
    lv_obj_t* kp_root_ = nullptr;
    lv_obj_t* kp_ssid_lbl_ = nullptr;
    lv_obj_t* kp_val_lbl_ = nullptr;
    lv_obj_t* kp_go_btn_ = nullptr;
    lv_obj_t* kp_go_lbl_ = nullptr;
    lv_obj_t* kp_keys_[12]{};
    lv_obj_t* kp_key_lbls_[12]{};
    std::string kp_pw_;
    bool kp_show_plain_ = false;
    KpPage kp_page_ = KpPage::Num;

    // Shade widgets
    lv_obj_t* shade_root_ = nullptr;
    lv_obj_t* shade_bat_ico_ = nullptr;
    lv_obj_t* shade_bat_pct_ = nullptr;
    lv_obj_t* shade_wifi_card_ = nullptr;
    lv_obj_t* shade_wifi_ico_bg_ = nullptr;
    lv_obj_t* shade_wifi_ico_ = nullptr;
    lv_obj_t* shade_wifi_ssid_ = nullptr;
    lv_obj_t* shade_wifi_sub_ = nullptr;
    lv_obj_t* shade_wifi_arrow_ = nullptr;
    lv_obj_t* shade_vol_ico_ = nullptr;
    lv_obj_t* shade_vol_lbl_ = nullptr;
    lv_obj_t* shade_bright_lbl_ = nullptr;
    lv_obj_t* shade_mute_btn_ = nullptr;
    lv_obj_t* shade_mute_ico_ = nullptr;

    // Offline recovery bar widgets
    lv_obj_t* offline_root_ = nullptr;

    // List widgets
    lv_obj_t* list_root_ = nullptr;
    lv_obj_t* list_scroll_ = nullptr;

    // QR widgets
    lv_obj_t* qr_root_ = nullptr;
    lv_obj_t* qr_badge_ = nullptr;
    lv_obj_t* qr_badge_lbl_ = nullptr;
    lv_obj_t* qr_target_lbl_ = nullptr;
    lv_obj_t* qr_card_ = nullptr;
    lv_obj_t* qr_manual_box_ = nullptr;
    lv_obj_t* qr_manual_ssid_ = nullptr;
    lv_obj_t* qr_ap_hint_ = nullptr;
    lv_obj_t* qr_cancel_btn_ = nullptr;
    static constexpr int kQrMaxVer = 6;
    static constexpr size_t kQrBufLen = (((kQrMaxVer * 4 + 17) * (kQrMaxVer * 4 + 17) + 7) / 8 + 1);
    uint8_t qr_buf_[kQrBufLen]{};
    int qr_modules_ = 0;

    // Feedback widgets
    lv_obj_t* fb_root_ = nullptr;
    lv_obj_t* fb_title_ = nullptr;
    lv_obj_t* fb_sub_ = nullptr;
    lv_obj_t* fb_btn_primary_ = nullptr;
    lv_obj_t* fb_btn_primary_lbl_ = nullptr;
    lv_obj_t* fb_btn_secondary_ = nullptr;
    lv_obj_t* fb_btn_secondary_lbl_ = nullptr;

    static lv_color_t Hex(uint32_t rgb) { return lv_color_hex(rgb); }

    static const char* SignalIcon(int rssi) {
        if (rssi >= -62) {
            return MATERIAL_SYMBOLS_WIFI;
        }
        if (rssi >= -74) {
            return MATERIAL_SYMBOLS_WIFI_2_BAR;
        }
        return MATERIAL_SYMBOLS_WIFI_1_BAR;
    }

    static std::string EscapeWifiQrField(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 4);
        for (char c : s) {
            if (c == '\\' || c == ';' || c == ',' || c == '"' || c == ':') {
                out.push_back('\\');
            }
            out.push_back(c);
        }
        return out;
    }

    lv_obj_t* MakeFullCircleContainer() {
        lv_obj_t* root = lv_obj_create(parent_);
        lv_obj_remove_style_all(root);
        lv_obj_set_size(root, size_, height_);
        lv_obj_align(root, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_color(root, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(root, round_ ? LV_RADIUS_CIRCLE : 0, 0);
        lv_obj_set_style_clip_corner(root, true, 0);
        lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
        return root;
    }

    lv_obj_t* MakeRoundIconBtn(lv_obj_t* parent, const char* symbol, int d,
                               lv_event_cb_t cb) {
        lv_obj_t* btn = lv_obj_create(parent);
        lv_obj_remove_style_all(btn);
        lv_obj_set_size(btn, d, d);
        lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(btn, Hex(0x161f30), 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btn, 2, 0);
        lv_obj_set_style_border_color(btn, Hex(0x2b3850), 0);
        lv_obj_set_style_bg_color(btn, Hex(0x24344d), LV_STATE_PRESSED);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* lbl = lv_label_create(btn);
        lv_obj_set_style_text_font(lbl, &font_material_symbols_30_4, 0);
        lv_obj_set_style_text_color(lbl, Hex(0xe2e8f0), 0);
        lv_label_set_text(lbl, symbol);
        lv_obj_center(lbl);

        if (cb) {
            lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, this);
        }
        return btn;
    }

    lv_obj_t* MakePillBtn(lv_obj_t* parent, const char* text, int w, int h,
                          lv_color_t bg, lv_color_t border, lv_color_t fg,
                          lv_event_cb_t cb, lv_obj_t** out_label = nullptr) {
        lv_obj_t* btn = lv_obj_create(parent);
        lv_obj_remove_style_all(btn);
        lv_obj_set_size(btn, w, h);
        lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(btn, bg, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btn, 2, 0);
        lv_obj_set_style_border_color(btn, border, 0);
        lv_obj_set_style_opa(btn, LV_OPA_80, LV_STATE_PRESSED);
        lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* lbl = lv_label_create(btn);
        lv_obj_set_style_text_color(lbl, fg, 0);
        lv_label_set_text(lbl, text);
        lv_obj_center(lbl);
        if (out_label) {
            *out_label = lbl;
        }
        if (cb) {
            lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, this);
        }
        return btn;
    }

    void HideAll() {
        for (auto* obj : {shade_root_, offline_root_, list_root_, method_root_, kp_root_,
                          qr_root_, fb_root_}) {
            if (obj) {
                lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    // ==================== 1. Pull-Down Status Shade ====================
    void BuildShade() {
        shade_root_ = MakeFullCircleContainer();

        // Top battery row
        lv_obj_t* top_row = lv_obj_create(shade_root_);
        lv_obj_remove_style_all(top_row);
        lv_obj_set_size(top_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(top_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(top_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(top_row, 6, 0);
        lv_obj_align(top_row, LV_ALIGN_TOP_MID, 0, 44);

        shade_bat_ico_ = lv_label_create(top_row);
        lv_obj_set_style_text_font(shade_bat_ico_, &font_material_symbols_30_4, 0);
        lv_obj_set_style_text_color(shade_bat_ico_, Hex(0x34d399), 0);
        lv_label_set_text(shade_bat_ico_, MATERIAL_SYMBOLS_BATTERY_ANDROID_FRAME_FULL);

        shade_bat_pct_ = lv_label_create(top_row);
        lv_obj_set_style_text_font(shade_bat_pct_, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(shade_bat_pct_, Hex(0x34d399), 0);
        lv_label_set_text(shade_bat_pct_, "100%");

        // Hero Wi-Fi Card
        shade_wifi_card_ = lv_obj_create(shade_root_);
        lv_obj_remove_style_all(shade_wifi_card_);
        lv_obj_set_size(shade_wifi_card_, 360, 102);
        lv_obj_align(shade_wifi_card_, LV_ALIGN_TOP_MID, 0, 108);
        lv_obj_set_style_radius(shade_wifi_card_, 28, 0);
        lv_obj_set_style_bg_color(shade_wifi_card_, Hex(0x111a2c), 0);
        lv_obj_set_style_bg_opa(shade_wifi_card_, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(shade_wifi_card_, Hex(0x1a2842), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(shade_wifi_card_, 2, 0);
        lv_obj_set_style_border_color(shade_wifi_card_, Hex(0x38bdf8), 0);
        lv_obj_set_style_pad_hor(shade_wifi_card_, 16, 0);
        lv_obj_set_style_pad_column(shade_wifi_card_, 14, 0);
        lv_obj_set_flex_flow(shade_wifi_card_, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(shade_wifi_card_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_add_flag(shade_wifi_card_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(shade_wifi_card_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(
            shade_wifi_card_,
            [](lv_event_t* e) {
                static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->OpenList(true);
            },
            LV_EVENT_CLICKED, this);

        shade_wifi_ico_bg_ = lv_obj_create(shade_wifi_card_);
        lv_obj_remove_style_all(shade_wifi_ico_bg_);
        lv_obj_set_size(shade_wifi_ico_bg_, 54, 54);
        lv_obj_set_style_radius(shade_wifi_ico_bg_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(shade_wifi_ico_bg_, Hex(0x0c2d48), 0);
        lv_obj_set_style_bg_opa(shade_wifi_ico_bg_, LV_OPA_COVER, 0);
        lv_obj_remove_flag(shade_wifi_ico_bg_, LV_OBJ_FLAG_CLICKABLE);

        shade_wifi_ico_ = lv_label_create(shade_wifi_ico_bg_);
        lv_obj_set_style_text_font(shade_wifi_ico_, &font_material_symbols_30_4, 0);
        lv_obj_set_style_text_color(shade_wifi_ico_, Hex(0x38bdf8), 0);
        lv_label_set_text(shade_wifi_ico_, MATERIAL_SYMBOLS_WIFI);
        lv_obj_center(shade_wifi_ico_);

        lv_obj_t* info_col = lv_obj_create(shade_wifi_card_);
        lv_obj_remove_style_all(info_col);
        lv_obj_set_height(info_col, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(info_col, 1);
        lv_obj_set_flex_flow(info_col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(info_col, 2, 0);
        lv_obj_remove_flag(info_col, LV_OBJ_FLAG_CLICKABLE);

        shade_wifi_ssid_ = lv_label_create(info_col);
        lv_obj_set_width(shade_wifi_ssid_, LV_PCT(100));
        lv_label_set_long_mode(shade_wifi_ssid_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(shade_wifi_ssid_, Hex(0xf8fafc), 0);
        lv_label_set_text(shade_wifi_ssid_, "Wi-Fi");

        shade_wifi_sub_ = lv_label_create(info_col);
        lv_obj_set_style_text_font(shade_wifi_sub_, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(shade_wifi_sub_, Hex(0x94a3b8), 0);
        lv_label_set_text(shade_wifi_sub_, "Tap to switch");

        shade_wifi_arrow_ = lv_label_create(shade_wifi_card_);
        lv_obj_set_style_text_font(shade_wifi_arrow_, &font_material_symbols_30_4, 0);
        lv_obj_set_style_text_color(shade_wifi_arrow_, Hex(0x38bdf8), 0);
        lv_label_set_text(shade_wifi_arrow_, MATERIAL_SYMBOLS_KEYBOARD_ARROW_RIGHT);

        // Quick Controls Row (Volume / Brightness / Mute)
        lv_obj_t* qrow = lv_obj_create(shade_root_);
        lv_obj_remove_style_all(qrow);
        lv_obj_set_size(qrow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(qrow, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(qrow, 20, 0);
        lv_obj_align(qrow, LV_ALIGN_TOP_MID, 0, 238);

        auto make_quick_circle = [&](const char* icon, const char* sub, lv_color_t ico_col,
                                     lv_event_cb_t cb, lv_obj_t** out_ico, lv_obj_t** out_sub) {
            lv_obj_t* b = lv_obj_create(qrow);
            lv_obj_remove_style_all(b);
            lv_obj_set_size(b, 92, 92);
            lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(b, Hex(0x161f30), 0);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(b, Hex(0x23314a), LV_STATE_PRESSED);
            lv_obj_set_style_border_width(b, 2, 0);
            lv_obj_set_style_border_color(b, Hex(0x2b3850), 0);
            lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                                  LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(b, 2, 0);
            lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t* ic = lv_label_create(b);
            lv_obj_set_style_text_font(ic, &font_material_symbols_30_4, 0);
            lv_obj_set_style_text_color(ic, ico_col, 0);
            lv_label_set_text(ic, icon);
            if (out_ico) {
                *out_ico = ic;
            }
            if (sub && sub[0] != '\0') {
                lv_obj_t* sl = lv_label_create(b);
                lv_obj_set_style_text_font(sl, &lv_font_montserrat_20, 0);
                lv_obj_set_style_text_color(sl, Hex(0x94a3b8), 0);
                lv_label_set_text(sl, sub);
                if (out_sub) {
                    *out_sub = sl;
                }
            }
            lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, this);
            return b;
        };

        make_quick_circle(
            MATERIAL_SYMBOLS_VOLUME_UP, "70%", Hex(0x38bdf8),
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (self->cb_.on_volume_step) {
                    self->cb_.on_volume_step();
                }
                self->RefreshShade();
            },
            &shade_vol_ico_, &shade_vol_lbl_);

        make_quick_circle(
            MATERIAL_SYMBOLS_BRIGHTNESS_6, "100%", Hex(0xfacc15),
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (self->cb_.on_brightness_step) {
                    self->cb_.on_brightness_step();
                }
                self->RefreshShade();
            },
            nullptr, &shade_bright_lbl_);

        shade_mute_btn_ = make_quick_circle(
            MATERIAL_SYMBOLS_MIC, "", Hex(0xe2e8f0),
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (self->cb_.on_mute_toggle) {
                    self->cb_.on_mute_toggle();
                }
                self->RefreshShade();
            },
            &shade_mute_ico_, nullptr);

        // Bottom dismiss pill
        lv_obj_t* close_btn = MakePillBtn(
            shade_root_, "收起", 150, 52, Hex(0x111827), Hex(0x2b3850), Hex(0x94a3b8),
            [](lv_event_t* e) {
                static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->Close();
            });
        lv_obj_align(close_btn, LV_ALIGN_BOTTOM_MID, 0, -34);
    }

    // ==================== 2. Offline Recovery Bar ====================
    void BuildOfflineBar() {
        offline_root_ = lv_obj_create(parent_);
        lv_obj_remove_style_all(offline_root_);
        if (Compact()) {
            const bool tall = height_ >= 280;
            lv_obj_set_size(offline_root_, size_ - 16, tall ? 144 : 108);
            lv_obj_align(offline_root_, LV_ALIGN_BOTTOM_MID, 0, tall ? -16 : -10);
            lv_obj_set_flex_flow(offline_root_, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(offline_root_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                                  LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(offline_root_, 8, 0);
            lv_obj_remove_flag(offline_root_, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t* lbl = lv_label_create(offline_root_);
            lv_obj_set_style_text_color(lbl, Hex(0xfca5a5), 0);
            lv_label_set_text(lbl, "网络未连接");

            lv_obj_t* hint = lv_label_create(offline_root_);
            lv_obj_set_style_text_color(hint, Hex(0x94a3b8), 0);
            lv_label_set_text(hint, "长按 BOOT 重新配网");
            return;
        }
        lv_obj_set_size(offline_root_, 396, 176);
        lv_obj_align(offline_root_, LV_ALIGN_BOTTOM_MID, 0, -34);
        lv_obj_set_flex_flow(offline_root_, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(offline_root_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(offline_root_, 14, 0);
        lv_obj_remove_flag(offline_root_, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* lbl = lv_label_create(offline_root_);
        lv_obj_set_style_text_color(lbl, Hex(0xfca5a5), 0);
        lv_label_set_text(lbl, "网络未连接");

        lv_obj_t* row = lv_obj_create(offline_root_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 14, 0);

        MakePillBtn(
            row, "选择 Wi-Fi", 206, 58, Hex(0x38bdf8), Hex(0x38bdf8), Hex(0x020617),
            [](lv_event_t* e) {
                static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->OpenList(true);
            });

        MakePillBtn(
            row, "重试", 112, 58, Hex(0x1e293b), Hex(0x334155), Hex(0xe2e8f0),
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (self->cb_.on_retry) {
                    self->cb_.on_retry();
                }
                self->ShowConnecting("Wi-Fi");
            });
    }

    // ==================== 3. Wi-Fi Network Picker ====================
    void BuildList() {
        list_root_ = MakeFullCircleContainer();

        // Top header within circular safe chord
        lv_obj_t* hdr = lv_obj_create(list_root_);
        lv_obj_remove_style_all(hdr);
        lv_obj_set_size(hdr, 316, 58);
        lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 28);
        lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);

        MakeRoundIconBtn(hdr, MATERIAL_SYMBOLS_ARROW_BACK, 52, [](lv_event_t* e) {
            static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->OpenShade();
        });

        lv_obj_t* title = lv_label_create(hdr);
        lv_obj_set_style_text_color(title, Hex(0xf8fafc), 0);
        lv_label_set_text(title, "Wi-Fi");

        MakeRoundIconBtn(hdr, MATERIAL_SYMBOLS_REFRESH, 52, [](lv_event_t* e) {
            auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
            self->scanning_ = true;
            self->PopulateList(WifiManager::GetInstance().GetLastScanEntries());
            if (self->cb_.on_scan_request) {
                self->cb_.on_scan_request();
            }
        });

        // Scrollable network list
        list_scroll_ = lv_obj_create(list_root_);
        lv_obj_remove_style_all(list_scroll_);
        lv_obj_set_size(list_scroll_, 386, 260);
        lv_obj_align(list_scroll_, LV_ALIGN_TOP_MID, 0, 96);
        lv_obj_set_flex_flow(list_scroll_, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(list_scroll_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(list_scroll_, 10, 0);
        lv_obj_set_style_pad_ver(list_scroll_, 4, 0);
        lv_obj_set_scrollbar_mode(list_scroll_, LV_SCROLLBAR_MODE_OFF);
        lv_obj_add_flag(list_scroll_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(list_scroll_, LV_DIR_VER);

        // Bottom QR direct entry button
        lv_obj_t* qr_btn = MakePillBtn(
            list_root_, "扫码配网", 210, 52, Hex(0x111a2c), Hex(0x38bdf8), Hex(0x38bdf8),
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (self->cb_.on_start_qr) {
                    self->cb_.on_start_qr("");
                }
            });
        lv_obj_align(qr_btn, LV_ALIGN_BOTTOM_MID, 0, -32);
    }

    void PopulateList(const std::vector<WifiScanEntry>& scanned) {
        if (!list_scroll_) {
            return;
        }
        lv_obj_clean(list_scroll_);
        items_.clear();

        auto& wifi = WifiManager::GetInstance();
        const std::string active_ssid = wifi.IsConnected() ? wifi.GetSsid() : "";
        const int active_rssi = wifi.IsConnected() ? wifi.GetRssi() : -100;
        const auto& saved_list = SsidManager::GetInstance().GetSsidList();

        auto is_saved = [&](const std::string& name) {
            for (const auto& s : saved_list) {
                if (s.ssid == name) {
                    return true;
                }
            }
            return false;
        };

        // 1. Add currently connected SSID first
        if (!active_ssid.empty()) {
            items_.push_back(WifiListItem{
                .ssid = active_ssid,
                .rssi = static_cast<int8_t>(active_rssi),
                .channel = static_cast<uint8_t>(wifi.GetChannel()),
                .connected = true,
                .saved = true,
                .open = false,
                .in_range = true,
            });
        }

        // 2. Add nearby saved networks (sorted by RSSI)
        for (const auto& ap : scanned) {
            if (ap.ssid.empty() || ap.ssid == active_ssid) {
                continue;
            }
            if (is_saved(ap.ssid)) {
                items_.push_back(WifiListItem{
                    .ssid = ap.ssid,
                    .rssi = ap.rssi,
                    .channel = ap.channel,
                    .connected = false,
                    .saved = true,
                    .open = (ap.authmode == WIFI_AUTH_OPEN),
                    .in_range = true,
                });
            }
        }

        // 3. Add saved networks not yet seen in scan (so user can still switch immediately)
        for (const auto& s : saved_list) {
            if (s.ssid.empty() || s.ssid == active_ssid) {
                continue;
            }
            bool already = false;
            for (const auto& it : items_) {
                if (it.ssid == s.ssid) {
                    already = true;
                    break;
                }
            }
            if (!already) {
                items_.push_back(WifiListItem{
                    .ssid = s.ssid,
                    .rssi = -70,
                    .channel = s.channel,
                    .connected = false,
                    .saved = true,
                    .open = s.password.empty(),
                    .in_range = false,
                });
            }
        }

        // 4. Add nearby unsaved networks (cap total list at 16 for crisp scrolling)
        for (const auto& ap : scanned) {
            if (items_.size() >= 16) {
                break;
            }
            if (ap.ssid.empty() || ap.ssid == active_ssid || is_saved(ap.ssid)) {
                continue;
            }
            items_.push_back(WifiListItem{
                .ssid = ap.ssid,
                .rssi = ap.rssi,
                .channel = ap.channel,
                .connected = false,
                .saved = false,
                .open = (ap.authmode == WIFI_AUTH_OPEN),
                .in_range = true,
            });
        }

        if (scanning_ && items_.empty()) {
            lv_obj_t* msg = lv_label_create(list_scroll_);
            lv_obj_set_style_text_color(msg, Hex(0x94a3b8), 0);
            lv_label_set_text(msg, "正在扫描…");
            return;
        }

        if (items_.empty()) {
            lv_obj_t* msg = lv_label_create(list_scroll_);
            lv_obj_set_style_text_color(msg, Hex(0x94a3b8), 0);
            lv_label_set_text(msg, "未发现网络");
            return;
        }

        for (size_t i = 0; i < items_.size(); ++i) {
            const auto& it = items_[i];
            lv_obj_t* row = lv_obj_create(list_scroll_);
            lv_obj_remove_style_all(row);
            lv_obj_set_size(row, 372, 74);
            lv_obj_set_style_radius(row, 24, 0);
            lv_obj_set_style_bg_color(row, it.connected ? Hex(0x0b2620) : Hex(0x111827), 0);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(row, Hex(0x1c2b45), LV_STATE_PRESSED);
            lv_obj_set_style_border_width(row, 2, 0);
            lv_obj_set_style_border_color(
                row, it.connected ? Hex(0x34d399) : (it.saved ? Hex(0x1d4b6e) : Hex(0x1f2937)), 0);
            lv_obj_set_style_pad_hor(row, 16, 0);
            lv_obj_set_style_pad_column(row, 12, 0);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                                  LV_FLEX_ALIGN_CENTER);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t* sig = lv_label_create(row);
            lv_obj_set_style_text_font(sig, &font_material_symbols_30_4, 0);
            lv_obj_set_style_text_color(
                sig, it.connected ? Hex(0x34d399) : (it.saved ? Hex(0x38bdf8) : Hex(0x94a3b8)), 0);
            lv_label_set_text(sig, it.in_range ? SignalIcon(it.rssi) : MATERIAL_SYMBOLS_WIFI_1_BAR);

            lv_obj_t* name = lv_label_create(row);
            lv_obj_set_flex_grow(name, 1);
            lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_color(name, Hex(0xf8fafc), 0);
            lv_label_set_text(name, it.ssid.c_str());

            lv_obj_t* badge = lv_label_create(row);
            lv_obj_set_style_text_font(badge, &font_material_symbols_30_4, 0);
            if (it.connected) {
                lv_obj_set_style_text_color(badge, Hex(0x34d399), 0);
                lv_label_set_text(badge, MATERIAL_SYMBOLS_CHECK);
            } else if (it.saved) {
                lv_obj_set_style_text_color(badge, Hex(0x38bdf8), 0);
                lv_label_set_text(badge, MATERIAL_SYMBOLS_STAR);
            } else if (it.open) {
                lv_obj_set_style_text_color(badge, Hex(0xa78bfa), 0);
                lv_label_set_text(badge, MATERIAL_SYMBOLS_LOCK_OPEN);
            } else {
                lv_obj_set_style_text_color(badge, Hex(0x64748b), 0);
                lv_label_set_text(badge, MATERIAL_SYMBOLS_LOCK);
            }

            lv_obj_set_user_data(row, reinterpret_cast<void*>(static_cast<uintptr_t>(i)));
            lv_obj_add_event_cb(
                row,
                [](lv_event_t* e) {
                    auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                    lv_obj_t* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
                    const size_t idx = reinterpret_cast<uintptr_t>(lv_obj_get_user_data(target));
                    self->HandleListRowClick(idx);
                },
                LV_EVENT_CLICKED, this);
        }
    }

    void HandleListRowClick(size_t idx) {
        if (idx >= items_.size()) {
            return;
        }
        const WifiListItem item = items_[idx];
        if (item.connected) {
            Close();
            return;
        }
        if (item.saved) {
            last_connect_from_keypad_ = false;
            ShowConnecting(item.ssid);
            if (cb_.on_select_saved) {
                cb_.on_select_saved(item.ssid);
            }
            return;
        }
        if (item.open) {
            last_connect_from_keypad_ = false;
            ShowConnecting(item.ssid);
            if (cb_.on_connect_open) {
                cb_.on_connect_open(item.ssid, item.channel);
            }
            return;
        }
        // Encrypted unsaved network: let user choose phone QR (fast) or 3x4 on-device keypad
        OpenMethod(item.ssid, item.channel);
    }

    // ==================== 3B. Input Method Choice ====================
    void BuildMethod() {
        method_root_ = MakeFullCircleContainer();

        lv_obj_t* hdr = lv_obj_create(method_root_);
        lv_obj_remove_style_all(hdr);
        lv_obj_set_size(hdr, 316, 58);
        lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 28);
        lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(hdr, 10, 0);

        MakeRoundIconBtn(hdr, MATERIAL_SYMBOLS_ARROW_BACK, 52, [](lv_event_t* e) {
            static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->OpenList(false);
        });

        method_ssid_lbl_ = lv_label_create(hdr);
        lv_obj_set_flex_grow(method_ssid_lbl_, 1);
        lv_label_set_long_mode(method_ssid_lbl_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(method_ssid_lbl_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(method_ssid_lbl_, Hex(0xf8fafc), 0);
        lv_label_set_text(method_ssid_lbl_, "Wi-Fi");

        lv_obj_t* spacer = lv_obj_create(hdr);
        lv_obj_remove_style_all(spacer);
        lv_obj_set_size(spacer, 52, 52);

        lv_obj_t* stack = lv_obj_create(method_root_);
        lv_obj_remove_style_all(stack);
        lv_obj_set_size(stack, 356, LV_SIZE_CONTENT);
        lv_obj_align(stack, LV_ALIGN_TOP_MID, 0, 114);
        lv_obj_set_flex_flow(stack, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(stack, 16, 0);

        auto make_method_card = [&](const char* icon, const char* title, bool primary,
                                    lv_event_cb_t cb) {
            lv_obj_t* card = lv_obj_create(stack);
            lv_obj_remove_style_all(card);
            lv_obj_set_size(card, 356, 98);
            lv_obj_set_style_radius(card, 28, 0);
            lv_obj_set_style_bg_color(card, primary ? Hex(0x0284c7) : Hex(0x131c2e), 0);
            lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
            lv_obj_set_style_opa(card, LV_OPA_80, LV_STATE_PRESSED);
            lv_obj_set_style_border_width(card, 2, 0);
            lv_obj_set_style_border_color(card, primary ? Hex(0x38bdf8) : Hex(0x2b3850), 0);
            lv_obj_set_style_pad_hor(card, 18, 0);
            lv_obj_set_style_pad_column(card, 16, 0);
            lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                                  LV_FLEX_ALIGN_CENTER);
            lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t* ico_bg = lv_obj_create(card);
            lv_obj_remove_style_all(ico_bg);
            lv_obj_set_size(ico_bg, 54, 54);
            lv_obj_set_style_radius(ico_bg, 18, 0);
            lv_obj_set_style_bg_color(ico_bg, primary ? Hex(0x0369a1) : Hex(0x1e293b), 0);
            lv_obj_set_style_bg_opa(ico_bg, LV_OPA_COVER, 0);
            lv_obj_remove_flag(ico_bg, LV_OBJ_FLAG_CLICKABLE);

            lv_obj_t* ic = lv_label_create(ico_bg);
            lv_obj_set_style_text_font(ic, &font_material_symbols_30_4, 0);
            lv_obj_set_style_text_color(ic, primary ? lv_color_white() : Hex(0x38bdf8), 0);
            lv_label_set_text(ic, icon);
            lv_obj_center(ic);

            lv_obj_t* t = lv_label_create(card);
            lv_obj_set_style_text_color(t, primary ? lv_color_white() : Hex(0xe2e8f0), 0);
            lv_label_set_text(t, title);

            lv_obj_add_event_cb(card, cb, LV_EVENT_CLICKED, this);
        };

        make_method_card(MATERIAL_SYMBOLS_PHONE, "手机扫码输入", true, [](lv_event_t* e) {
            auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
            self->last_connect_from_keypad_ = false;
            if (self->cb_.on_start_qr) {
                self->cb_.on_start_qr(self->target_ssid_);
            }
        });

        make_method_card(MATERIAL_SYMBOLS_KEY, "本机键盘输入", false, [](lv_event_t* e) {
            auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
            self->OpenKeypad(self->target_ssid_, self->target_channel_);
        });

        lv_obj_t* foot = lv_label_create(method_root_);
        lv_obj_set_style_text_font(foot, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(foot, Hex(0x64748b), 0);
        lv_label_set_text(foot, "2.4 GHz Wi-Fi");
        lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -44);
    }

    // ==================== 3C. 3x4 Paged Large Keypad ====================
    static const char* const* KeypadLabelsFor(KpPage page) {
        static constexpr const char* kNum[12]  = {"1","2","3","4","5","6","7","8","9","abc","0","#+"};
        static constexpr const char* kLow1[12] = {"a","b","c","d","e","f","g","h","i","j-r","ABC","123"};
        static constexpr const char* kLow2[12] = {"j","k","l","m","n","o","p","q","r","s-z","ABC","123"};
        static constexpr const char* kLow3[12] = {"s","t","u","v","w","x","y","z","_","a-i","ABC","123"};
        static constexpr const char* kUp1[12]  = {"A","B","C","D","E","F","G","H","I","J-R","abc","123"};
        static constexpr const char* kUp2[12]  = {"J","K","L","M","N","O","P","Q","R","S-Z","abc","123"};
        static constexpr const char* kUp3[12]  = {"S","T","U","V","W","X","Y","Z","-","A-I","abc","123"};
        static constexpr const char* kSym1[12] = {"!","@","#","$","%","&","*","_","-","+/=",".","123"};
        static constexpr const char* kSym2[12] = {"?","+","/","=","~","^","(",")",":","abc",",","123"};
        switch (page) {
            case KpPage::Num:  return kNum;
            case KpPage::Low1: return kLow1;
            case KpPage::Low2: return kLow2;
            case KpPage::Low3: return kLow3;
            case KpPage::Up1:  return kUp1;
            case KpPage::Up2:  return kUp2;
            case KpPage::Up3:  return kUp3;
            case KpPage::Sym1: return kSym1;
            case KpPage::Sym2: return kSym2;
        }
        return kNum;
    }

    static bool IsModeKey(const char* lbl) {
        return std::strcmp(lbl, "abc") == 0 || std::strcmp(lbl, "ABC") == 0 ||
               std::strcmp(lbl, "123") == 0 || std::strcmp(lbl, "#+") == 0 ||
               std::strcmp(lbl, "a-i") == 0 || std::strcmp(lbl, "j-r") == 0 ||
               std::strcmp(lbl, "s-z") == 0 || std::strcmp(lbl, "A-I") == 0 ||
               std::strcmp(lbl, "J-R") == 0 || std::strcmp(lbl, "S-Z") == 0 ||
               std::strcmp(lbl, "+/=") == 0;
    }

    void BuildKeypad() {
        kp_root_ = MakeFullCircleContainer();

        kp_ssid_lbl_ = lv_label_create(kp_root_);
        lv_obj_set_width(kp_ssid_lbl_, 236);
        lv_label_set_long_mode(kp_ssid_lbl_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(kp_ssid_lbl_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(kp_ssid_lbl_, Hex(0x94a3b8), 0);
        lv_obj_align(kp_ssid_lbl_, LV_ALIGN_TOP_MID, 0, 26);

        // Password display pill + backspace
        lv_obj_t* pill = lv_obj_create(kp_root_);
        lv_obj_remove_style_all(pill);
        lv_obj_set_size(pill, 306, 48);
        lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 72);
        lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(pill, Hex(0x111827), 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(pill, 2, 0);
        lv_obj_set_style_border_color(pill, Hex(0x38bdf8), 0);
        lv_obj_set_style_pad_left(pill, 16, 0);
        lv_obj_set_style_pad_right(pill, 6, 0);
        lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);

        kp_val_lbl_ = lv_label_create(pill);
        lv_obj_set_flex_grow(kp_val_lbl_, 1);
        lv_label_set_long_mode(kp_val_lbl_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(kp_val_lbl_, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(kp_val_lbl_, Hex(0x475569), 0);
        lv_label_set_text(kp_val_lbl_, ">= 8 chars");
        lv_obj_add_flag(kp_val_lbl_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            kp_val_lbl_,
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                self->kp_show_plain_ = !self->kp_show_plain_;
                self->RefreshKeypadDisplay();
            },
            LV_EVENT_CLICKED, this);

        lv_obj_t* del_btn = lv_obj_create(pill);
        lv_obj_remove_style_all(del_btn);
        lv_obj_set_size(del_btn, 48, 42);
        lv_obj_set_style_radius(del_btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(del_btn, Hex(0x23314a), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(del_btn, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_flag(del_btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(del_btn, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* del_lbl = lv_label_create(del_btn);
        lv_obj_set_style_text_font(del_lbl, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(del_lbl, Hex(0x94a3b8), 0);
        lv_label_set_text(del_lbl, LV_SYMBOL_BACKSPACE);
        lv_obj_center(del_lbl);
        lv_obj_add_event_cb(
            del_btn,
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (!self->kp_pw_.empty()) {
                    self->kp_pw_.pop_back();
                    self->RefreshKeypadDisplay();
                }
            },
            LV_EVENT_CLICKED, this);

        // 3x4 Large-Key Grid (330x220, each key 104x49, 8px gaps)
        lv_obj_t* grid = lv_obj_create(kp_root_);
        lv_obj_remove_style_all(grid);
        lv_obj_set_size(grid, 330, 224);
        lv_obj_align(grid, LV_ALIGN_TOP_MID, 0, 130);
        lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(grid, 8, 0);
        lv_obj_set_style_pad_column(grid, 8, 0);
        lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

        for (int i = 0; i < 12; ++i) {
            lv_obj_t* k = lv_obj_create(grid);
            lv_obj_remove_style_all(k);
            lv_obj_set_size(k, 104, 49);
            lv_obj_set_style_radius(k, 16, 0);
            lv_obj_set_style_bg_color(k, Hex(0x172033), 0);
            lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(k, Hex(0x283a5a), LV_STATE_PRESSED);
            lv_obj_set_style_border_width(k, 2, 0);
            lv_obj_set_style_border_color(k, Hex(0x28354d), 0);
            lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_remove_flag(k, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t* kl = lv_label_create(k);
            lv_obj_set_style_text_font(kl, &lv_font_montserrat_20, 0);
            lv_obj_set_style_text_color(kl, Hex(0xf8fafc), 0);
            lv_obj_center(kl);

            lv_obj_set_user_data(k, reinterpret_cast<void*>(static_cast<uintptr_t>(i)));
            lv_obj_add_event_cb(
                k,
                [](lv_event_t* e) {
                    auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                    lv_obj_t* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
                    const int idx = static_cast<int>(
                        reinterpret_cast<uintptr_t>(lv_obj_get_user_data(target)));
                    self->HandleKeypadKey(idx);
                },
                LV_EVENT_CLICKED, this);

            kp_keys_[i] = k;
            kp_key_lbls_[i] = kl;
        }

        // Bottom row: Back + Connect
        lv_obj_t* foot = lv_obj_create(kp_root_);
        lv_obj_remove_style_all(foot);
        lv_obj_set_size(foot, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(foot, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(foot, 14, 0);
        lv_obj_align(foot, LV_ALIGN_TOP_MID, 0, 364);

        MakePillBtn(foot, "返回", 122, 48, Hex(0x1e293b), Hex(0x334155), Hex(0xe2e8f0),
                    [](lv_event_t* e) {
                        auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                        self->OpenMethod(self->target_ssid_, self->target_channel_);
                    });

        kp_go_btn_ = MakePillBtn(
            foot, "连接", 136, 48, Hex(0x38bdf8), Hex(0x38bdf8), Hex(0x020617),
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (self->kp_pw_.size() < 8) {
                    return;
                }
                self->last_connect_from_keypad_ = true;
                const std::string ssid = self->target_ssid_;
                const std::string pw = self->kp_pw_;
                const uint8_t ch = self->target_channel_;
                self->ShowConnecting(ssid);
                if (self->cb_.on_connect_password) {
                    self->cb_.on_connect_password(ssid, pw, ch);
                }
            },
            &kp_go_lbl_);
    }

    void RefreshKeypadDisplay() {
        if (!kp_val_lbl_ || !kp_go_btn_ || !kp_go_lbl_) {
            return;
        }
        if (kp_pw_.empty()) {
            lv_obj_set_style_text_color(kp_val_lbl_, Hex(0x475569), 0);
            lv_label_set_text(kp_val_lbl_, ">= 8 chars");
        } else {
            lv_obj_set_style_text_color(kp_val_lbl_, Hex(0xf8fafc), 0);
            if (kp_show_plain_) {
                lv_label_set_text(kp_val_lbl_, kp_pw_.c_str());
            } else {
                std::string masked;
                masked.reserve(kp_pw_.size());
                for (size_t i = 0; i + 1 < kp_pw_.size(); ++i) {
                    masked.push_back('*');
                }
                masked.push_back(kp_pw_.back());
                lv_label_set_text(kp_val_lbl_, masked.c_str());
            }
        }
        const bool ready = kp_pw_.size() >= 8;
        lv_obj_set_style_bg_color(kp_go_btn_, ready ? Hex(0x38bdf8) : Hex(0x161f30), 0);
        lv_obj_set_style_border_color(kp_go_btn_, ready ? Hex(0x38bdf8) : Hex(0x28354d), 0);
        lv_obj_set_style_text_color(kp_go_lbl_, ready ? Hex(0x020617) : Hex(0x475569), 0);
    }

    void RefreshKeypad() {
        const char* const* labels = KeypadLabelsFor(kp_page_);
        for (int i = 0; i < 12; ++i) {
            if (!kp_keys_[i] || !kp_key_lbls_[i]) {
                continue;
            }
            const bool mode = IsModeKey(labels[i]);
            lv_label_set_text(kp_key_lbls_[i], labels[i]);
            lv_obj_set_style_bg_color(kp_keys_[i], mode ? Hex(0x1e293b) : Hex(0x172033), 0);
            lv_obj_set_style_border_color(kp_keys_[i], mode ? Hex(0x334155) : Hex(0x28354d), 0);
            lv_obj_set_style_text_color(kp_key_lbls_[i], mode ? Hex(0x38bdf8) : Hex(0xf8fafc), 0);
        }
        RefreshKeypadDisplay();
    }

    void HandleKeypadKey(int idx) {
        if (idx < 0 || idx >= 12) {
            return;
        }
        const char* lbl = KeypadLabelsFor(kp_page_)[idx];
        if (std::strcmp(lbl, "123") == 0) {
            kp_page_ = KpPage::Num;
            RefreshKeypad();
            return;
        }
        if (std::strcmp(lbl, "abc") == 0) {
            if (kp_page_ == KpPage::Up2)
                kp_page_ = KpPage::Low2;
            else if (kp_page_ == KpPage::Up3)
                kp_page_ = KpPage::Low3;
            else
                kp_page_ = KpPage::Low1;
            RefreshKeypad();
            return;
        }
        if (std::strcmp(lbl, "ABC") == 0) {
            if (kp_page_ == KpPage::Low2)
                kp_page_ = KpPage::Up2;
            else if (kp_page_ == KpPage::Low3)
                kp_page_ = KpPage::Up3;
            else
                kp_page_ = KpPage::Up1;
            RefreshKeypad();
            return;
        }
        if (std::strcmp(lbl, "a-i") == 0) { kp_page_ = KpPage::Low1; RefreshKeypad(); return; }
        if (std::strcmp(lbl, "j-r") == 0) { kp_page_ = KpPage::Low2; RefreshKeypad(); return; }
        if (std::strcmp(lbl, "s-z") == 0) { kp_page_ = KpPage::Low3; RefreshKeypad(); return; }
        if (std::strcmp(lbl, "A-I") == 0) { kp_page_ = KpPage::Up1; RefreshKeypad(); return; }
        if (std::strcmp(lbl, "J-R") == 0) { kp_page_ = KpPage::Up2; RefreshKeypad(); return; }
        if (std::strcmp(lbl, "S-Z") == 0) { kp_page_ = KpPage::Up3; RefreshKeypad(); return; }
        if (std::strcmp(lbl, "#+") == 0)  { kp_page_ = KpPage::Sym1; RefreshKeypad(); return; }
        if (std::strcmp(lbl, "+/=") == 0) { kp_page_ = KpPage::Sym2; RefreshKeypad(); return; }

        if (kp_pw_.size() < 64) {
            kp_pw_.push_back(lbl[0]);
            RefreshKeypadDisplay();
        }
    }

    // ==================== 4. QR Code Provisioning ====================
    void BuildQr() {
        qr_root_ = MakeFullCircleContainer();
        const bool compact = Compact();
        const bool tall = compact && height_ >= 280;

        qr_badge_ = lv_obj_create(qr_root_);
        lv_obj_remove_style_all(qr_badge_);
        lv_obj_set_size(qr_badge_, LV_SIZE_CONTENT, compact ? (tall ? 30 : 28) : 42);
        lv_obj_set_style_pad_hor(qr_badge_, compact ? 12 : 18, 0);
        lv_obj_set_style_radius(qr_badge_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(qr_badge_, Hex(0x1f1938), 0);
        lv_obj_set_style_bg_opa(qr_badge_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(qr_badge_, compact ? 1 : 2, 0);
        lv_obj_set_style_border_color(qr_badge_, Hex(0xa78bfa), 0);
        lv_obj_align(qr_badge_, LV_ALIGN_TOP_MID, 0, compact ? (tall ? 14 : 6) : 28);

        qr_badge_lbl_ = lv_label_create(qr_badge_);
        lv_obj_set_style_text_color(qr_badge_lbl_, Hex(0xc4b5fd), 0);
        lv_label_set_text(qr_badge_lbl_, "扫码配网");
        lv_obj_center(qr_badge_lbl_);

        qr_target_lbl_ = lv_label_create(qr_root_);
        lv_obj_set_width(qr_target_lbl_, compact ? (size_ - 20) : 280);
        lv_label_set_long_mode(qr_target_lbl_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(qr_target_lbl_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(qr_target_lbl_, Hex(0x94a3b8), 0);
        lv_obj_align(qr_target_lbl_, LV_ALIGN_TOP_MID, 0, compact ? (tall ? 48 : 36) : 74);

        // White rounded card hosting crisp vector-drawn QR code
        const int qr_sz = compact ? (tall ? 180 : 152) : 208;
        qr_card_ = lv_obj_create(qr_root_);
        lv_obj_remove_style_all(qr_card_);
        lv_obj_set_size(qr_card_, qr_sz, qr_sz);
        lv_obj_align(qr_card_, LV_ALIGN_TOP_MID, 0, compact ? (tall ? 70 : 40) : 110);
        lv_obj_set_style_radius(qr_card_, compact ? 12 : 20, 0);
        lv_obj_set_style_bg_color(qr_card_, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(qr_card_, LV_OPA_COVER, 0);
        lv_obj_add_flag(qr_card_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(qr_card_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(
            qr_card_,
            [](lv_event_t* e) {
                static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->ToggleQrManual();
            },
            LV_EVENT_CLICKED, this);
        lv_obj_add_event_cb(
            qr_card_,
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                self->DrawQrModules(lv_event_get_layer(e));
            },
            LV_EVENT_DRAW_POST, this);

        // Manual fallback card (toggled on tap if camera cannot scan)
        qr_manual_box_ = lv_obj_create(qr_root_);
        lv_obj_remove_style_all(qr_manual_box_);
        lv_obj_set_size(qr_manual_box_, compact ? (size_ - 24) : 310, compact ? 132 : 184);
        lv_obj_align(qr_manual_box_, LV_ALIGN_TOP_MID, 0, compact ? 48 : 122);
        lv_obj_set_style_radius(qr_manual_box_, compact ? 14 : 24, 0);
        lv_obj_set_style_bg_color(qr_manual_box_, Hex(0x111827), 0);
        lv_obj_set_style_bg_opa(qr_manual_box_, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(qr_manual_box_, compact ? 1 : 2, 0);
        lv_obj_set_style_border_color(qr_manual_box_, Hex(0x334155), 0);
        lv_obj_set_flex_flow(qr_manual_box_, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(qr_manual_box_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(qr_manual_box_, compact ? 6 : 10, 0);
        lv_obj_add_flag(qr_manual_box_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(qr_manual_box_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(
            qr_manual_box_,
            [](lv_event_t* e) {
                static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->ToggleQrManual();
            },
            LV_EVENT_CLICKED, this);

        lv_obj_t* m_lbl = lv_label_create(qr_manual_box_);
        lv_obj_set_style_text_color(m_lbl, Hex(0x94a3b8), 0);
        lv_label_set_text(m_lbl, "手机连接热点");

        qr_manual_ssid_ = lv_label_create(qr_manual_box_);
        lv_obj_set_style_text_color(qr_manual_ssid_, Hex(0x38bdf8), 0);
        lv_label_set_text(qr_manual_ssid_, "Podone");

        lv_obj_t* m_ip = lv_label_create(qr_manual_box_);
        lv_obj_set_style_text_font(m_ip, compact ? &lv_font_montserrat_14 : &lv_font_montserrat_20,
                                   0);
        lv_obj_set_style_text_color(m_ip, Hex(0xe2e8f0), 0);
        lv_label_set_text(m_ip, "http://192.168.4.1");

        // Bottom AP hint
        qr_ap_hint_ = lv_label_create(qr_root_);
        lv_obj_set_style_text_font(
            qr_ap_hint_, compact ? &lv_font_montserrat_14 : &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(qr_ap_hint_, Hex(0x94a3b8), 0);
        if (compact) {
            lv_obj_set_width(qr_ap_hint_, size_ - 12);
            lv_label_set_long_mode(qr_ap_hint_, LV_LABEL_LONG_SCROLL_CIRCULAR);
            lv_obj_set_style_text_align(qr_ap_hint_, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(qr_ap_hint_, LV_ALIGN_TOP_MID, 0, tall ? 264 : 198);
        } else {
            lv_obj_align(qr_ap_hint_, LV_ALIGN_TOP_MID, 0, 326);
        }
        lv_obj_add_flag(qr_ap_hint_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            qr_ap_hint_,
            [](lv_event_t* e) {
                static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->ToggleQrManual();
            },
            LV_EVENT_CLICKED, this);

        // Cancel button (touch screens only)
        if (has_touch_) {
            qr_cancel_btn_ = MakePillBtn(
                qr_root_, "取消", compact ? 100 : 148, compact ? 32 : 50, Hex(0x1e293b),
                Hex(0x334155), Hex(0xe2e8f0),
                [](lv_event_t* e) {
                    auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                    if (self->cb_.on_cancel_config) {
                        self->cb_.on_cancel_config();
                    }
                    self->Close();
                });
            lv_obj_align(qr_cancel_btn_, LV_ALIGN_BOTTOM_MID, 0, compact ? -6 : -34);
        }
    }

    void RefreshQrBadge() {
        if (!qr_badge_ || !qr_badge_lbl_) {
            return;
        }
        if (qr_joined_) {
            lv_obj_set_style_bg_color(qr_badge_, Hex(0x0b2c23), 0);
            lv_obj_set_style_border_color(qr_badge_, Hex(0x34d399), 0);
            lv_obj_set_style_text_color(qr_badge_lbl_, Hex(0x34d399), 0);
            lv_label_set_text(qr_badge_lbl_, "手机已连接");
        } else {
            lv_obj_set_style_bg_color(qr_badge_, Hex(0x1f1938), 0);
            lv_obj_set_style_border_color(qr_badge_, Hex(0xa78bfa), 0);
            lv_obj_set_style_text_color(qr_badge_lbl_, Hex(0xc4b5fd), 0);
            lv_label_set_text(qr_badge_lbl_, "扫码配网");
        }
    }

    void ToggleQrManual() {
        qr_manual_ = !qr_manual_;
        if (qr_manual_) {
            lv_obj_add_flag(qr_card_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(qr_manual_box_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(qr_card_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(qr_manual_box_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    void DrawQrModules(lv_layer_t* layer) const {
        if (qr_modules_ <= 0 || !qr_card_) {
            return;
        }
        lv_area_t box;
        lv_obj_get_coords(qr_card_, &box);
        const int32_t card_w = lv_area_get_width(&box);
        const int32_t usable = card_w - (Compact() ? 16 : 24);  // quiet zone on each side
        const int32_t scale = std::max<int32_t>(1, usable / qr_modules_);
        const int32_t qr_px = scale * qr_modules_;
        const int32_t ox = box.x1 + (card_w - qr_px) / 2;
        const int32_t oy = box.y1 + (card_w - qr_px) / 2;

        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.bg_color = Hex(0x090d16);
        dsc.bg_opa = LV_OPA_COVER;
        dsc.radius = 0;

        for (int y = 0; y < qr_modules_; ++y) {
            int x = 0;
            while (x < qr_modules_) {
                if (!qrcodegen_getModule(qr_buf_, x, y)) {
                    ++x;
                    continue;
                }
                int run = 1;
                while (x + run < qr_modules_ && qrcodegen_getModule(qr_buf_, x + run, y)) {
                    ++run;
                }
                const lv_area_t a = {ox + x * scale, oy + y * scale,
                                     ox + (x + run) * scale - 1, oy + (y + 1) * scale - 1};
                lv_draw_rect(layer, &dsc, &a);
                x += run;
            }
        }
    }

    void UpdateQrContent(bool can_cancel) {
        RefreshQrBadge();
        if (!target_ssid_.empty()) {
            std::string sub = "-> " + target_ssid_;
            lv_label_set_text(qr_target_lbl_, sub.c_str());
            lv_obj_remove_flag(qr_target_lbl_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(qr_target_lbl_, LV_OBJ_FLAG_HIDDEN);
        }

        const std::string payload = "WIFI:T:nopass;S:" + EscapeWifiQrField(ap_ssid_) + ";;";
        uint8_t temp[kQrBufLen];
        if (qrcodegen_encodeText(payload.c_str(), temp, qr_buf_, 1 /* MEDIUM */, 1, kQrMaxVer,
                                 -1 /* AUTO */, true)) {
            qr_modules_ = qrcodegen_getSize(qr_buf_);
        } else {
            qr_modules_ = 0;
        }
        if (qr_card_) {
            lv_obj_invalidate(qr_card_);
        }
        lv_label_set_text(qr_manual_ssid_, ap_ssid_.c_str());
        std::string hint = ap_ssid_ + " · 192.168.4.1";
        lv_label_set_text(qr_ap_hint_, hint.c_str());

        if (qr_manual_) {
            lv_obj_add_flag(qr_card_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(qr_manual_box_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(qr_card_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(qr_manual_box_, LV_OBJ_FLAG_HIDDEN);
        }

        if (qr_cancel_btn_) {
            if (can_cancel) {
                lv_obj_remove_flag(qr_cancel_btn_, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(qr_cancel_btn_, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    // ==================== 5. Connection Feedback ====================
    void BuildFeedback() {
        const bool compact = Compact();
        const bool tall = compact && height_ >= 280;
        fb_root_ = lv_obj_create(parent_);
        lv_obj_remove_style_all(fb_root_);
        lv_obj_set_size(fb_root_, compact ? (size_ - 16) : 396, compact ? (tall ? 148 : 108) : 188);
        lv_obj_align(fb_root_, LV_ALIGN_BOTTOM_MID, 0, compact ? (tall ? -16 : -10) : -28);
        lv_obj_set_flex_flow(fb_root_, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(fb_root_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(fb_root_, compact ? 6 : 10, 0);
        lv_obj_remove_flag(fb_root_, LV_OBJ_FLAG_SCROLLABLE);

        fb_title_ = lv_label_create(fb_root_);
        lv_obj_set_style_text_color(fb_title_, Hex(0xf8fafc), 0);
        lv_label_set_text(fb_title_, "正在连接");

        fb_sub_ = lv_label_create(fb_root_);
        lv_obj_set_width(fb_sub_, compact ? (size_ - 24) : 320);
        lv_label_set_long_mode(fb_sub_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(fb_sub_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(fb_sub_, Hex(0x94a3b8), 0);
        lv_label_set_text(fb_sub_, "");

        if (!has_touch_) {
            return;
        }

        lv_obj_t* btn_row = lv_obj_create(fb_root_);
        lv_obj_remove_style_all(btn_row);
        lv_obj_set_size(btn_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(btn_row, 14, 0);

        fb_btn_primary_ = MakePillBtn(
            btn_row, "重试", 156, 54, Hex(0x38bdf8), Hex(0x38bdf8), Hex(0x020617),
            [](lv_event_t* e) {
                auto* self = static_cast<PodoneWifiUi*>(lv_event_get_user_data(e));
                if (self->view_ == View::Connecting) {
                    self->OpenList(false);
                } else if (self->view_ == View::Error) {
                    if (self->last_connect_from_keypad_) {
                        self->OpenKeypad(self->target_ssid_, self->target_channel_);
                    } else {
                        self->ShowConnecting(self->target_ssid_);
                        if (self->cb_.on_select_saved && !self->target_ssid_.empty()) {
                            self->cb_.on_select_saved(self->target_ssid_);
                        }
                    }
                }
            },
            &fb_btn_primary_lbl_);

        fb_btn_secondary_ = MakePillBtn(
            btn_row, "换网络", 148, 54, Hex(0x1e293b), Hex(0x334155), Hex(0xe2e8f0),
            [](lv_event_t* e) {
                static_cast<PodoneWifiUi*>(lv_event_get_user_data(e))->OpenList(true);
            },
            &fb_btn_secondary_lbl_);
    }
};

}  // namespace podone
