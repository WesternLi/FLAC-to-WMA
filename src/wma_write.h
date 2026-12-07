// wma_write.h - WMA 编码与元数据（标签 + 专辑封面）写入
//
// 编码：Windows Media Format SDK 的 IWMWriter（wmvcore.dll）
//   - 优先 WMA Lossless（tag 0x163）；若系统无无损编码器且允许降级，则用 WMA V9/V8（有损）
//   - 注意：现代 Windows 往往只有 WMA 有损编码器，无损需检测后决定
// 元数据：IWMMetadataEditor（同一 wmvcore.dll）
// 封面：按 WMP 实际使用的 WM/Picture 二进制布局写入：
//       type(1字节) + 图片大小(4字节LE) + MIME(UTF-16LE\0) + 描述(UTF-16LE\0) + 图片数据
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "flac_meta.h"
#include "pcm.h"

enum class WmaCodec { None, Lossless, WmaV9, WmaV8 };

// WMA 编码器
class WmaLosslessWriter {
public:
    WmaLosslessWriter();
    ~WmaLosslessWriter();

    // outPath 必须是 .wma / .asf 路径。
    // allowLossy：系统缺少 WMA Lossless 编码器时，是否降级为 WMA 有损；否则报错。
    bool Open(const std::wstring& outPath, const PcmFormat& fmt, bool allowLossy, std::wstring& err);
    // 写入交错 PCM（bytes 必须是 blockAlign 的整数倍）
    bool WritePcm(const uint8_t* data, size_t bytes, std::wstring& err);
    // 结束编码并关闭文件
    bool Finish(std::wstring& err);
    // 中止并删除输出文件
    void Abort();

    uint64_t FramesWritten() const;
    WmaCodec codec() const { return codec_; }
    bool IsLossless() const { return codec_ == WmaCodec::Lossless; }
    const wchar_t* codecName() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    PcmFormat fmt_;
    WmaCodec codec_ = WmaCodec::None;
};

// 标签写入：attributes 为 WMA 属性名 -> 值（如 L"WM/AlbumTitle" -> L"专辑名"），
// pictures 为内嵌封面（写入 WM/Picture，超过大小限制时自动缩图）。
// 成功返回 true；err 中可能带有警告信息。
bool WmaWriteMetadata(const std::wstring& wmaPath,
                      const std::vector<std::pair<std::wstring, std::wstring>>& attributes,
                      const std::vector<FlacPicture>& pictures,
                      std::wstring& err);

// 生成 WM/Picture 属性的二进制内容（必要时自动缩小图片）。失败返回空数组。
std::vector<uint8_t> BuildWmPictureBlob(const FlacPicture& pic, std::wstring& warn);

// 系统是否有 WMA Lossless(0x163) 编码器（决定是否需要为有损降采样）
bool WmaLosslessAvailable();
