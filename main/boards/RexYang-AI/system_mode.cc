#include "system_mode.h"

#include <esp_log.h>

#include "settings.h"
#include "weather_screen.h"

#define TAG "SysMode"

SystemModeManager& SystemModeManager::GetInstance() {
    static SystemModeManager instance;
    return instance;
}

void SystemModeManager::Init() {
    Settings settings("sys");
    mode_ = settings.GetInt("mode", 0) == static_cast<int>(SystemMode::kClock)
                ? SystemMode::kClock
                : SystemMode::kChat;
    WeatherScreen::GetInstance().SetDesktopEnabled(mode_ == SystemMode::kClock);
    ESP_LOGI(TAG, "restored mode: %s", mode_ == SystemMode::kClock ? "clock" : "chat");
}

void SystemModeManager::SetMode(SystemMode mode) {
    if (mode != mode_) {
        // 只写一次 NVS，避免每次确认都把 flash 擦一遍。
        Settings settings("sys", true);
        settings.SetInt("mode", static_cast<int>(mode));
        mode_ = mode;
        ESP_LOGI(TAG, "mode -> %s", mode_ == SystemMode::kClock ? "clock" : "chat");
    }
    WeatherScreen::GetInstance().SetDesktopEnabled(mode_ == SystemMode::kClock);
}
