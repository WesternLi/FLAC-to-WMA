// pcm_decode.h - 把 FLAC 解码成交错 PCM
//
// 首选 Windows Media Foundation 的 Source Reader（Windows 10+ 自带 FLAC 解码器），
// 若系统不支持则回退到 ffmpeg.exe 解码成临时 WAV 再读取。
#pragma once

#include <memory>
#include <string>

#include "flac_meta.h"
#include "pcm.h"

// 进程内初始化 Media Foundation（只需调用一次）
bool MfInitialize(std::wstring& err);
void MfShutdown();

class FlacDecoder {
public:
    FlacDecoder();
    ~FlacDecoder();

    // info 为已解析的 FLAC 元数据，用于确定输出位深等。
    // targetSampleRate>0 时按该采样率解码（MF 会自动重采样，用于降采样到 WMA 有损上限）；0 = 用源采样率。
    bool Open(const std::wstring& path, const FlacInfo& info, uint32_t targetSampleRate,
              std::wstring& err);

    // 读取最多 maxBytes 字节的交错 PCM；到达文件尾 bytesRead 置 0。
    bool Read(uint8_t* buffer, size_t maxBytes, size_t& bytesRead, std::wstring& err);

    const PcmFormat& Format() const { return fmt_; }
    double DurationSec() const { return durationSec_; }
    void Close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    PcmFormat fmt_;
    double durationSec_ = 0.0;
};
