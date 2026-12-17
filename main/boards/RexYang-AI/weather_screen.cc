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

// 自绘粗体数字字体（Arial Bold 生成，只包含 0-9 : - 空格 / 数值用的 ° C %），
// 定义在 font_time52.c / font_value24.c（同一目录，CMake GLOB 自动编入）
extern lv_font_t rexyang_time52;
extern lv_font_t rexyang_time64;
extern lv_font_t rexyang_value24;

namespace {

constexpr float kPi = 3.14159265f;

// 纯黑桌面配色
#define COL_BG 0x000000
#define COL_LINE 0x244A3A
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
    const int line_w = radius >= 16 ? 2 : 1;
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
        return {"雷雨", kIconThunder};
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

void WeatherScreen::ShowHint(const std::string& text) {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock || !visible_ || date_label_ == nullptr) {
        return;
    }
    // 占用日期那一行两秒，到期由 Tick 换回日期
    lv_label_set_text(date_label_, text.c_str());
    lv_obj_set_style_text_color(date_label_, lv_color_hex(COL_TEXT), 0);
    hint_until_ = lv_tick_get() + 2000;
}

void WeatherScreen::ApplyPowerProfile(bool clock_desktop) {
    // 背光：桌面压到 35%，回聊天界面恢复用户设定值（不写 NVS）。
    if (auto* backlight = Board::GetInstance().GetBacklight(); backlight != nullptr) {
        if (clock_desktop) {
            backlight->SetBrightness(CLOCK_MODE_BRIGHTNESS);
            applied_brightness_ = CLOCK_MODE_BRIGHTNESS;
        } else {
            backlight->RestoreBrightness();
            applied_brightness_ = -1;
        }
    }
    // Wi-Fi 省电参数保持 xiaozhi 原来的管理方式（PERFORMANCE / NONE），
    // 这里不再自行切换：时钟模式频繁重申 MIN_MODEM 会被路由器看成反复重协商，
    // 而且会让语音对话开局时延时变大。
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

void WeatherScreen::RefreshPowerProfile() {
    // 不碰 visible_，只按当前状态（桌面是否正显示）重新套一遍。
    if (!started_) {
        return;
    }
    ApplyPowerProfile(visible_);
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
    if (city_dirty_.exchange(false)) {
        UpdateCityLine();
    }
    if (visible_) {
        // 界面藏着的时候没必要每秒重算时钟。
        RefreshClock();
    }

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
    // 临时提示到期后换回日期。
    if (hint_until_ != 0 && (int32_t)(lv_tick_get() - hint_until_) >= 0) {
        hint_until_ = 0;
        if (date_label_ != nullptr) {
            lv_obj_set_style_text_color(date_label_, lv_color_hex(COL_DIM), 0);
        }
        date_dirty_ = true;
        RefreshClock();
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
            // 只有"插着 USB 且读不到合理电量"（电池已被拔掉）才显示 USB；
            // 有电池时正常显示百分比 + 充电闪电。
            const int clamped = (level < 0 ? 0 : (level > 100 ? 100 : level));
            const bool usb_only = charging && clamped <= 0;
            const int shown = usb_only ? -2 : clamped;
            if (shown == -2) {
                if (strcmp(lv_label_get_text(battery_label_), "USB") != 0) {
                    lv_label_set_text(battery_label_, "USB");
                }
            } else {
                lv_label_set_text_fmt(battery_label_, "%d%%", shown);
            }
            if (shown != battery_level_) {
                battery_level_ = shown;
                lv_obj_invalidate(battery_body_);
            }
            // 充电状态变了：边框/闪电跟着变（全部在 OnBatteryDraw 里画）
            if (charging != charging_) {
                charging_ = charging;
                lv_obj_invalidate(battery_body_);
            }
        } else if (battery_label_ != nullptr) {
            // GetBatteryLevel 失败（理论上不会发生）时退成占位符。
            lv_label_set_text(battery_label_, "--%");
            battery_level_ = -1;
            lv_obj_invalidate(battery_body_);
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

    /* ---------- 上区：左 电量 / 中 城市 / 右 天气描述 ---------- */
    battery_body_ = make_icon_box(root_, 14, 12, 24);
    lv_obj_set_size(battery_body_, 24, 13);
    lv_obj_add_event_cb(battery_body_, OnBatteryDraw, LV_EVENT_DRAW_MAIN, this);

    // 百分比与电池图标共用垂直中心：用 OUT_RIGHT_MID 对齐，不靠手填 y
    battery_label_ = make_label(root_, &lv_font_montserrat_14, lv_color_hex(COL_DIM));
    lv_label_set_text(battery_label_, "--%");
    lv_obj_align_to(battery_label_, battery_body_, LV_ALIGN_OUT_RIGHT_MID, 3, 0);

    // 城市：上区正中，最长 4 字，超长省略
    city_label_ = make_label(root_, text_font, lv_color_hex(COL_CITY));
    lv_obj_set_size(city_label_, 92, 27);
    lv_label_set_long_mode(city_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(city_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(city_label_, LV_ALIGN_TOP_MID, 0, 5);
    UpdateCityLine();

    // 天气描述：上区右侧右对齐（“烟霾”两个字 40px）
    desc_label_ = make_label(root_, text_font, lv_color_hex(COL_CITY));
    lv_obj_set_size(desc_label_, 60, 27);
    lv_label_set_long_mode(desc_label_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(desc_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(desc_label_, LV_ALIGN_TOP_RIGHT, -12, 5);

    /* ---------- 中区：上 天气图标（居中 34px）/ 中 HH:MM（64px）/ 下 日期 星期 ---------- */
    big_icon_ = make_icon_box(root_, 0, 36, 34);
    lv_obj_align(big_icon_, LV_ALIGN_TOP_MID, 0, 36);
    lv_obj_add_event_cb(big_icon_, OnBigIconDraw, LV_EVENT_DRAW_MAIN, this);

    // 64px 粗体等宽数字：HH:MM 共 164px，居中；只在分钟变化时重绘
    time_label_ = make_label(root_, &rexyang_time64, lv_color_hex(COL_TEXT));
    lv_label_set_text(time_label_, "--:--");
    lv_obj_align(time_label_, LV_ALIGN_TOP_MID, 0, 76);

    date_label_ = make_label(root_, text_font, lv_color_hex(COL_DIM));
    lv_label_set_text(date_label_, "--月--日 ---");
    lv_obj_align(date_label_, LV_ALIGN_TOP_MID, 0, 136);

    /* ---------- 下区：上 温度条 / 下 湿度条 ---------- */
    temp_icon_ = make_icon_box(root_, 18, 172, 18);
    lv_obj_add_event_cb(temp_icon_, OnThermometerDraw, LV_EVENT_DRAW_MAIN, this);

    temp_bar_ = lv_bar_create(root_);
    lv_obj_set_size(temp_bar_, 116, 6);
    lv_obj_set_pos(temp_bar_, 42, 178);
    lv_bar_set_range(temp_bar_, 0, 40);
    lv_bar_set_value(temp_bar_, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(temp_bar_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(temp_bar_, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(temp_bar_, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(temp_bar_, lv_color_hex(0x1A1A1A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(temp_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(temp_bar_, lv_color_hex(0xFF7A5C), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(temp_bar_, LV_OPA_COVER, LV_PART_INDICATOR);

    temp_label_ = make_label(root_, &rexyang_value24, lv_color_hex(COL_TEXT));
    lv_obj_set_width(temp_label_, 60);
    lv_obj_set_style_text_align(temp_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(temp_label_, "--°C");
    lv_obj_align_to(temp_label_, temp_icon_, LV_ALIGN_LEFT_MID, 146, 0);

    humi_icon_ = make_icon_box(root_, 18, 198, 18);
    lv_obj_add_event_cb(humi_icon_, OnDropletDraw, LV_EVENT_DRAW_MAIN, this);

    humi_bar_ = lv_bar_create(root_);
    lv_obj_set_size(humi_bar_, 116, 6);
    lv_obj_set_pos(humi_bar_, 42, 204);
    lv_bar_set_range(humi_bar_, 0, 100);
    lv_bar_set_value(humi_bar_, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(humi_bar_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(humi_bar_, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(humi_bar_, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(humi_bar_, lv_color_hex(0x1A1A1A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(humi_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(humi_bar_, lv_color_hex(COL_RAIN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(humi_bar_, LV_OPA_COVER, LV_PART_INDICATOR);

    humi_label_ = make_label(root_, &rexyang_value24, lv_color_hex(COL_TEXT));
    lv_obj_set_width(humi_label_, 60);
    lv_obj_set_style_text_align(humi_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(humi_label_, "--%");
    lv_obj_align_to(humi_label_, humi_icon_, LV_ALIGN_LEFT_MID, 146, 0);

    // 首帧先藏起来，等下一次 Tick 处理显隐，避免启动阶段闪一下。
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    visible_ = false;
    ESP_LOGI(TAG, "weather desktop ui created");
}

void WeatherScreen::RefreshClock() {
    if (time_label_ == nullptr) {
        return;
    }
    time_t now = time(nullptr);
    struct tm local_time = {};
    // OTA 的 server_time 已经把时区偏移加进去了，当本地时间直接用 gmtime 读。
    gmtime_r(&now, &local_time);

    char buf[48];
    if (local_time.tm_year + 1900 < 2024) {
        // 还没拿到服务器时间（时钟模式断 MQTT 期间靠这个标志判断要不要临时联网）
        time_valid_ = false;
        if (strcmp(lv_label_get_text(time_label_), "--:--") != 0) {
            lv_label_set_text(time_label_, "--:--");
            lv_label_set_text(date_label_, "--月--日 ---");
            last_hour_ = -1;
            last_min_ = -1;
            last_mday_ = -1;
        }
        return;
    }
    time_valid_ = true;

    // 分钟级：只在分钟变化时改文本，秒不动 -> 一天只重绘 1440 次
    if (local_time.tm_hour != last_hour_ || local_time.tm_min != last_min_) {
        last_hour_ = local_time.tm_hour;
        last_min_ = local_time.tm_min;
        snprintf(buf, sizeof(buf), "%02d:%02d", local_time.tm_hour, local_time.tm_min);
        lv_label_set_text(time_label_, buf);
    }

    // 正在显示音量之类的临时提示时不抢日期行；提示结束后 date_dirty_ 会让日期重写
    if (hint_until_ == 0 && (local_time.tm_mday != last_mday_ || date_dirty_)) {
        last_mday_ = local_time.tm_mday;
        date_dirty_ = false;
        snprintf(buf, sizeof(buf), "%d月%d日 %s", local_time.tm_mon + 1, local_time.tm_mday,
                 WeekdayName(local_time.tm_wday));
        if (strcmp(lv_label_get_text(date_label_), buf) != 0) {
            lv_label_set_text(date_label_, buf);
        }
    }
}

void WeatherScreen::UpdateCityLine() {
    if (city_label_ == nullptr) {
        return;
    }
    std::string city;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        city = city_name_;
    }

    // 上区中间只放城市名（天气描述在上区右侧单独一行）
    if (strcmp(lv_label_get_text(city_label_), city.c_str()) != 0) {
        lv_label_set_text(city_label_, city.c_str());
    }
    const bool known = !city.empty();
    if (known != city_known_) {
        city_known_ = known;
        if (root_ != nullptr) {
            lv_obj_invalidate(root_);
        }
    }
}

void WeatherScreen::RefreshWeatherLabels() {
    if (temp_label_ == nullptr) {
        return;
    }

    WeatherData snapshot;
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        snapshot = data_;
    }
    // 天气描述现在单独占上区右侧
    UpdateCityLine();

    if (!snapshot.valid) {
        lv_label_set_text(temp_label_, "--°C");
        lv_label_set_text(humi_label_, "--%");
        lv_bar_set_value(temp_bar_, 0, LV_ANIM_OFF);
        lv_bar_set_value(humi_bar_, 0, LV_ANIM_OFF);
        if (desc_label_ != nullptr) {
            lv_label_set_text(desc_label_, "");
        }
        return;
    }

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

    // 天气描述：颜色跟着天气走，让顶部右侧有个亮点
    if (desc_label_ != nullptr) {
        static const uint32_t kDescColor[] = {0xFFC94D, 0xBFC7CC, 0x9AA6AD, 0x7FD3FF, 0xDDF3FF, 0xA8B6B0, 0xC8A2FF};
        int color_index = snapshot.icon_kind;
        if (color_index < 0 || color_index > kIconThunder) {
            color_index = kIconSunny;
        }
        lv_obj_set_style_text_color(desc_label_, lv_color_hex(kDescColor[color_index]), 0);
        if (strcmp(lv_label_get_text(desc_label_), snapshot.desc.c_str()) != 0) {
            lv_label_set_text(desc_label_, snapshot.desc.c_str());
        }
    }

    int kind = snapshot.icon_kind;
    if (kind < 0 || kind > kIconThunder) {
        kind = kIconSunny;
    }
    if (kind != icon_kind_) {
        icon_kind_ = kind;
        if (big_icon_ != nullptr) {
            lv_obj_invalidate(big_icon_);
        }
    }
}

// ---------------- 绘制回调 ----------------

void WeatherScreen::OnRootDraw(lv_event_t* e) {
    auto* self = static_cast<WeatherScreen*>(lv_event_get_user_data(e));
    if (self == nullptr || self->city_known_) {
        return;
    }
    // 纯黑背景，不画任何装饰；城市还没定位到时只在顶部正中画一个定位针
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_color_t pin = lv_color_hex(COL_CITY);
    FillCircle(layer, 120, 15, 5, pin);
    FillCircle(layer, 120, 15, 2, lv_color_hex(COL_BG));
    StrokeLine(layer, 116, 18, 120, 27, 2, pin);
    StrokeLine(layer, 124, 18, 120, 27, 2, pin);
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
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    const int level = (self != nullptr) ? self->battery_level_ : -1;
    const bool charging = (self != nullptr) && self->charging_;
    // level = -2：USB 供电（可能已拔掉电池），不画电量格，只画闪电
    const bool usb = (level == -2);
    const lv_color_t edge = lv_color_hex((charging || usb) ? COL_SUN : (level >= 0 && level <= 20 ? 0xFF6B5B : COL_ACCENT));

    // 外壳：20x12，全部画在对象内部，不会被裁掉
    lv_draw_rect_dsc_t shell;
    lv_draw_rect_dsc_init(&shell);
    shell.bg_opa = LV_OPA_TRANSP;
    shell.border_width = 1;
    shell.border_color = edge;
    shell.radius = 2;
    lv_area_t body{coords.x1, coords.y1 + 1, coords.x1 + 19, coords.y1 + 12};
    lv_draw_rect(layer, &shell, &body);

    // 右侧正极凸块 3x5（以前缺的就是这个，看着像少了一块）
    lv_draw_rect_dsc_t nub;
    lv_draw_rect_dsc_init(&nub);
    nub.bg_color = edge;
    nub.bg_opa = LV_OPA_COVER;
    nub.border_width = 0;
    nub.radius = LV_RADIUS_CIRCLE;
    lv_area_t nub_area{coords.x1 + 20, coords.y1 + 6, coords.x1 + 22, coords.y1 + 10};
    lv_draw_rect(layer, &nub, &nub_area);

    // 电量格：内宽 16px，满电刚好顶到内边
    if (level > 0) {
        int fill = 16 * level / 100;
        if (fill < 2) {
            fill = 2;
        } else if (fill > 16) {
            fill = 16;
        }
        lv_draw_rect_dsc_t bar;
        lv_draw_rect_dsc_init(&bar);
        bar.bg_color = lv_color_hex(level <= 20 ? 0xFF6B5B : COL_ACCENT);
        bar.bg_opa = LV_OPA_COVER;
        bar.border_width = 0;
        bar.radius = 1;
        lv_area_t fill_area{coords.x1 + 2, coords.y1 + 3, coords.x1 + 1 + fill, coords.y1 + 10};
        lv_draw_rect(layer, &bar, &fill_area);
    }

    // 充电中：在格子上压一个底色闪电；USB 供电：直接画黄色闪电（没电池，没格子）
    if (charging || usb) {
        int cx = coords.x1 + 10;
        int cy = coords.y1 + 7;
        const lv_color_t bolt = lv_color_hex(usb ? COL_SUN : COL_BG);
        StrokeLine(layer, cx + 1, cy - 4, cx - 2, cy, 2, bolt);
        StrokeLine(layer, cx - 2, cy, cx + 1, cy, 2, bolt);
        StrokeLine(layer, cx + 1, cy, cx - 2, cy + 4, 2, bolt);
    }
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
        // 完全不知道在哪（开机没网等）：不写长占位文字（会溢出盖住整行），
        // 屏幕上用定位图标代替，抓取任务继续每轮重试。
        name.clear();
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

