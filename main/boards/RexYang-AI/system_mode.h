#ifndef _REXYANG_SYSTEM_MODE_H
#define _REXYANG_SYSTEM_MODE_H

// 这块板有两种用途：
//   kChat  —— 对话助手（默认），idle 时显示聊天/表情界面。
//   kClock —— 桌面时钟，idle 时盖满屏幕，并触发省电（背光 35% / 80MHz / 隐藏聊天层）。
// 模式本身只是一个开关；省电动作放在 WeatherScreen 的显示/隐藏切换里统一做，
// 这样"临时说句话"时也会立刻恢复全速，说完自动回到省电桌面。
enum class SystemMode {
    kChat = 0,
    kClock = 1,
};

class SystemModeManager {
public:
    static SystemModeManager& GetInstance();

    // 读 NVS 里上次的模式并交给天气桌面；在 WeatherScreen::Start 之后调用。
    void Init();

    SystemMode GetMode() const { return mode_; }
    void SetMode(SystemMode mode);

private:
    SystemModeManager() = default;
    SystemMode mode_ = SystemMode::kChat;
};

#endif  // _REXYANG_SYSTEM_MODE_H
