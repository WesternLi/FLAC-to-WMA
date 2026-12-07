// pcm.h - 交错 PCM 音频格式描述
#pragma once

#include <cstdint>

struct PcmFormat {
    uint32_t sampleRate = 44100;   // 采样率 (Hz)
    uint16_t channels = 2;         // 声道数
    uint16_t bitsPerSample = 16;   // 位深（16 或 24）

    uint32_t bytesPerSample() const { return ((uint32_t)bitsPerSample + 7u) / 8u; }
    uint32_t blockAlign() const { return (uint32_t)channels * bytesPerSample(); }
    uint32_t bytesPerSecond() const { return sampleRate * blockAlign(); }

    bool valid() const { return sampleRate > 0 && channels > 0 && bitsPerSample > 0; }
};
