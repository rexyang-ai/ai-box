#ifndef _REXYANG_WEATHER_SCREEN_H
#define _REXYANG_WEATHER_SCREEN_H

#include <lvgl.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

class Display;

// 天气图标类别（按 WWO weatherCode 归类，绘制在天气页右上/右下）
enum WeatherIconKind {
    kIconSunny = 0,
    kIconPartly,
    kIconCloudy,
    kIconRain,
    kIconSnow,
    kIconFog,
    kIconThunder,
};

// 天气时钟桌面（240x240，纯黑底）：
//   上区：左 电量 / 中 城市 / 右 天气描述
//   中区：上 天气图标（居中 40px）/ 中 HH:MM:SS（52px 粗体）/ 下 日期 星期
//   下区：上 温度条 / 下 湿度条
// 只在“时钟模式”且设备 idle 时显示；对话框、配网等场景自动让出屏幕。
// 桌面可见期间顺带把背光压到 35%、CPU 上限降到 80MHz、隐藏聊天层来省电。
class WeatherScreen {
public:
    static WeatherScreen& GetInstance();

    // 必须在 LcdDisplay 构造完成（LVGL 已初始化）之后调用。
    void Start(Display* display);

    // 时钟桌面开关（模式菜单调用）：关掉后 idle 也不盖屏幕，回到聊天界面。
    void SetDesktopEnabled(bool enabled);
    // 用户要从桌面上开始对话：先让出屏幕、恢复聊天层和全速，再开音频通道。
    void OnChatStartRequested();
    // 桌面上给一个 2 秒提示（音量之类），之后自动恢复成天气描述。
    void ShowHint(const std::string& text);
    // 菜单这类临时界面会改亮度，关掉后按当前桌面状态重新套一遍省电档。
    void RefreshPowerProfile();

private:
    WeatherScreen() = default;

    struct WeatherData {
        bool valid = false;
        int temp_c = 0;
        int humidity = 0;
        int icon_kind = kIconSunny;
        std::string desc;
    };

    void Tick();
    void CreateUi();
    // 桌面显示/隐藏时统一套省电档：背光、CPU 上限、聊天层。
    void ApplyPowerProfile(bool clock_desktop);
    // 隐藏/恢复聊天 UI（自己在 screen 上的子对象，排除天气 root）。
    void SetChatLayerHidden(bool hidden);
    void RefreshClock();
    void RefreshWeatherLabels();
    // 城市行 = “城市 · 天气描述”，定位/天气任一变化都拼一次
    void UpdateCityLine();

    void FetchLoop();
    bool FetchOnce();
    // 主源 wttr.in，挂了退到 cn.wttr.in；两者都按 city_query_ 拼 URL。
    bool FetchFrom(const char* base_url, WeatherData* out);
    bool FetchWttr(WeatherData* out);
    bool FetchBackup(WeatherData* out);
    // 城市：留空配置时按出口 IP 自动定位，结果缓存 NVS（由后台任务调用）。
    void ResolveCity();

    static void TickTrampoline(lv_timer_t* timer);
    static void FetchTaskTrampoline(void* arg);

    static void OnRootDraw(lv_event_t* e);
    static void OnBatteryDraw(lv_event_t* e);
    static void OnBigIconDraw(lv_event_t* e);
    static void OnThermometerDraw(lv_event_t* e);
    static void OnDropletDraw(lv_event_t* e);

    Display* display_ = nullptr;
    lv_timer_t* timer_ = nullptr;
    bool started_ = false;

    lv_obj_t* root_ = nullptr;
    lv_obj_t* city_label_ = nullptr;
    // 电量：外壳/正极/电量格全部自绘；battery_level_ = -1 未知，-2 = USB 供电
    lv_obj_t* battery_body_ = nullptr;
    lv_obj_t* battery_label_ = nullptr;
    int battery_level_ = -1;
    // 天气大图标（中区正上方）
    lv_obj_t* big_icon_ = nullptr;
    // 时间：单个 label 装 HH:MM（64px 粗体等宽数字，每分钟刷一次）
    lv_obj_t* time_label_ = nullptr;
    lv_obj_t* date_label_ = nullptr;
    // 上区右侧的天气描述（烟霾/小雨…），颜色跟随天气
    lv_obj_t* desc_label_ = nullptr;
    lv_obj_t* temp_icon_ = nullptr;
    lv_obj_t* temp_bar_ = nullptr;
    lv_obj_t* temp_label_ = nullptr;
    lv_obj_t* humi_icon_ = nullptr;
    lv_obj_t* humi_bar_ = nullptr;
    lv_obj_t* humi_label_ = nullptr;

    std::mutex data_mutex_;
    WeatherData data_;
    // 拼 URL 用的英文城市名 / 屏幕上显示的名字（中文优先），首帧前由 ResolveCity 填好。
    // 两个字符串受 data_mutex_ 保护；定位成功与否走原子量给抓取任务看。
    std::string city_query_;
    // 屏幕上显示的名字（中文优先）；空 = 还没定位到，画定位图标占位
    std::string city_name_;
    std::atomic<bool> city_resolved_{false};
    // LVGL 线程内维护：城市名是否已经拿到（决定画不画定位图标）
    bool city_known_ = false;
    // 由后台任务置位，LVGL 定时器消费；两者不在同一线程。
    std::atomic<bool> data_dirty_{true};
    std::atomic<bool> city_dirty_{true};
    // 当前绘制的天气图标种类（LVGL 任务内读写，绘制回调直接读）
    int icon_kind_ = kIconSunny;
    // 当前隐藏的聊天 UI 对象，恢复时只动这一批，避免误亮菜单等溢出层。
    std::vector<lv_obj_t*> chat_hidden_objs_;
    // 充电中：电池框变黄并在电池里画闪电
    bool charging_ = false;
    // 时间缓存：只在分钟/日期真正变化时改 label，避免每秒重绘
    bool time_valid_ = false;
    int last_hour_ = -1;
    int last_min_ = -1;
    int last_mday_ = -1;
    bool date_dirty_ = true;
    // 当前生效的背光百分比（-1 = 已恢复用户设定）
    int applied_brightness_ = -1;
    bool visible_ = false;
    // 桌面提示的最晚生效时刻（lv_tick），0 表示无提示
    uint32_t hint_until_ = 0;
    // 模式开关（由 SystemModeManager 写、LVGL 定时器读）
    std::atomic<bool> desktop_enabled_{false};
};

#endif  // _REXYANG_WEATHER_SCREEN_H
