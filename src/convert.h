// convert.h - 单个文件的 FLAC -> WMA Lossless 转换流程
#pragma once

#include <cstdint>
#include <functional>
#include <string>

struct ConvertOptions {
    std::wstring outDir;     // 空 = 输出到源文件所在目录
    bool writeTags = true;   // 写入标题、艺术家等标签
    bool writeCover = true;  // 写入内嵌专辑封面
    bool overwrite = false;  // 覆盖已存在的输出文件
    bool allowLossy = false; // 无损编码器不可用时是否降级为 WMA 有损
};

struct ConvertResult {
    bool ok = false;
    bool cancelled = false;
    std::wstring outPath;    // 成功时为输出文件路径
    std::wstring error;      // 失败原因；成功时可能带有警告信息
    std::wstring codecName;  // 实际使用的编码（如 "WMA Lossless" / "WMA V9 (有损)"）
    double durationSec = 0.0;  // 音频时长
    double elapsedSec = 0.0;   // 转换耗时
    uint64_t outBytes = 0;     // 输出文件大小
};

// 进度回调：参数为 0.0-1.0（未知时为 -1）；返回 false 表示请求取消
typedef std::function<bool(double)> ConvertProgressFn;

ConvertResult ConvertFlacToWma(const std::wstring& flacPath, const ConvertOptions& opt,
                               const ConvertProgressFn& progress);
