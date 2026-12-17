#pragma once
#include <driver/gpio.h>

// RexYang-AI 板级配置
// 依据：原厂固件 AppFwBoard 的 ESP_ERROR_CHECK 字符串 + 启动日志 + IROM 反汇编
//   spi_bus_initialize(SPI3_HOST, &buscfg, ...)  -> LCD 挂 SPI3
//   esp_lcd_new_panel_st7789(...)                -> 驱动 IC = ST7789 240x240
//   GPIO0/42/40 输入（按键），GPIO11 背光，GPIO12/15/16/17/21 屏幕
//   音频 AIVoxAudioCodec：两路 I2S 单工，无 codec 芯片

// ---------- 音频 ----------
// 启动日志: "Resampling audio from 16000 to 24000"
#define AUDIO_INPUT_SAMPLE_RATE 16000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

// 引脚来自原厂 GetAudioCodec() 反汇编：AIVoxAudioCodec 的构造参数与
// NoAudioCodecSimplex(input, output, spk_bclk, spk_ws, spk_dout, mic_sck, mic_ws, mic_din)
// 逐位对齐（用本工程同函数的调用点标定过寄存器/栈参数顺序）：
//   16000, 24000, 13, 14, 1, 5, 2, 4
#define AUDIO_I2S_GPIO_MCLK GPIO_NUM_NC
#define AUDIO_I2S_GPIO_BCLK GPIO_NUM_13
#define AUDIO_I2S_GPIO_WS GPIO_NUM_14
#define AUDIO_I2S_GPIO_DOUT GPIO_NUM_1

#define AUDIO_CODEC_PA_PIN GPIO_NUM_NC
// 本板无 ES8311（I2C 0x30 扫描不到），保留宏只是为了复用公共头文件
#define AUDIO_CODEC_I2C_SDA_PIN GPIO_NUM_NC
#define AUDIO_CODEC_I2C_SCL_PIN GPIO_NUM_NC

// 麦克风：独立 I2S 控制器（原厂用两次 i2s_new_channel，日志 "Simplex channels created"）
#define AUDIO_I2S_GPIO_MIC_SCK GPIO_NUM_5
#define AUDIO_I2S_GPIO_MIC_WS GPIO_NUM_2
#define AUDIO_I2S_GPIO_DIN GPIO_NUM_4

#define AUDIO_INPUT_REFERENCE false

// ---------- 按键 ----------
#define BOOT_BUTTON_GPIO GPIO_NUM_0
#define VOLUME_UP_BUTTON_GPIO GPIO_NUM_42
#define VOLUME_DOWN_BUTTON_GPIO GPIO_NUM_40

// ---------- 显示屏 (ST7789 240x240, SPI3) ----------
// 引脚来自原厂 AppFwBoard::InitializeLcd() 的反汇编（不是 nulllab-ai-vox-v3 那套）：
//   buscfg.mosi_io_num = 17, buscfg.sclk_io_num = 16, max_transfer_sz = 115200
//   io_config.cs_gpio_num = 15, io_config.dc_gpio_num = 12, pclk_hz = 40MHz
//   panel_config.reset_gpio_num = 21, rgb_ele_order = BGR, bits_per_pixel = 16
//   esp_lcd_panel_invert_color(panel, false) / swap_xy(panel, false)
//   esp_lcd_panel_mirror(panel, true, false)
// 背光来自原厂 PwmBacklight 构造函数的唯一调用点 0x4201e582：
//   movi a11, 11 -> gpio_num = GPIO11；movi a12, 0 -> output_invert = false
// 注意：把 GPIO11 当普通 GPIO 拉高不会亮，必须交给 PwmBacklight 出 25kHz PWM。
#define DISPLAY_BACKLIGHT_PIN GPIO_NUM_11
#define DISPLAY_MOSI_PIN GPIO_NUM_17
#define DISPLAY_CLK_PIN GPIO_NUM_16
#define DISPLAY_DC_PIN GPIO_NUM_12
#define DISPLAY_RST_PIN GPIO_NUM_21
#define DISPLAY_CS_PIN GPIO_NUM_15

#define DISPLAY_WIDTH 240
#define DISPLAY_HEIGHT 240
#define DISPLAY_MIRROR_X true
#define DISPLAY_MIRROR_Y false
#define DISPLAY_SWAP_XY false
#define DISPLAY_INVERT_COLOR false
#define DISPLAY_RGB_ORDER LCD_RGB_ELEMENT_ORDER_BGR
#define DISPLAY_OFFSET_X 0
#define DISPLAY_OFFSET_Y 0
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false
#define DISPLAY_SPI_MODE 0

// ---------- 电量 / 充电 ----------
// 两脚都是靠开机探测定下来的，不是从原厂固件里读的：
//   电池分压脚：对 ADC1 的 GPIO3/6/7/8/9/10 各采 8 次平均，只有 GPIO10 读到 ~2310
//              （其余候选脚 118~184 全是浮空噪声）。
//   充电状态脚：插着 USB 时对候选脚先上拉读、再下拉读，GPIO41 两次都读 1
//              （被充电 IC 强驱动为高），其余脚会跟着内部上下拉变。
// 电量百分比沿用原厂立即数 2048(0%) .. 2330(100%)，12bit / ADC_ATTEN_DB_12。
#define BATTERY_LEVEL_PIN GPIO_NUM_10
#define CHARGE_STATUS_PIN GPIO_NUM_41

// ---------- 天气桌面 ----------
// 城市：留空 = 按出口 IP 自动定位（用 wttr.in 的 %l，返回 "Chengdu, Sichuan, CN"），
// 结果写进 NVS，之后每 WEATHER_GEO_REFRESH_DAYS 天才重新定一次。
// 想固定城市就填上英文/拼音（如 "Chengdu"），中文名也一并写上。
#define WEATHER_CITY_QUERY ""
#define WEATHER_CITY_NAME ""
// 定位缓存有效期（天）。换了网络/搬家时把设备时间往前调或清 NVS 即可重定位。
#define WEATHER_GEO_REFRESH_DAYS 7
// 省电：天气 4 小时一次就够（原先 15 分钟）。失败仍按 1 分钟退避重试。
#define WEATHER_REFRESH_MS (4 * 60 * 60 * 1000)
// 失败后重试间隔
#define WEATHER_RETRY_MS (60 * 1000)
// wttr.in 在本机网络下 HTTPS 握手会被中间设备打断（实测 fatal alert -0x7280 与
// recv failed -0x004C 交替出现），明文 HTTP 稳定返回 200，所以固定走 http。
// format 只取"天气状况|温度|湿度"，响应十几字节，省内存也省流量。
#define WEATHER_API_URL "http://wttr.in/"
// wttr.in 经常整站 500，备用换成它的 CN 子域（同一个服务、不同入口，实测可用），
// 这样备用源也能跟自动定位得到的城市走，不再写死某个城市的 id。
#define WEATHER_BACKUP_URL "http://cn.wttr.in/"
#define WEATHER_FORMAT "?format=%C|%t|%h"
// 城市定位：先用 wttr.in 的 %l（直连出口 IP），失败再退到 ip-api。
#define WEATHER_GEO_URL "http://wttr.in/?format=%l"
#define WEATHER_GEO_IP_URL "http://ip-api.com/json/?fields=status,city&lang=en"

// ---------- 模式 / 省电 ----------
// 两种模式：对话（默认）与时钟桌面。时钟桌面可见时把整机功耗压下来：
//   背光 35%（对话模式恢复用户设定值）、CPU 上限 80MHz、隐藏聊天层（少刷屏）。
// 需要 CONFIG_PM_ENABLE=y 才能运行时改主频，否则只做背光和隐藏。
#define CLOCK_MODE_BRIGHTNESS 35
#define CLOCK_MODE_CPU_MHZ 80
#define CHAT_MODE_CPU_MHZ 240
