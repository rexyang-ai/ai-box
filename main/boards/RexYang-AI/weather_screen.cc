#include "weather_screen.h"

#include <esp_log.h>
#include <esp_pm.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>

#include "application.h"
#include "backlight.h"
#include "board.h"
#include "config.h"
#include "device_state.h"
#include "display/display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "settings.h"

#define TAG "Weather"

namespace {

constexpr float kPi = 3.14159265f;

// 深色点阵桌面配色
#define COL_BG 0x05090B
#define COL_GRID 0x0E1E17
#define COL_CITY 0x8CF0BC
#define COL_TEXT 0xE8F4EE
#define COL_DIM 0x6D8479
#define COL_ACCENT 0x59D999
#define COL_SUN 0xFFC24B
#define COL_CLOUD 0xD7E6EE
#define COL_CLOUD_DIM 0x9FB4BE
#define COL_RAIN 0x5EA8FF
#define COL_SNOW 0xF2FBFF
#define COL_FOG 0xB6C6CC
#define COL_BOLT 0xFFD54A

// ---------------- 绘制原语 ----------------

void FillCircle(lv_layer_t* layer, int cx, int cy, int r, lv_color_t color) {
    if (r <= 0) {
        return;
    }
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = color;
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = LV_RADIUS_CIRCLE;
    dsc.border_width = 0;
    lv_area_t area{cx - r, cy - r, cx + r - 1, cy + r - 1};
    lv_draw_rect(layer, &dsc, &area);
}

void FillRoundRect(lv_layer_t* layer, int x1, int y1, int x2, int y2, int radius,
                   lv_color_t color) {
    if (x2 < x1 || y2 < y1) {
        return;
    }
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = color;
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = radius;
    dsc.border_width = 0;
    lv_area_t area{x1, y1, x2, y2};
    lv_draw_rect(layer, &dsc, &area);
}

void StrokeLine(lv_layer_t* layer, int x1, int y1, int x2, int y2, int width, lv_color_t color) {
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.color = color;
    dsc.width = width;
    dsc.opa = LV_OPA_COVER;
    dsc.round_start = 1;
    dsc.round_end = 1;
    dsc.p1.x = x1;
    dsc.p1.y = y1;
    dsc.p2.x = x2;
    dsc.p2.y = y2;
    lv_draw_line(layer, &dsc);
}

// ---------------- 天气图形 ----------------

void DrawSun(lv_layer_t* layer, int cx, int cy, int radius, lv_color_t color, bool rays) {
    FillCircle(layer, cx, cy, radius, color);
    if (!rays) {
        return;
    }
    const int inner = radius + 2;
    const int outer = radius + 2 + (radius * 2) / 5 + 1;
    for (int i = 0; i < 8; ++i) {
        float angle = (float)i * kPi / 4.0f;
        float cs = cosf(angle);
        float sn = sinf(angle);
        StrokeLine(layer, cx + (int)(cs * inner), cy + (int)(sn * inner),
                   cx + (int)(cs * outer), cy + (int)(sn * outer), 2, color);
    }
}

// 三个圆骑在一条圆角矩形上，形成底部平、顶部圆润的云
void DrawCloud(lv_layer_t* layer, int cx, int cy, int width, lv_color_t color) {
    int r = width / 5;
    if (r < 4) {
        r = 4;
    }
    const int bottom = cy + r + r / 3;
    FillRoundRect(layer, cx - width / 2, bottom - r, cx + width / 2, bottom, r / 2 + 1, color);
    FillCircle(layer, cx - width / 4, bottom - r - r / 4, (r * 3) / 4, color);
    FillCircle(layer, cx + width / 8, bottom - r - r / 2, r, color);
    FillCircle(layer, cx + width / 3 - 1, bottom - r - r / 5, (r * 2) / 3, color);
}

void DrawWeatherGlyph(lv_layer_t* layer, int cx, int cy, int radius, int kind) {
    const int cloud_w = radius * 11 / 8;
    const int line_w = radius >= 24 ? 2 : 1;
    const int drop_len = radius / 3;
    switch (kind) {
        case kIconSunny:
            DrawSun(layer, cx, cy, radius / 2, lv_color_hex(COL_SUN), true);
            break;
        case kIconPartly:
            DrawSun(layer, cx - radius / 3, cy - radius / 3, radius / 3, lv_color_hex(COL_SUN), true);
            DrawCloud(layer, cx + radius / 6, cy + radius / 8, cloud_w, lv_color_hex(COL_CLOUD));
            break;
        case kIconCloudy:
            DrawCloud(layer, cx - radius / 8, cy - radius / 4, cloud_w,
                      lv_color_hex(COL_CLOUD_DIM));
            DrawCloud(layer, cx + radius / 10, cy + radius / 8, cloud_w, lv_color_hex(COL_CLOUD));
            break;
        case kIconRain:
            DrawCloud(layer, cx, cy - radius / 3, cloud_w, lv_color_hex(COL_CLOUD));
            for (int i = -1; i <= 1; ++i) {
                int x = cx + i * radius / 3;
                StrokeLine(layer, x + radius / 8, cy + radius / 4, x - radius / 12,
                           cy + radius / 4 + drop_len, line_w, lv_color_hex(COL_RAIN));
            }
            break;
        case kIconSnow:
            DrawCloud(layer, cx, cy - radius / 3, cloud_w, lv_color_hex(COL_CLOUD));
            for (int i = -1; i <= 1; ++i) {
                FillCircle(layer, cx + i * radius / 3, cy + radius / 3, line_w + 1,
                           lv_color_hex(COL_SNOW));
            }
            break;
        case kIconFog:
            DrawCloud(layer, cx, cy - radius / 3, cloud_w, lv_color_hex(COL_FOG));
            StrokeLine(layer, cx - radius / 2, cy + radius / 4, cx + radius / 2, cy + radius / 4,
                       line_w, lv_color_hex(COL_FOG));
            StrokeLine(layer, cx - radius / 3, cy + radius / 2, cx + radius * 2 / 3,
                       cy + radius / 2, line_w, lv_color_hex(COL_FOG));
            break;
        case kIconThunder:
            DrawCloud(layer, cx, cy - radius / 3, cloud_w, lv_color_hex(COL_CLOUD_DIM));
            StrokeLine(layer, cx + radius / 12, cy + radius / 6, cx - radius / 10, cy + radius / 2,
                       line_w + 1, lv_color_hex(COL_BOLT));
            StrokeLine(layer, cx - radius / 10, cy + radius / 2, cx + radius / 6, cy + radius / 2,
                       line_w + 1, lv_color_hex(COL_BOLT));
            StrokeLine(layer, cx + radius / 6, cy + radius / 2, cx - radius / 12,
                       cy + radius * 3 / 4, line_w + 1, lv_color_hex(COL_BOLT));
            break;
        default:
            DrawSun(layer, cx, cy, radius / 2, lv_color_hex(COL_SUN), true);
            break;
    }
}

// ---------------- 英文天气描述 -> 中文 + 图标 ----------------

struct WeatherDescInfo {
    const char* text;
    int kind;
};

// format=%C 拿到的是英文描述（wttr.in 的 lang=zh 不生效），按关键词归类。
WeatherDescInfo LookupDescription(const std::string& raw) {
    std::string s;
    s.reserve(raw.size());
    for (char c : raw) {
        s.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    auto has = [&s](const char* key) { return s.find(key) != std::string::npos; };

    if (has("thunder")) {
        return {"雷阵雨", kIconThunder};
    }
    if (has("snow") || has("blizzard") || has("ice") || has("sleet")) {
        return {"雪", kIconSnow};
    }
    if (has("freezing rain") || has("freezing drizzle")) {
        return {"冻雨", kIconSnow};
    }
    if (has("rain") || has("drizzle") || has("shower")) {
        if (has("torrential") || has("heavy")) {
            return {"暴雨", kIconRain};
        }
        if (has("moderate")) {
            return {"中雨", kIconRain};
        }
        if (has("light") || has("patchy")) {
            return {"小雨", kIconRain};
        }
        return {"雨", kIconRain};
    }
    if (has("fog")) {
        return {"雾", kIconFog};
    }
    if (has("mist")) {
        return {"薄雾", kIconFog};
    }
    if (has("haze")) {
        return {"霾", kIconFog};
    }
    if (has("smoke")) {
        return {"烟霾", kIconFog};
    }
    if (has("overcast")) {
        return {"阴", kIconCloudy};
    }
    if (has("cloud")) {
        return {"多云", kIconPartly};
    }
    if (has("sunny") || has("clear")) {
        return {"晴", kIconSunny};
    }
    return {"未知", kIconSunny};
}

// 从 "+14°C" / "71%" 这类字段里取第一个带符号整数。
int ParseFirstInt(const std::string& text, int fallback) {
    size_t i = 0;
    while (i < text.size() && text[i] != '-' && (text[i] < '0' || text[i] > '9')) {
        i++;
    }
    if (i >= text.size()) {
        return fallback;
    }
    return atoi(text.c_str() + i);
}

const char* WeekdayName(int wday) {
    static const char* kNames[] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    if (wday < 0 || wday > 6) {
        return "";
    }
    return kNames[wday];
}

}  // namespace

WeatherScreen& WeatherScreen::GetInstance() {
    static WeatherScreen instance;
    return instance;
}

void WeatherScreen::Start(Display* display) {
    if (started_ || display == nullptr) {
        return;
    }
    started_ = true;
    display_ = display;

    {
        DisplayLockGuard lock(display_);
        if (lock) {
            timer_ = lv_timer_create(TickTrampoline, 1000, this);
        }
    }

    xTaskCreate(FetchTaskTrampoline, "weather", 8192, this, 3, nullptr);
    ESP_LOGI(TAG, "weather desktop started (city auto-located when config is empty)");
}

void WeatherScreen::SetDesktopEnabled(bool enabled) {
    // 只记开关，真正的显隐/省电在 Tick 里统一切换（LVGL 任务）。
    desktop_enabled_.store(enabled);
    ESP_LOGI(TAG, "clock desktop %s", enabled ? "enabled" : "disabled");
}

void WeatherScreen::OnChatStartRequested() {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock || !visible_) {
        return;
    }
    // 80MHz 下开音频通道容易爆音，先把全速和聊天层恢复回来。
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    visible_ = false;
    SetChatLayerHidden(false);
    ApplyPowerProfile(false);
}

void WeatherScreen::ApplyPowerProfile(bool clock_desktop) {
    // 背光：桌面压到 35%，回聊天界面恢复用户设定值（不写 NVS）。
    if (auto* backlight = Board::GetInstance().GetBacklight(); backlight != nullptr) {
        if (clock_desktop) {
            backlight->SetBrightness(CLOCK_MODE_BRIGHTNESS);
        } else {
            backlight->RestoreBrightness();
        }
    }
#ifdef CONFIG_PM_ENABLE
    esp_pm_config_t pm = {
        .max_freq_mhz = clock_desktop ? CLOCK_MODE_CPU_MHZ : CHAT_MODE_CPU_MHZ,
        .min_freq_mhz = CLOCK_MODE_CPU_MHZ,
        .light_sleep_enable = false,  // 轻睡会打断 Wi-Fi 和音频，只做调频
    };
    esp_err_t err = esp_pm_configure(&pm);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_pm_configure failed: %s", esp_err_to_name(err));
    }
#endif
    ESP_LOGI(TAG, "power profile -> %s", clock_desktop ? "clock (dim, 80MHz)" : "chat (full)");
}

void WeatherScreen::SetChatLayerHidden(bool hidden) {
    lv_obj_t* screen = lv_screen_active();
    if (screen == nullptr) {
        return;
    }
    if (hidden) {
        chat_hidden_objs_.clear();
        const uint32_t count = lv_obj_get_child_count(screen);
        for (uint32_t i = 0; i < count; ++i) {
            lv_obj_t* child = lv_obj_get_child(screen, i);
            if (child == nullptr || child == root_) {
                continue;
            }
            // 本来就隐藏的（比如收起的菜单）不记，否则恢复时会把它误亮出来。
            if (lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN)) {
                continue;
            }
            lv_obj_add_flag(child, LV_OBJ_FLAG_HIDDEN);
            chat_hidden_objs_.push_back(child);
        }
        ESP_LOGI(TAG, "chat layer hidden (%u objects)", (unsigned)chat_hidden_objs_.size());
    } else {
        for (lv_obj_t* obj : chat_hidden_objs_) {
            if (obj != nullptr && lv_obj_is_valid(obj)) {
                lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
            }
        }
        chat_hidden_objs_.clear();
    }
}

// ---------------- LVGL 侧 ----------------

void WeatherScreen::TickTrampoline(lv_timer_t* timer) {
    auto* self = static_cast<WeatherScreen*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->Tick();
    }
}

void WeatherScreen::Tick() {
    if (!started_ || display_ == nullptr) {
        return;
    }
    if (root_ == nullptr) {
        // SetupUI() 建完主界面之后再往上盖，保证天气页在最上层。
        if (!display_->IsSetupUICalled()) {
            return;
        }
        CreateUi();
        if (root_ == nullptr) {
            return;
        }
    }

    if (data_dirty_.exchange(false)) {
        RefreshWeatherLabels();
    }
    if (city_dirty_.exchange(false) && city_label_ != nullptr) {
        std::string city;
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            city = city_name_;
        }
        lv_label_set_text(city_label_, city.c_str());
    }
    RefreshClock();

    // 时钟模式且 idle 才当桌面用；对话、配网、连接时让出屏幕给聊天界面。
    bool want_show = desktop_enabled_.load() &&
                     Application::GetInstance().GetDeviceState() == kDeviceStateIdle;
    if (want_show != visible_) {
        if (want_show) {
            lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
            SetChatLayerHidden(true);
            ApplyPowerProfile(true);
            RefreshClock();
            RefreshWeatherLabels();
        } else {
            lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
            SetChatLayerHidden(false);
            ApplyPowerProfile(false);
        }
        visible_ = want_show;
    }
    if (!visible_) {
        return;
    }

    // 电量变化不快，10s 读一次就够了。
    static int battery_ticks = 0;
    if (battery_ticks++ % 10 == 0) {
        int level = 0;
        bool charging = false;
        bool discharging = false;
        if (Board::GetInstance().GetBatteryLevel(level, charging, discharging) &&
            battery_label_ != nullptr) {
            if (level < 0) {
                level = 0;
            }
            if (level > 100) {
                level = 100;
            }
            lv_label_set_text_fmt(battery_label_, "%d%%", level);
            int fill_width = 20 * level / 100;
            lv_obj_set_width(battery_fill_, fill_width > 1 ? fill_width : 1);
            lv_obj_set_style_bg_color(battery_fill_,
                                      lv_color_hex(level <= 20 ? 0xFF6B5B : COL_ACCENT), 0);
            if (charging != charging_) {
                // 充电时边框转黄 + 电池里画闪电（见 OnBatteryDraw）。
                charging_ = charging;
                lv_obj_set_style_border_color(
                    battery_body_, lv_color_hex(charging_ ? COL_SUN : COL_ACCENT), 0);
                lv_obj_invalidate(battery_body_);
            }
        } else if (battery_label_ != nullptr) {
            // GetBatteryLevel 失败（理论上不会发生）时退成占位符。
            lv_label_set_text(battery_label_, "--%");
            lv_obj_set_width(battery_fill_, 1);
        }
    }
}

void WeatherScreen::CreateUi() {
    if (root_ != nullptr) {
        return;
    }

    const lv_font_t* text_font = &lv_font_montserrat_20;
    auto* theme = static_cast<LvglTheme*>(display_->GetTheme());
    if (theme != nullptr && theme->text_font() != nullptr) {
        const lv_font_t* font = theme->text_font()->font();
        if (font != nullptr) {
            text_font = font;  // assets 里的 common 字体（含中文）
        }
    }

    auto make_label = [](lv_obj_t* parent, const lv_font_t* font, lv_color_t color) {
        lv_obj_t* label = lv_label_create(parent);
        lv_obj_set_style_text_font(label, font, 0);
        lv_obj_set_style_text_color(label, color, 0);
        lv_label_set_text(label, "");
        return label;
    };

    auto make_icon_box = [](lv_obj_t* parent, int x, int y, int size) {
        lv_obj_t* box = lv_obj_create(parent);
        lv_obj_set_size(box, size, size);
        lv_obj_set_pos(box, x, y);
        lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(box, 0, 0);
        lv_obj_set_style_pad_all(box, 0, 0);
        lv_obj_set_style_radius(box, 0, 0);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
        return box;
    };

    /* 整页容器：盖住 LcdDisplay 的聊天界面 */
    root_ = lv_obj_create(lv_screen_active());
    lv_obj_set_size(root_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_set_style_bg_color(root_, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(root_, OnRootDraw, LV_EVENT_DRAW_MAIN, this);

    /* 第一行：城市 + 电池 */
    city_label_ = make_label(root_, text_font, lv_color_hex(COL_CITY));
    {
        std::string city;
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            city = city_name_;
        }
        lv_label_set_text(city_label_, city.c_str());
    }
    lv_obj_set_pos(city_label_, 10, 0);

    lv_color_t green = lv_color_hex(COL_ACCENT);
    battery_body_ = make_icon_box(root_, 58, 6, 22);
    lv_obj_set_size(battery_body_, 22, 12);
    lv_obj_set_style_radius(battery_body_, 3, 0);
    lv_obj_set_style_border_width(battery_body_, 1, 0);
    lv_obj_set_style_border_color(battery_body_, green, 0);
    lv_obj_set_style_pad_all(battery_body_, 1, 0);
    lv_obj_add_event_cb(battery_body_, OnBatteryDraw, LV_EVENT_DRAW_POST, this);

    battery_fill_ = lv_obj_create(battery_body_);
    lv_obj_set_size(battery_fill_, 1, 8);
    lv_obj_set_pos(battery_fill_, 0, 0);
    lv_obj_set_style_radius(battery_fill_, 2, 0);
    lv_obj_set_style_border_width(battery_fill_, 0, 0);
    lv_obj_set_style_bg_color(battery_fill_, green, 0);
    lv_obj_set_style_bg_opa(battery_fill_, LV_OPA_COVER, 0);

    battery_label_ = make_label(root_, &lv_font_montserrat_20, green);
    lv_label_set_text(battery_label_, "--%");
    lv_obj_set_pos(battery_label_, 86, 0);

    /* 状态行 */
    status_label_ = make_label(root_, text_font, lv_color_hex(COL_DIM));
    lv_label_set_text(status_label_, "正在获取中...");
    lv_obj_set_pos(status_label_, 10, 26);

    /* 右上大天气图标 */
    big_icon_ = make_icon_box(root_, 170, 4, 64);
    lv_obj_add_event_cb(big_icon_, OnBigIconDraw, LV_EVENT_DRAW_MAIN, this);

    /* 右下角：原厂那个一直在飘的太空人 */
    astronaut_ = make_icon_box(root_, 172, 172, 64);
    lv_obj_add_event_cb(astronaut_, OnAstronautDraw, LV_EVENT_DRAW_MAIN, this);
    // 尾巴上的喷气点不能撞到屏幕底边，且要压在其它文字之上
    lv_obj_move_foreground(astronaut_);

    // 上下漂浮（y 172 <-> 179，来回往复，缓入缓出）
    lv_anim_t bob;
    lv_anim_init(&bob);
    lv_anim_set_var(&bob, astronaut_);
    lv_anim_set_values(&bob, 172, 179);
    lv_anim_set_duration(&bob, 1800);
    lv_anim_set_playback_duration(&bob, 1800);
    lv_anim_set_repeat_count(&bob, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&bob, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&bob, [](void* var, int32_t value) {
        lv_obj_set_y(static_cast<lv_obj_t*>(var), value);
    });
    lv_anim_start(&bob);

    // 左右摆动（-12° <-> +12°，和漂浮错开节奏，看起来像在飞）
    lv_anim_t tilt;
    lv_anim_init(&tilt);
    lv_anim_set_var(&tilt, this);
    lv_anim_set_values(&tilt, -120, 120);
    lv_anim_set_duration(&tilt, 2600);
    lv_anim_set_playback_duration(&tilt, 2600);
    lv_anim_set_repeat_count(&tilt, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&tilt, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&tilt, [](void* var, int32_t value) {
        auto* self = static_cast<WeatherScreen*>(var);
        self->astronaut_tilt_ = static_cast<int>(value);
        if (self->astronaut_ != nullptr) {
            lv_obj_invalidate(self->astronaut_);
        }
    });
    lv_anim_start(&tilt);

    /* 大号时间：HH MM + 小秒 */
    hour_label_ = make_label(root_, &lv_font_montserrat_48, lv_color_hex(COL_TEXT));
    lv_label_set_text(hour_label_, "--");
    lv_obj_set_pos(hour_label_, 12, 62);

    minute_label_ = make_label(root_, &lv_font_montserrat_48, lv_color_hex(COL_TEXT));
    lv_label_set_text(minute_label_, "--");
    lv_obj_set_pos(minute_label_, 86, 62);

    second_label_ = make_label(root_, &lv_font_montserrat_20, lv_color_hex(COL_ACCENT));
    lv_label_set_text(second_label_, "--");
    lv_obj_set_pos(second_label_, 144, 68);

    /* 日期 */
    date_label_ = make_label(root_, text_font, lv_color_hex(COL_TEXT));
    lv_label_set_text(date_label_, "--月--日 ---");
    lv_obj_set_pos(date_label_, 12, 120);

    /* 温度 / 湿度 */
    temp_icon_ = make_icon_box(root_, 10, 150, 14);
    lv_obj_add_event_cb(temp_icon_, OnThermometerDraw, LV_EVENT_DRAW_MAIN, this);

    temp_bar_ = lv_bar_create(root_);
    lv_obj_set_size(temp_bar_, 104, 8);
    lv_obj_set_pos(temp_bar_, 30, 153);
    lv_bar_set_range(temp_bar_, 0, 40);
    lv_bar_set_value(temp_bar_, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(temp_bar_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(temp_bar_, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(temp_bar_, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(temp_bar_, lv_color_hex(0x14261E), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(temp_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(temp_bar_, lv_color_hex(COL_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(temp_bar_, LV_OPA_COVER, LV_PART_INDICATOR);

    temp_label_ = make_label(root_, &lv_font_montserrat_20, lv_color_hex(COL_TEXT));
    lv_label_set_text(temp_label_, "--°C");
    lv_obj_set_pos(temp_label_, 140, 144);

    humi_icon_ = make_icon_box(root_, 10, 176, 14);
    lv_obj_add_event_cb(humi_icon_, OnDropletDraw, LV_EVENT_DRAW_MAIN, this);

    humi_bar_ = lv_bar_create(root_);
    lv_obj_set_size(humi_bar_, 104, 8);
    lv_obj_set_pos(humi_bar_, 30, 179);
    lv_bar_set_range(humi_bar_, 0, 100);
    lv_bar_set_value(humi_bar_, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(humi_bar_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(humi_bar_, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(humi_bar_, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(humi_bar_, lv_color_hex(0x14261E), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(humi_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(humi_bar_, lv_color_hex(COL_RAIN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(humi_bar_, LV_OPA_COVER, LV_PART_INDICATOR);

    humi_label_ = make_label(root_, &lv_font_montserrat_20, lv_color_hex(COL_TEXT));
    lv_label_set_text(humi_label_, "--%");
    lv_obj_set_pos(humi_label_, 140, 170);

    // 首帧先藏起来，等下一次 Tick 处理显隐，避免启动阶段闪一下。
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    visible_ = false;
    ESP_LOGI(TAG, "weather desktop ui created");
}

void WeatherScreen::RefreshClock() {
    if (hour_label_ == nullptr) {
        return;
    }
    time_t now = time(nullptr);
    struct tm local_time = {};
    // OTA 的 server_time 已经把时区偏移加进去了，当本地时间直接用 gmtime 读。
    gmtime_r(&now, &local_time);

    char buf[48];
    if (local_time.tm_year + 1900 < 2024) {
        // 还没拿到服务器时间
        if (strcmp(lv_label_get_text(hour_label_), "--") != 0) {
            lv_label_set_text(hour_label_, "--");
            lv_label_set_text(minute_label_, "--");
            lv_label_set_text(second_label_, "--");
            lv_label_set_text(date_label_, "--月--日 ---");
        }
        return;
    }

    snprintf(buf, sizeof(buf), "%02d", local_time.tm_hour);
    if (strcmp(lv_label_get_text(hour_label_), buf) != 0) {
        lv_label_set_text(hour_label_, buf);
    }
    snprintf(buf, sizeof(buf), "%02d", local_time.tm_min);
    if (strcmp(lv_label_get_text(minute_label_), buf) != 0) {
        lv_label_set_text(minute_label_, buf);
    }
    snprintf(buf, sizeof(buf), "%02d", local_time.tm_sec);
    if (strcmp(lv_label_get_text(second_label_), buf) != 0) {
        lv_label_set_text(second_label_, buf);
    }
    snprintf(buf, sizeof(buf), "%d月%d日 %s", local_time.tm_mon + 1, local_time.tm_mday,
             WeekdayName(local_time.tm_wday));
    if (strcmp(lv_label_get_text(date_label_), buf) != 0) {
        lv_label_set_text(date_label_, buf);
    }
}

void WeatherScreen::RefreshWeatherLabels() {
    if (status_label_ == nullptr) {
        return;
    }

    WeatherData snapshot;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        snapshot = data_;
    }

    if (!snapshot.valid) {
        lv_label_set_text(status_label_, "正在获取中...");
        lv_label_set_text(temp_label_, "--°C");
        lv_label_set_text(humi_label_, "--%");
        lv_bar_set_value(temp_bar_, 0, LV_ANIM_OFF);
        lv_bar_set_value(humi_bar_, 0, LV_ANIM_OFF);
        return;
    }

    lv_label_set_text(status_label_, snapshot.desc.c_str());
    lv_label_set_text_fmt(temp_label_, "%d°C", snapshot.temp_c);
    lv_label_set_text_fmt(humi_label_, "%d%%", snapshot.humidity);

    int temp_value = snapshot.temp_c;
    if (temp_value < 0) {
        temp_value = 0;
    }
    if (temp_value > 40) {
        temp_value = 40;
    }
    lv_bar_set_value(temp_bar_, temp_value, LV_ANIM_OFF);
    lv_bar_set_value(humi_bar_, snapshot.humidity, LV_ANIM_OFF);

    if (snapshot.icon_kind != icon_kind_) {
        icon_kind_ = snapshot.icon_kind;
        if (big_icon_ != nullptr) {
            lv_obj_invalidate(big_icon_);
        }
    }
}

// ---------------- 绘制回调 ----------------

void WeatherScreen::OnRootDraw(lv_event_t* e) {
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.color = lv_color_hex(COL_GRID);
    dsc.width = 1;
    dsc.opa = LV_OPA_COVER;

    for (int x = 0; x < lv_area_get_width(&coords); x += 12) {
        dsc.p1.x = coords.x1 + x;
        dsc.p1.y = coords.y1;
        dsc.p2.x = coords.x1 + x;
        dsc.p2.y = coords.y2;
        lv_draw_line(layer, &dsc);
    }
    for (int y = 0; y < lv_area_get_height(&coords); y += 12) {
        dsc.p1.x = coords.x1;
        dsc.p1.y = coords.y1 + y;
        dsc.p2.x = coords.x2;
        dsc.p2.y = coords.y1 + y;
        lv_draw_line(layer, &dsc);
    }
}

void WeatherScreen::OnBigIconDraw(lv_event_t* e) {
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    auto* self = static_cast<WeatherScreen*>(lv_event_get_user_data(e));
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;
    DrawWeatherGlyph(layer, cx, cy, lv_area_get_width(&coords) / 2,
                     self != nullptr ? self->icon_kind_ : kIconSunny);
}

void WeatherScreen::OnAstronautDraw(lv_event_t* e) {
    auto* self = static_cast<WeatherScreen*>(lv_event_get_user_data(e));
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;

    // 整只太空人以中心为轴跟着动画一起旋，看起来像在飘着飞。
    float tilt = (self != nullptr ? self->astronaut_tilt_ : 0) * 0.1f * kPi / 180.0f;
    float cs = cosf(tilt);
    float sn = sinf(tilt);
    auto px = [&](int dx, int dy) { return cx + (int)lroundf(dx * cs - dy * sn); };
    auto py = [&](int dx, int dy) { return cy + (int)lroundf(dx * sn + dy * cs); };
    auto dot = [&](int dx, int dy, int r, lv_color_t color) {
        FillCircle(layer, px(dx, dy), py(dx, dy), r, color);
    };
    auto seg = [&](int x1, int y1, int x2, int y2, int w, lv_color_t color) {
        StrokeLine(layer, px(x1, y1), py(x1, y1), px(x2, y2), py(x2, y2), w, color);
    };

    lv_color_t suit = lv_color_hex(COL_SNOW);
    lv_color_t pack = lv_color_hex(COL_CLOUD_DIM);
    lv_color_t visor = lv_color_hex(0x14222E);

    // 脚下喷的尾焰（飞行感）
    dot(-1, 21, 3, lv_color_hex(COL_ACCENT));
    dot(2, 25, 1, lv_color_hex(COL_ACCENT));

    // 背包在身后
    seg(-10, -3, -10, 8, 8, pack);

    // 双腿 + 靴子
    seg(-3, 7, -6, 15, 5, suit);
    seg(2, 7, 5, 14, 5, suit);
    dot(-6, 16, 2, pack);
    dot(5, 15, 2, pack);

    // 躯干
    seg(0, -5, 0, 8, 13, suit);

    // 手臂：左手后摆、右手上举，是飞行的姿势
    seg(-4, -3, -11, 4, 4, suit);
    seg(4, -3, 11, -8, 4, suit);
    dot(-12, 5, 2, suit);
    dot(12, -9, 2, suit);

    // 头盔 + 面罩（面罩朝右上，高光一个小点）
    FillCircle(layer, px(0, -14), py(0, -14), 9, suit);
    FillCircle(layer, px(2, -14), py(2, -14), 6, visor);
    FillCircle(layer, px(4, -17), py(4, -17), 1, lv_color_hex(COL_CLOUD));
}

void WeatherScreen::OnThermometerDraw(lv_event_t* e) {
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int cx = (coords.x1 + coords.x2) / 2;
    lv_color_t color = lv_color_hex(COL_SUN);
    // 管子 + 球泡
    StrokeLine(layer, cx, coords.y1 + 1, cx, coords.y2 - 4, 3, lv_color_hex(COL_DIM));
    StrokeLine(layer, cx, coords.y1 + 2, cx, coords.y2 - 5, 1, color);
    FillCircle(layer, cx, coords.y2 - 4, 4, color);
}

void WeatherScreen::OnDropletDraw(lv_event_t* e) {
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;
    lv_color_t color = lv_color_hex(COL_RAIN);
    FillCircle(layer, cx, cy + 2, 4, color);
    StrokeLine(layer, cx - 3, cy + 1, cx, coords.y1 + 1, 3, color);
    StrokeLine(layer, cx + 3, cy + 1, cx, coords.y1 + 1, 3, color);
}

void WeatherScreen::OnBatteryDraw(lv_event_t* e) {
    auto* self = static_cast<WeatherScreen*>(lv_event_get_user_data(e));
    if (self == nullptr || !self->charging_) {
        return;
    }
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;
    // 电池里压一个底色的小闪电，充电时才有。
    lv_color_t color = lv_color_hex(COL_BG);
    StrokeLine(layer, cx + 2, cy - 4, cx - 1, cy, 2, color);
    StrokeLine(layer, cx - 1, cy, cx + 2, cy, 2, color);
    StrokeLine(layer, cx + 2, cy, cx - 2, cy + 4, 2, color);
}

// ---------------- 天气抓取 ----------------

namespace {

// 城市名要拼进 wttr.in 的 URL 路径，空格等字符必须百分号编码。
std::string UrlEncode(const std::string& text) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 3);
    for (unsigned char c : text) {
        if (isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::string Trim(const std::string& text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    while (end > begin && isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return text.substr(begin, end - begin);
}

// 英文城市名 -> 中文显示名；表里没有就原样显示（不额外联网翻译）。
std::string ChineseCityName(const std::string& en) {
    struct Entry {
        const char* en;
        const char* zh;
    };
    static const Entry kCities[] = {
        {"Beijing", "北京"},       {"Shanghai", "上海"},     {"Guangzhou", "广州"},
        {"Shenzhen", "深圳"},      {"Chengdu", "成都"},       {"Chongqing", "重庆"},
        {"Tianjin", "天津"},       {"Hangzhou", "杭州"},      {"Nanjing", "南京"},
        {"Wuhan", "武汉"},         {"Xi'an", "西安"},         {"Xian", "西安"},
        {"Suzhou", "苏州"},        {"Changsha", "长沙"},      {"Zhengzhou", "郑州"},
        {"Qingdao", "青岛"},       {"Dalian", "大连"},        {"Xiamen", "厦门"},
        {"Fuzhou", "福州"},        {"Kunming", "昆明"},       {"Guiyang", "贵阳"},
        {"Nanning", "南宁"},       {"Hefei", "合肥"},         {"Jinan", "济南"},
        {"Shenyang", "沈阳"},      {"Harbin", "哈尔滨"},       {"Changchun", "长春"},
        {"Shijiazhuang", "石家庄"}, {"Taiyuan", "太原"},       {"Nanchang", "南昌"},
        {"Haikou", "海口"},        {"Sanya", "三亚"},         {"Lanzhou", "兰州"},
        {"Xining", "西宁"},        {"Yinchuan", "银川"},       {"Urumqi", "乌鲁木齐"},
        {"Lhasa", "拉萨"},         {"Hohhot", "呼和浩特"},     {"Ningbo", "宁波"},
        {"Wenzhou", "温州"},       {"Dongguan", "东莞"},       {"Foshan", "佛山"},
        {"Wuxi", "无锡"},          {"Zhuhai", "珠海"},        {"Hong Kong", "香港"},
        {"Macau", "澳门"},         {"Taipei", "台北"},
    };
    for (const auto& entry : kCities) {
        if (en == entry.en) {
            return entry.zh;
        }
    }
    return en;
}

}  // namespace

void WeatherScreen::FetchTaskTrampoline(void* arg) {
    auto* self = static_cast<WeatherScreen*>(arg);
    if (self != nullptr) {
        self->FetchLoop();
    }
    vTaskDelete(nullptr);
}

void WeatherScreen::FetchLoop() {
    // 等 Wi-Fi 起来再开始，避免开机几次无谓的失败重试。
    vTaskDelay(pdMS_TO_TICKS(6000));
    while (true) {
        // 定位一次就够；失败（比如 Wi-Fi 还没起来）下一轮再试，
        // 期间 wttr.in 按出口 IP 自己定位，不影响出数据。
        if (!city_resolved_.load()) {
            ResolveCity();
        }
        bool ok = FetchOnce();
        int wait_ms = WEATHER_REFRESH_MS;
        if (!ok) {
            bool has_data;
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                has_data = data_.valid;
            }
            // 还没拿到过数据时屏幕只能显示占位符，别让用户干等一分钟。
            wait_ms = has_data ? WEATHER_RETRY_MS : 15000;
        }
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
    }
}

namespace {

// 发一次 GET 并取回响应体；非 200 直接返回 false。
bool HttpGetText(const char* url, std::string* body) {
    auto* network = Board::GetInstance().GetNetwork();
    if (network == nullptr) {
        ESP_LOGW(TAG, "no network interface");
        return false;
    }
    auto http = network->CreateHttp(6);
    if (http == nullptr) {
        ESP_LOGW(TAG, "create http failed");
        return false;
    }
    http->SetTimeout(10000);
    http->SetHeader("User-Agent", "curl/8.5.0");

    if (auto opened = http->Open("GET", url); !opened) {
        ESP_LOGW(TAG, "open %s failed: %s", url, opened.error().ToString().c_str());
        return false;
    }
    auto status = http->GetStatusCode();
    if (!status || *status != 200) {
        ESP_LOGW(TAG, "%s http status %d", url, status ? *status : -1);
        http->Close();
        return false;
    }
    *body = http->ReadAll();
    http->Close();
    while (!body->empty() &&
           (body->back() == '\n' || body->back() == '\r' || body->back() == ' ')) {
        body->pop_back();
    }
    if (body->empty()) {
        ESP_LOGW(TAG, "%s empty response", url);
        return false;
    }
    return true;
}

// 从 JSON 文本里取 "key":"value" 的字符串值（备用源只要三个字段，不值得上 cJSON）。
std::string JsonStringValue(const std::string& json, const char* key) {
    std::string needle = std::string("\"") + key + "\":\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) {
        return {};
    }
    pos += needle.size();
    size_t end = json.find('"', pos);
    if (end == std::string::npos) {
        return {};
    }
    return json.substr(pos, end - pos);
}

}  // namespace

bool WeatherScreen::FetchOnce() {
    WeatherData fresh;
    // wttr.in 是用户指定的主源，但它经常整站 500，拿不到就退到国内城市接口。
    if (!FetchWttr(&fresh) && !FetchBackup(&fresh)) {
        return false;
    }
    if (fresh.humidity < 0) {
        fresh.humidity = 0;
    }
    if (fresh.humidity > 100) {
        fresh.humidity = 100;
    }
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        data_ = fresh;
    }
    data_dirty_.store(true);
    ESP_LOGI(TAG, "%s %dC %d%% icon=%d", fresh.desc.c_str(), fresh.temp_c, fresh.humidity,
             fresh.icon_kind);
    return true;
}

bool WeatherScreen::FetchWttr(WeatherData* out) {
    return FetchFrom(WEATHER_API_URL, out);
}

bool WeatherScreen::FetchBackup(WeatherData* out) {
    return FetchFrom(WEATHER_BACKUP_URL, out);
}

bool WeatherScreen::FetchFrom(const char* base_url, WeatherData* out) {
    std::string city;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        city = city_query_;
    }
    // 已经定位到城市就查该城市；否则路径留空，让 wttr.in 按出口 IP 自己定位。
    std::string url = base_url;
    if (!city.empty()) {
        url += UrlEncode(city);
    }
    url += WEATHER_FORMAT;

    std::string body;
    if (!HttpGetText(url.c_str(), &body)) {
        return false;
    }

    // 响应是 "%C|%t|%h" 三段拼接，例如 "Smoke|+14°C|71%"。
    size_t sep1 = body.find('|');
    size_t sep2 = sep1 == std::string::npos ? std::string::npos : body.find('|', sep1 + 1);
    if (sep1 == std::string::npos || sep2 == std::string::npos) {
        ESP_LOGW(TAG, "wttr unexpected response (%u bytes)", (unsigned)body.size());
        return false;
    }

    std::string desc_text = body.substr(0, sep1);
    if (desc_text.empty()) {
        ESP_LOGW(TAG, "wttr empty description");
        return false;
    }

    WeatherDescInfo info = LookupDescription(desc_text);
    out->valid = true;
    out->desc = info.text;
    out->icon_kind = info.kind;
    out->temp_c = ParseFirstInt(body.substr(sep1 + 1, sep2 - sep1 - 1), 0);
    out->humidity = ParseFirstInt(body.substr(sep2 + 1), 0);
    return true;
}

void WeatherScreen::ResolveCity() {
    std::string query = WEATHER_CITY_QUERY;
    std::string name = WEATHER_CITY_NAME;

    // 1) 配置里写死了城市就认它，不走网络。
    if (query.empty()) {
        // 2) 本地缓存：同一出口 IP 一周内不重复定位。
        Settings settings("weather", true);
        const std::string cached_en = settings.GetString("city_en");
        const std::string cached_zh = settings.GetString("city_zh");
        const int64_t cached_ts = settings.GetInt("city_ts", 0);
        const int64_t now = (int64_t)time(nullptr);
        const bool cache_fresh =
            !cached_en.empty() && now > cached_ts &&
            now - cached_ts < (int64_t)WEATHER_GEO_REFRESH_DAYS * 86400;

        if (cache_fresh) {
            query = cached_en;
            name = cached_zh.empty() ? ChineseCityName(cached_en) : cached_zh;
            ESP_LOGI(TAG, "city from cache: %s", query.c_str());
        } else {
            std::string body;
            // 3) wttr.in 按出口 IP 定位，返回 "Chengdu, Sichuan, CN"。
            if (HttpGetText(WEATHER_GEO_URL, &body)) {
                std::string city = Trim(body.substr(0, body.find(',')));
                if (!city.empty() && city != "Unknown") {
                    query = city;
                    ESP_LOGI(TAG, "city from wttr geo: %s", city.c_str());
                }
            }
            // 4) 兼底：ip-api（lang=en 时才有 city 字段）。
            if (query.empty() && HttpGetText(WEATHER_GEO_IP_URL, &body)) {
                std::string city = Trim(JsonStringValue(body, "city"));
                if (!city.empty()) {
                    query = city;
                    ESP_LOGI(TAG, "city from ip-api: %s", city.c_str());
                }
            }
            if (query.empty()) {
                // 两个源都挂了：有旧缓存先用着，下次再定位。
                query = cached_en;
                name = cached_zh.empty() ? ChineseCityName(query) : cached_zh;
            } else {
                name = ChineseCityName(query);
                settings.SetString("city_en", query);
                settings.SetString("city_zh", name);
                settings.SetInt("city_ts", (int32_t)now);
            }
        }
    }
    if (!query.empty() && name.empty()) {
        // 配置了城市但没配显示名。
        name = ChineseCityName(query);
    }
    if (query.empty()) {
        // 完全不知道在哪（开机没网等），屏幕上先占位，抓取任务继续每轮重试。
        name = "定位中...";
        ESP_LOGW(TAG, "city unresolved, retry later");
    }

    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        city_query_ = query;
        city_name_ = name;
    }
    city_resolved_.store(!query.empty());
    city_dirty_.store(true);
}

