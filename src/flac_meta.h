// flac_meta.h - 解析 FLAC 文件自带的元数据（STREAMINFO / VORBIS_COMMENT / PICTURE）
//
// 不依赖任何第三方库，直接按 FLAC 规范读取元数据块，
// 用于把标题、艺术家、专辑封面等信息搬到 WMA Lossless 文件里。
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// FLAC 内嵌图片（PICTURE 元数据块）
struct FlacPicture {
    uint32_t type = 3;                  // 3 = 封面(正面)，4 = 封面(背面)……与 ID3 APIC 一致
    std::string mime;                   // 例如 "image/jpeg"
    std::string description;            // UTF-8 描述，通常为空
    std::vector<uint8_t> data;          // 图片原始字节
};

// FLAC 文件的元数据信息
struct FlacInfo {
    uint32_t sampleRate = 0;            // 采样率 (Hz)
    uint16_t channels = 0;              // 声道数
    uint16_t bitsPerSample = 0;         // 位深
    uint64_t totalSamples = 0;          // 总采样点数（每声道）
    std::vector<std::pair<std::string, std::string>> tags;  // Vorbis 注释，键已转为大写
    std::vector<FlacPicture> pictures;  // 内嵌图片

    bool valid = false;

    double DurationSec() const {
        if (sampleRate == 0 || totalSamples == 0) return 0.0;
        return (double)totalSamples / (double)sampleRate;
    }
    // 查找标签（key 不区分大小写），找不到返回空串
    std::string Tag(const char* key) const;
};

// 读取 FLAC 元数据；失败返回 false 并在 err 中给出原因。
bool FlacReadInfo(const std::wstring& path, FlacInfo& info, std::wstring& err);
