#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>
#include <esp_wifi.h>

#include "application.h"
#include "assets/lang_config.h"
#include "audio/codecs/no_audio_codec.h"
#include "backlight.h"
#include "board.h"
#include "button.h"
#include "config.h"
#include "display/lcd_display.h"
#include "rexyang_audio_codec.h"
#include "rexyang_power_manager.h"
#include "system_menu.h"
#include "system_mode.h"
#include "weather_screen.h"
#include "wifi_board.h"

#define TAG "RexYang"

// RexYang-AI：在官方 xiaozhi-esp32 上为这块魔改板做的移植。
// 逆向依据（原厂 v1.6.6 固件的 ESP_ERROR_CHECK 字符串 + IROM 全量反汇编）：
//   spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO)
//   esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io_)
//   esp_lcd_new_panel_st7789(panel_io_, &panel_config, &panel_)
//   i2s_new_channel(&chan_cfg, &tx_handle_, nullptr) / (..., nullptr, &rx_handle_)
//   "Simplex channels created"  -> 与 NoAudioCodecSimplex 完全一致
//   背光由 PwmBacklight(GPIO11, false) 驱动（LEDC 25kHz），不再自己管引脚
// 硬件：ESP32-S3-N16R8 + ST7789 240x240 + NS4168 模拟功放（无 ES8311）
class RexYangBoard : public WifiBoard {
private:
    Button boot_button_;
    Button volume_up_button_;
    Button volume_down_button_;
    LcdDisplay* display_ = nullptr;
    RexYangPowerManager power_manager_{BATTERY_LEVEL_PIN};
    int last_battery_level_ = -1;
    bool last_charging_ = false;

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        // 原厂传的也是 115200 = 240 * 240 * 2，整屏一次 DMA 刷完
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
        ESP_LOGI(TAG, "SPI3 ok: sclk=%d mosi=%d", DISPLAY_CLK_PIN, DISPLAY_MOSI_PIN);
    }

    void InitializeLcdDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));

        esp_lcd_panel_reset(panel);
        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);

        ESP_LOGI(TAG, "ST7789 ok: cs=%d dc=%d rst=%d sclk=%d mosi=%d %dx%d",
                 DISPLAY_CS_PIN, DISPLAY_DC_PIN, DISPLAY_RST_PIN, DISPLAY_CLK_PIN,
                 DISPLAY_MOSI_PIN, DISPLAY_WIDTH, DISPLAY_HEIGHT);

        display_ = new SpiLcdDisplay(panel_io, panel, DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                     DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X,
                                     DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
    }

    void InitializeChargeStatus() {
        // 充电脚由板载充电芯片驱动（高=充电中），内部下拉把未充电时的电平钉在 0。
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = 1ULL << CHARGE_STATUS_PIN;
        cfg.mode = GPIO_MODE_INPUT;
        cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_ENABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&cfg);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            // 菜单开着时，短按 BOOT = 确认选择。
            auto& menu = SystemMenu::GetInstance();
            if (menu.IsOpen()) {
                menu.Confirm();
                return;
            }
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting ||
                app.GetDeviceState() == kDeviceStateWifiConfiguring) {
                EnterWifiConfigMode();
                return;
            }
            // 时钟桌面上要先让出屏幕、恢复全速，再开音频通道（避免 80MHz 下爆音）。
            WeatherScreen::GetInstance().OnChatStartRequested();
            app.ToggleChatState();
        });

        boot_button_.OnLongPress([this]() {
            // 长按 BOOT 弹模式菜单：音量键选，短按确认，12 秒自动关。
            SystemMenu::GetInstance().Toggle();
        });

        volume_up_button_.OnClick([this]() {
            auto& menu = SystemMenu::GetInstance();
            if (menu.IsOpen()) {
                menu.Move(-1);
                return;
            }
            auto codec = GetAudioCodec();
            auto volume = codec->output_volume() + 10;
            if (volume > 100) {
                volume = 100;
            }
            codec->SetOutputVolume(volume);
            GetDisplay()->ShowNotification(Lang::Strings::VOLUME + std::to_string(volume));
            // 时钟桌面盖在聊天层上，通知看不见，直接在桌面上给个提示。
            WeatherScreen::GetInstance().ShowHint("音量 " + std::to_string(volume));
        });

        volume_down_button_.OnClick([this]() {
            auto& menu = SystemMenu::GetInstance();
            if (menu.IsOpen()) {
                menu.Move(1);
                return;
            }
            auto codec = GetAudioCodec();
            auto volume = codec->output_volume() - 10;
            if (volume < 0) {
                volume = 0;
            }
            codec->SetOutputVolume(volume);
            GetDisplay()->ShowNotification(Lang::Strings::VOLUME + std::to_string(volume));
            WeatherScreen::GetInstance().ShowHint("音量 " + std::to_string(volume));
        });
    }

protected:
    // 配网热点与 DHCP 主机名都带这个前缀（RexYang-XXXX）。
    const char* GetSsidPrefix() const override { return "RexYang"; }

public:
    RexYangBoard()
        : boot_button_(BOOT_BUTTON_GPIO),
          volume_up_button_(VOLUME_UP_BUTTON_GPIO),
          volume_down_button_(VOLUME_DOWN_BUTTON_GPIO) {
        InitializeSpi();
        InitializeChargeStatus();
        if (DISPLAY_BACKLIGHT_PIN != GPIO_NUM_NC) {
            GetBacklight()->RestoreBrightness();
        }
        InitializeLcdDisplay();
        // 天气时钟桌面：盖在聊天界面之上，只在时钟模式且 idle 时显示（含省电切换）。
        WeatherScreen::GetInstance().Start(display_);
        SystemMenu::GetInstance().Init(display_);
        // 恢复上次选的模式（对话 / 时钟桌面）。
        SystemModeManager::GetInstance().Init();
        InitializeButtons();
    }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        // 原厂固件连上 Wi-Fi 后打的就是 "Disabling sleep mode"：modem sleep 会让
        // 语音上行和 HTTP 请求明显变慢，这块板长期在线，固定满功率。
        (void)level;
        WifiBoard::SetPowerSaveLevel(PowerSaveLevel::PERFORMANCE);
        // 0.25 dBm 步进，80 = 20 dBm 上限；Wi-Fi 没起来时报错，忽略即可。
        esp_wifi_set_max_tx_power(80);
    }

    virtual AudioCodec* GetAudioCodec() override {
        // 与卖家 AIVoxAudioCodec 相同的结构：扬声器 I2S0 + 麦克风 I2S1，均 32bit 单声道。
        // Read() 按原厂 >>14 转换（上游默认 >>12 会把麦克风推爆）。
        static RexYangAudioCodec audio_codec(
            AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DOUT,
            AUDIO_I2S_GPIO_MIC_SCK, AUDIO_I2S_GPIO_MIC_WS, AUDIO_I2S_GPIO_DIN);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override { return display_; }

    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        level = power_manager_.GetBatteryLevel();
        charging = gpio_get_level(CHARGE_STATUS_PIN) != 0;
        discharging = !charging;
        // 只在百分比或充电状态变化时打一条，方便对着串口核对 ADC 标定。
        if (level != last_battery_level_ || charging != last_charging_) {
            last_battery_level_ = level;
            last_charging_ = charging;
            int raw = 0;
            power_manager_.ReadAverage(&raw);
            ESP_LOGI(TAG, "battery raw=%d level=%d%% charging=%d", raw, level, charging);
        }
        return true;
    }

    virtual Backlight* GetBacklight() override {
        if (DISPLAY_BACKLIGHT_PIN == GPIO_NUM_NC) {
            return nullptr;
        }
        static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        return &backlight;
    }
};

DECLARE_BOARD(RexYangBoard);
