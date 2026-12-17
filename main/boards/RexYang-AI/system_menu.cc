#include "system_menu.h"

#include <esp_log.h>

#include "backlight.h"
#include "board.h"
#include "display/display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "system_mode.h"
#include "weather_screen.h"

#define TAG "SysMenu"

namespace {

// 12 秒不操作就当用户放弃了。
constexpr int kIdleSeconds = 12;

// 和时钟桌面同一套配色，切换时视觉不跳。
constexpr uint32_t COL_BG = 0x05090B;
constexpr uint32_t COL_GRID = 0x10201A;
constexpr uint32_t COL_CARD = 0x0D1C16;
constexpr uint32_t COL_CARD_EDGE = 0x1D3A2D;
constexpr uint32_t COL_ACCENT = 0x59D999;
constexpr uint32_t COL_TEXT = 0xE8F4EE;
constexpr uint32_t COL_DIM = 0x6D8479;

// 两条菜单项，顺序与 SystemMode 的枚举值一致（kChat=0 / kClock=1）。
// 只留一行标题：20px 中文字体在 58px 卡片里塞两行必然互相压字。
const char* const kItemTitle[] = {"对话模式", "时钟模式"};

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

// ---------------- 菜单图标 ----------------

// 对话：圆角气泡 + 小尾巴 + 三个点
void DrawChatGlyph(lv_layer_t* layer, int cx, int cy, lv_color_t fg, lv_color_t bg) {
    FillRoundRect(layer, cx - 11, cy - 9, cx + 11, cy + 5, 6, fg);
    StrokeLine(layer, cx - 6, cy + 4, cx - 9, cy + 11, 4, fg);
    for (int i = -1; i <= 1; ++i) {
        FillCircle(layer, cx + i * 6, cy - 2, 2, bg);
    }
}

// 时钟：圆环 + 时针分针 + 轴心
void DrawClockGlyph(lv_layer_t* layer, int cx, int cy, lv_color_t fg, lv_color_t bg) {
    FillCircle(layer, cx, cy, 11, fg);
    FillCircle(layer, cx, cy, 9, bg);
    StrokeLine(layer, cx, cy, cx, cy - 6, 2, fg);
    StrokeLine(layer, cx, cy, cx + 4, cy + 3, 2, fg);
    FillCircle(layer, cx, cy, 1, fg);
}

}  // namespace

SystemMenu& SystemMenu::GetInstance() {
    static SystemMenu instance;
    return instance;
}

void SystemMenu::Init(Display* display) {
    display_ = display;
}

void SystemMenu::Toggle() {
    if (open_.load()) {
        if (display_ == nullptr) {
            return;
        }
        DisplayLockGuard lock(display_);
        if (lock) {
            Close();
        }
    } else {
        Open();
    }
}

void SystemMenu::Move(int delta) {
    if (!open_.load() || display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock) {
        return;
    }
    selected_ = (selected_ + delta + 2) % 2;
    Render();
    RestartIdleTimer();
}

void SystemMenu::Confirm() {
    if (!open_.load() || display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock) {
        return;
    }
    const int selected = selected_;
    // 先收起菜单再切模式：切到时钟桌面时会隐藏聊天层（含本菜单）。
    Close();
    SystemModeManager::GetInstance().SetMode(static_cast<SystemMode>(selected));
}

void SystemMenu::Open() {
    if (display_ == nullptr || open_.load()) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (!lock) {
        return;
    }
    if (overlay_ == nullptr) {
        CreateUi();
    }
    if (overlay_ == nullptr) {
        return;
    }

    selected_ = static_cast<int>(SystemModeManager::GetInstance().GetMode());
    Render();
    lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
    // 天气桌面会盖在最上层，菜单必须再往上一层。
    lv_obj_move_foreground(overlay_);
    open_.store(true);
    RestartIdleTimer();
    // 时钟桌面把背光压到 35%，菜单看不清，临时提回用户设定亮度。
    if (auto* backlight = Board::GetInstance().GetBacklight(); backlight != nullptr) {
        backlight->RestoreBrightness();
    }
    ESP_LOGI(TAG, "menu opened, selected=%d", selected_);
}

void SystemMenu::Close() {
    if (!open_.load()) {
        return;
    }
    if (overlay_ != nullptr) {
        lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
    }
    if (idle_timer_ != nullptr) {
        lv_timer_pause(idle_timer_);
    }
    open_.store(false);
    // 还在时钟桌面上就重新压回 35%，回到对话则由模式切换自己恢复。
    WeatherScreen::GetInstance().RefreshPowerProfile();
    ESP_LOGI(TAG, "menu closed");
}

void SystemMenu::RestartIdleTimer() {
    idle_left_ = kIdleSeconds;
    if (idle_timer_ != nullptr) {
        lv_timer_reset(idle_timer_);
        lv_timer_resume(idle_timer_);
    }
}

void SystemMenu::CreateUi() {
    const lv_font_t* font = &lv_font_montserrat_20;
    auto* theme = static_cast<LvglTheme*>(display_->GetTheme());
    if (theme != nullptr && theme->text_font() != nullptr) {
        const lv_font_t* themed = theme->text_font()->font();
        if (themed != nullptr) {
            font = themed;  // assets 里的 common 字体（含中文）
        }
    }

    overlay_ = lv_obj_create(lv_screen_active());
    lv_obj_set_size(overlay_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_set_style_bg_color(overlay_, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(overlay_, 0, 0);
    lv_obj_set_style_border_width(overlay_, 0, 0);
    lv_obj_set_style_pad_all(overlay_, 0, 0);
    lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_SCROLLABLE);
    // 背景点阵和时钟桌面同一套，切过去不会觉得是两个界面
    lv_obj_add_event_cb(overlay_, OnOverlayDraw, LV_EVENT_DRAW_MAIN, this);

    lv_obj_t* title = lv_label_create(overlay_);
    lv_obj_set_style_text_font(title, font, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(COL_ACCENT), 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_label_set_text(title, "选择模式");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 2, 2);

    for (int i = 0; i < 2; ++i) {
        lv_obj_t* row = lv_obj_create(overlay_);
        lv_obj_set_size(row, 212, 58);
        lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 34 + i * 64);
        lv_obj_set_style_radius(row, 14, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(COL_CARD_EDGE), 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
        row_[i] = row;

        lv_obj_t* icon = lv_obj_create(row);
        lv_obj_set_size(icon, 26, 26);
        lv_obj_align(icon, LV_ALIGN_LEFT_MID, 14, 0);
        lv_obj_set_style_bg_opa(icon, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(icon, 0, 0);
        lv_obj_set_style_pad_all(icon, 0, 0);
        lv_obj_set_style_radius(icon, 0, 0);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(icon, i == 0 ? OnChatIconDraw : OnClockIconDraw,
                            LV_EVENT_DRAW_MAIN, this);
        icon_[i] = icon;

        lv_obj_t* item_title = lv_label_create(row);
        lv_obj_set_style_text_font(item_title, font, 0);
        lv_obj_set_style_text_color(item_title, lv_color_hex(COL_TEXT), 0);
        lv_label_set_text(item_title, kItemTitle[i]);
        lv_obj_align(item_title, LV_ALIGN_LEFT_MID, 52, 0);
        title_label_[i] = item_title;

        // 右侧小圆点：选中实心，未选中空心
        lv_obj_t* mark = lv_obj_create(row);
        lv_obj_set_size(mark, 12, 12);
        lv_obj_align(mark, LV_ALIGN_RIGHT_MID, -20, 0);
        lv_obj_set_style_radius(mark, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(mark, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(mark, 2, 0);
        lv_obj_remove_flag(mark, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(mark, LV_OBJ_FLAG_CLICKABLE);
        mark_[i] = mark;
    }

    // 底部两行短提示：一行装不下会换行压到卡片上
    lv_obj_t* hint1 = lv_label_create(overlay_);
    lv_obj_set_style_text_font(hint1, font, 0);
    lv_obj_set_style_text_color(hint1, lv_color_hex(COL_DIM), 0);
    lv_label_set_text(hint1, "音量键 选择");
    lv_obj_align(hint1, LV_ALIGN_TOP_MID, 0, 162);

    lv_obj_t* hint2 = lv_label_create(overlay_);
    lv_obj_set_style_text_font(hint2, font, 0);
    lv_obj_set_style_text_color(hint2, lv_color_hex(COL_DIM), 0);
    lv_label_set_text(hint2, "BOOT 确认");
    lv_obj_align(hint2, LV_ALIGN_TOP_MID, 0, 190);

    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_HIDDEN);

    idle_timer_ = lv_timer_create(OnIdleTimer, 1000, this);
    lv_timer_pause(idle_timer_);
}

void SystemMenu::Render() {
    if (overlay_ == nullptr) {
        return;
    }
    for (int i = 0; i < 2; ++i) {
        const bool on = (i == selected_);
        // 选中：绿底深字（图标也跟着反转）；未选中：深底浅字
        lv_obj_set_style_bg_color(row_[i], lv_color_hex(on ? COL_ACCENT : COL_CARD), 0);
        lv_obj_set_style_border_color(row_[i], lv_color_hex(on ? COL_ACCENT : COL_CARD_EDGE), 0);
        lv_obj_set_style_border_width(row_[i], on ? 2 : 1, 0);
        lv_obj_set_style_text_color(title_label_[i], lv_color_hex(on ? COL_BG : COL_TEXT), 0);
        lv_obj_set_style_bg_color(mark_[i], lv_color_hex(on ? COL_BG : COL_CARD), 0);
        lv_obj_set_style_bg_opa(mark_[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(mark_[i], lv_color_hex(on ? COL_BG : COL_CARD_EDGE), 0);
        if (icon_[i] != nullptr) {
            lv_obj_invalidate(icon_[i]);
        }
    }
}

void SystemMenu::OnIdleTimer(lv_timer_t* timer) {
    auto* self = static_cast<SystemMenu*>(lv_timer_get_user_data(timer));
    if (self == nullptr || !self->open_.load()) {
        return;
    }
    if (--self->idle_left_ <= 0) {
        self->Close();
    }
}

void SystemMenu::OnOverlayDraw(lv_event_t* e) {
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    // 20px 一个 1px 点，和时钟桌面一致
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.bg_color = lv_color_hex(COL_GRID);
    dot.bg_opa = LV_OPA_COVER;
    dot.radius = LV_RADIUS_CIRCLE;
    dot.border_width = 0;

    const int width = lv_area_get_width(&coords);
    const int height = lv_area_get_height(&coords);
    for (int y = 8; y < height; y += 20) {
        for (int x = 8; x < width; x += 20) {
            lv_area_t area{coords.x1 + x, coords.y1 + y, coords.x1 + x, coords.y1 + y};
            lv_draw_rect(layer, &dot, &area);
        }
    }
}

void SystemMenu::OnChatIconDraw(lv_event_t* e) {
    auto* self = static_cast<SystemMenu*>(lv_event_get_user_data(e));
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;
    // 选中卡片是绿底，图标必须反过来用深色
    const bool on = (self != nullptr && self->selected_ == 0);
    DrawChatGlyph(layer, cx, cy + 1, lv_color_hex(on ? COL_BG : COL_ACCENT),
                  lv_color_hex(on ? COL_ACCENT : COL_CARD));
}

void SystemMenu::OnClockIconDraw(lv_event_t* e) {
    auto* self = static_cast<SystemMenu*>(lv_event_get_user_data(e));
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_obj_t* obj = lv_event_get_target_obj(e);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    int cx = (coords.x1 + coords.x2) / 2;
    int cy = (coords.y1 + coords.y2) / 2;
    const bool on = (self != nullptr && self->selected_ == 1);
    DrawClockGlyph(layer, cx, cy, lv_color_hex(on ? COL_BG : COL_ACCENT),
                   lv_color_hex(on ? COL_ACCENT : COL_CARD));
}
