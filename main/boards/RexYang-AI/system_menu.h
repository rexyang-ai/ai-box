#ifndef _REXYANG_SYSTEM_MENU_H
#define _REXYANG_SYSTEM_MENU_H

#include <lvgl.h>

#include <atomic>

class Display;

// BOOT 长按弹出的模式菜单（240x240）：
//   音量键移动高亮，BOOT 短按确认，12 秒不操作自动关闭。
// 公开方法都可以从按键任务调用，内部自己加显示锁。
class SystemMenu {
public:
    static SystemMenu& GetInstance();

    // 在 LcdDisplay 构造完成之后调用一次。
    void Init(Display* display);

    bool IsOpen() const { return open_.load(); }

    // 长按 BOOT：打开 / 取消
    void Toggle();
    // 音量键：-1 上移，+1 下移
    void Move(int delta);
    // 短按 BOOT：应用选中项
    void Confirm();

private:
    SystemMenu() = default;

    void Open();
    void Close();
    void CreateUi();
    void Render();
    void RestartIdleTimer();

    static void OnIdleTimer(lv_timer_t* timer);
    static void OnOverlayDraw(lv_event_t* e);
    static void OnChatIconDraw(lv_event_t* e);
    static void OnClockIconDraw(lv_event_t* e);

    Display* display_ = nullptr;
    lv_obj_t* overlay_ = nullptr;
    lv_obj_t* row_[2] = {nullptr, nullptr};
    lv_obj_t* icon_[2] = {nullptr, nullptr};
    lv_obj_t* title_label_[2] = {nullptr, nullptr};
    lv_obj_t* mark_[2] = {nullptr, nullptr};
    lv_timer_t* idle_timer_ = nullptr;
    int idle_left_ = 0;
    int selected_ = 1;
    // 按键任务读、LVGL 定时器写，用原子量。
    std::atomic<bool> open_{false};
};

#endif  // _REXYANG_SYSTEM_MENU_H
