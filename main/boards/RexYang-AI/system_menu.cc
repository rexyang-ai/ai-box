#include "system_menu.h"

#include <esp_log.h>

#include "display/display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "system_mode.h"

#define TAG "SysMenu"

namespace {

// 12 秒不操作就当用户放弃了。
constexpr int kIdleSeconds = 12;

constexpr uint32_t COL_BG = 0x05090B;
constexpr uint32_t COL_PANEL = 0x0E1E17;
constexpr uint32_t COL_ACCENT = 0x59D999;
constexpr uint32_t COL_TEXT = 0xE8F4EE;
constexpr uint32_t COL_DIM = 0x6D8479;

// 两条菜单项，顺序与 SystemMode 的枚举值一致（kChat=0 / kClock=1）。
const char* const kItemTitle[] = {"对话助手", "时钟桌面"};
const char* const kItemHint[] = {"语音聊天 / 问答", "低功耗 只看时间天气"};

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

    lv_obj_t* title = lv_label_create(overlay_);
    lv_obj_set_style_text_font(title, font, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(COL_ACCENT), 0);
    lv_label_set_text(title, "选择模式");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 14);

    for (int i = 0; i < 2; ++i) {
        lv_obj_t* row = lv_obj_create(overlay_);
        lv_obj_set_size(row, 208, 58);
        lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 48 + i * 64);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
        row_[i] = row;

        lv_obj_t* item_title = lv_label_create(row);
        lv_obj_set_style_text_font(item_title, font, 0);
        lv_label_set_text(item_title, kItemTitle[i]);
        lv_obj_align(item_title, LV_ALIGN_TOP_LEFT, 14, 8);
        title_label_[i] = item_title;

        lv_obj_t* item_hint = lv_label_create(row);
        lv_obj_set_style_text_font(item_hint, font, 0);
        lv_label_set_text(item_hint, kItemHint[i]);
        lv_obj_align(item_hint, LV_ALIGN_BOTTOM_LEFT, 14, -8);
        hint_label_[i] = item_hint;
    }

    lv_obj_t* footer = lv_label_create(overlay_);
    lv_obj_set_style_text_font(footer, font, 0);
    lv_obj_set_style_text_color(footer, lv_color_hex(COL_DIM), 0);
    lv_label_set_text(footer, "音量键选择 · BOOT 确认");
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -12);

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
        // 选中行整条反色：绿底深字；未选中是深底浅字。
        lv_obj_set_style_bg_color(row_[i], lv_color_hex(on ? COL_ACCENT : COL_PANEL), 0);
        lv_obj_set_style_border_color(row_[i], lv_color_hex(on ? COL_ACCENT : COL_PANEL), 0);
        lv_obj_set_style_text_color(title_label_[i], lv_color_hex(on ? COL_BG : COL_TEXT), 0);
        lv_obj_set_style_text_color(hint_label_[i], lv_color_hex(on ? COL_BG : COL_DIM), 0);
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
