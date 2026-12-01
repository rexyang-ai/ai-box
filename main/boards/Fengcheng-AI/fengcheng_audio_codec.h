#ifndef _FENGCHENG_AUDIO_CODEC_H
#define _FENGCHENG_AUDIO_CODEC_H

#include <driver/i2s_std.h>

#include <cstdint>
#include <vector>

#include "audio/codecs/no_audio_codec.h"

// 原厂 AIVoxAudioCodec::Read（IROM 0x4202306b，样本循环 0x420230bc）：
//   l32i  a8, a8, 0     ; 取一个 32bit I2S 采样
//   srai  a8, a8, 14    ; 右移 14 位压成 16bit
//   ...                 ; 夹到 [-0x7FFF, 0x7FFF] 后 s16i 写回
// 上游 NoAudioCodec 用的是 >>12（多放大 4 倍），正常人声会被推到削顶，
// 服务端收到的是方波，STT 无法识别，所以这里按原厂的 >>14 走。
class FengchengAudioCodec : public NoAudioCodecSimplex {
public:
    FengchengAudioCodec(int input_sample_rate, int output_sample_rate, gpio_num_t spk_bclk,
                        gpio_num_t spk_ws, gpio_num_t spk_dout, gpio_num_t mic_sck,
                        gpio_num_t mic_ws, gpio_num_t mic_din)
        : NoAudioCodecSimplex(input_sample_rate, output_sample_rate, spk_bclk, spk_ws, spk_dout,
                              mic_sck, mic_ws, mic_din) {}

protected:
    int Read(int16_t* dest, int samples) override {
        size_t bytes_read = 0;
        constexpr uint32_t kReadTimeoutMs = 200;

        std::vector<int32_t> bit32_buffer(samples);
        if (i2s_channel_read(rx_handle_, bit32_buffer.data(), samples * sizeof(int32_t),
                             &bytes_read, kReadTimeoutMs) != ESP_OK) {
            return 0;
        }

        samples = bytes_read / sizeof(int32_t);
        for (int i = 0; i < samples; i++) {
            int32_t raw = bit32_buffer[i];
            int32_t value = raw >> 14;
            dest[i] = (value > INT16_MAX) ? INT16_MAX
                                          : (value < -INT16_MAX) ? -INT16_MAX : (int16_t)value;
        }

        return samples;
    }
};

#endif  // _FENGCHENG_AUDIO_CODEC_H
