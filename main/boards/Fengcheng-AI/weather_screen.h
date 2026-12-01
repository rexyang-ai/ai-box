#ifndef _FENGCHENG_WEATHER_SCREEN_H
#define _FENGCHENG_WEATHER_SCREEN_H

#include <lvgl.h>

#include <atomic>
#include <mutex>
#include <string>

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

// 复刻原厂固件的天气时钟桌面（240x240）：
//   城市 / 电量百分比 | 天气大图标 | HH MM 大号时间 + 秒 | 日期 | 温度条 | 湿度条
// 只在设备 idle 时显示；一旦进入配网/连接/对话就隐藏，把原本的聊天界面让出来。
class WeatherScreen {
public:
    static WeatherScreen& GetInstance();

    // 必须在 LcdDisplay 构造完成（LVGL 已初始化）之后调用。
    void Start(Display* display);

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
    void RefreshClock();
    void RefreshWeatherLabels();

    void FetchLoop();
    bool FetchOnce();
    // 主源 wttr.in（用户指定），挂了退到国内城市接口。
    bool FetchWttr(WeatherData* out);
    bool FetchBackup(WeatherData* out);

    static void TickTrampoline(lv_timer_t* timer);
    static void FetchTaskTrampoline(void* arg);

    static void OnRootDraw(lv_event_t* e);
    static void OnBatteryDraw(lv_event_t* e);
    static void OnAstronautDraw(lv_event_t* e);
    static void OnBigIconDraw(lv_event_t* e);
    static void OnThermometerDraw(lv_event_t* e);
    static void OnDropletDraw(lv_event_t* e);

    Display* display_ = nullptr;
    lv_timer_t* timer_ = nullptr;
    bool started_ = false;

    lv_obj_t* root_ = nullptr;
    lv_obj_t* city_label_ = nullptr;
    lv_obj_t* battery_body_ = nullptr;
    lv_obj_t* battery_fill_ = nullptr;
    lv_obj_t* battery_label_ = nullptr;
    lv_obj_t* status_label_ = nullptr;
    lv_obj_t* big_icon_ = nullptr;
    // 原厂桌面右下角那个飘着的太空人（lv_anim 驱动上下漂浮 + 左右摆动）
    lv_obj_t* astronaut_ = nullptr;
    // 摆动角度，单位 0.1 度；由动画回调写入、绘制回调读取（都在 LVGL 任务里）
    int astronaut_tilt_ = 0;
    lv_obj_t* hour_label_ = nullptr;
    lv_obj_t* minute_label_ = nullptr;
    lv_obj_t* second_label_ = nullptr;
    lv_obj_t* date_label_ = nullptr;
    lv_obj_t* temp_icon_ = nullptr;
    lv_obj_t* temp_bar_ = nullptr;
    lv_obj_t* temp_label_ = nullptr;
    lv_obj_t* humi_icon_ = nullptr;
    lv_obj_t* humi_bar_ = nullptr;
    lv_obj_t* humi_label_ = nullptr;

    std::mutex data_mutex_;
    WeatherData data_;
    // 由后台任务置位，LVGL 定时器消费；两者不在同一线程。
    std::atomic<bool> data_dirty_{true};
    // 当前绘制的天气图标种类（LVGL 任务内读写，绘制回调直接读）
    int icon_kind_ = kIconSunny;
    // 充电中：电池框变黄并在电池里画闪电
    bool charging_ = false;
    bool visible_ = false;
};

#endif  // _FENGCHENG_WEATHER_SCREEN_H
