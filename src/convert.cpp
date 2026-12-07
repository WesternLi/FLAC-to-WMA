// convert.h 的实现
#include "convert.h"

#include <vector>

#include "flac_meta.h"
#include "pcm.h"
#include "pcm_decode.h"
#include "util.h"
#include "wma_write.h"

namespace {

void AddTag(std::vector<std::pair<std::wstring, std::wstring>>& attrs, const wchar_t* name,
            const std::string& utf8Value) {
    if (utf8Value.empty()) return;
    attrs.emplace_back(name, Utf8ToWide(utf8Value));
}

// "3" + "12" -> "3/12"
std::string WithTotal(const std::string& value, const std::string& total) {
    if (value.empty() || total.empty()) return value;
    return value + "/" + total;
}

std::string FirstNonEmpty(const FlacInfo& info, const char* a, const char* b) {
    std::string v = info.Tag(a);
    if (!v.empty()) return v;
    return info.Tag(b);
}

}  // namespace

ConvertResult ConvertFlacToWma(const std::wstring& flacPath, const ConvertOptions& opt,
                               const ConvertProgressFn& progress) {
    ConvertResult res;
    res.outPath = PathChangeExt(flacPath, L".wma");
    if (!opt.outDir.empty()) {
        res.outPath = PathJoin(opt.outDir, PathBaseName(flacPath) + L".wma");
    }

    ULONGLONG t0 = GetTickCount64();

    auto finish = [&](bool ok) -> ConvertResult {
        res.ok = ok;
        res.elapsedSec = (GetTickCount64() - t0) / 1000.0;
        return res;
    };

    // ---- 输出目录 / 覆盖检查 ----
    std::wstring outDir = PathDirectory(res.outPath);
    if (!outDir.empty() && !EnsureDirectory(outDir)) {
        res.error = L"无法创建输出目录：" + outDir;
        return finish(false);
    }
    if (FileExists(res.outPath) && !opt.overwrite) {
        res.error = L"输出文件已存在（可勾选“覆盖已存在的文件”）";
        return finish(false);
    }
    if (FileExists(res.outPath)) {
        DeleteFileW(res.outPath.c_str());
    }

    // ---- 读取 FLAC 元数据 ----
    FlacInfo info;
    std::wstring err;
    if (!FlacReadInfo(flacPath, info, err)) {
        res.error = err;
        return finish(false);
    }
    res.durationSec = info.DurationSec();

    // ---- 决定目标采样率（高解析度 + 无损不可用 + 允许有损 → 降采样到 WMA 有损上限）----
    uint32_t targetRate = info.sampleRate;
    bool downsampled = false;
    if (!WmaLosslessAvailable() && opt.allowLossy && info.sampleRate > 48000) {
        // WMA 有损最高 48 kHz；44.1k 系列保持 44.1k，其余降到 48k
        targetRate = (info.sampleRate == 88200 || info.sampleRate == 176400) ? 44100 : 48000;
        downsampled = true;
    }

    // ---- 解码 ----
    FlacDecoder decoder;
    if (!decoder.Open(flacPath, info, targetRate, err)) {
        res.error = err;
        return finish(false);
    }
    const PcmFormat fmt = decoder.Format();
    res.durationSec = decoder.DurationSec();

    // ---- 编码 ----
    WmaLosslessWriter writer;
    if (!writer.Open(res.outPath, fmt, opt.allowLossy, err)) {
        res.error = err;
        decoder.Close();
        return finish(false);
    }
    res.codecName = writer.codecName();

    size_t kBufBytes = 256 * 1024;
    kBufBytes -= kBufBytes % fmt.blockAlign();  // 按帧对齐，保证每次 Read 返回整数帧
    if (kBufBytes == 0) kBufBytes = fmt.blockAlign();
    std::vector<uint8_t> buf(kBufBytes);
    uint64_t totalFrames = (info.totalSamples > 0)
                               ? info.totalSamples
                               : (uint64_t)(res.durationSec * fmt.sampleRate + 0.5);
    bool cancelled = false;

    for (;;) {
        size_t got = 0;
        if (!decoder.Read(buf.data(), buf.size(), got, err)) {
            writer.Abort();
            decoder.Close();
            res.error = err;
            return finish(false);
        }
        if (got == 0) break;

        if (!writer.WritePcm(buf.data(), got, err)) {
            writer.Abort();
            decoder.Close();
            res.error = err;
            return finish(false);
        }

        if (progress) {
            double frac = -1.0;
            if (totalFrames > 0) {
                frac = (double)writer.FramesWritten() / (double)totalFrames;
                if (frac > 1.0) frac = 1.0;
            }
            if (!progress(frac)) {
                cancelled = true;
                break;
            }
        }
    }
    decoder.Close();

    if (cancelled) {
        writer.Abort();
        res.cancelled = true;
        res.error = L"已取消";
        return finish(false);
    }

    if (!writer.Finish(err)) {
        res.error = err;
        return finish(false);
    }

    // ---- 写入标签与封面 ----
    std::wstring warn;
    if (opt.writeTags || opt.writeCover) {
        std::vector<std::pair<std::wstring, std::wstring>> attrs;
        if (opt.writeTags) {
            AddTag(attrs, L"Title", info.Tag("TITLE"));
            AddTag(attrs, L"Author", info.Tag("ARTIST"));
            AddTag(attrs, L"WM/AlbumTitle", info.Tag("ALBUM"));
            AddTag(attrs, L"WM/AlbumArtist", info.Tag("ALBUMARTIST"));
            AddTag(attrs, L"WM/Composer", info.Tag("COMPOSER"));
            AddTag(attrs, L"WM/Genre", info.Tag("GENRE"));
            AddTag(attrs, L"WM/Year", FirstNonEmpty(info, "DATE", "YEAR"));
            AddTag(attrs, L"WM/TrackNumber",
                   WithTotal(info.Tag("TRACKNUMBER"),
                             FirstNonEmpty(info, "TOTALTRACKS", "TRACKTOTAL")));
            AddTag(attrs, L"WM/PartOfSet",
                   WithTotal(info.Tag("DISCNUMBER"),
                             FirstNonEmpty(info, "TOTALDISCS", "DISCTOTAL")));
            AddTag(attrs, L"Description", info.Tag("COMMENT"));
            AddTag(attrs, L"Copyright", info.Tag("COPYRIGHT"));
            AddTag(attrs, L"WM/Publisher", FirstNonEmpty(info, "PUBLISHER", "LABEL"));
            AddTag(attrs, L"WM/Lyrics", FirstNonEmpty(info, "LYRICS", "UNSYNCEDLYRICS"));
            AddTag(attrs, L"WM/ISRC", info.Tag("ISRC"));
        }
        std::vector<FlacPicture> pics;
        if (opt.writeCover) {
            // 优先封面正面（type 3），否则取第一张
            for (const auto& p : info.pictures) {
                if (p.type == 3) {
                    pics.push_back(p);
                    break;
                }
            }
            if (pics.empty() && !info.pictures.empty()) pics.push_back(info.pictures[0]);
        }
        if (!attrs.empty() || !pics.empty()) {
            if (!WmaWriteMetadata(res.outPath, attrs, pics, warn)) {
                res.error = warn;  // 失败原因
                return finish(false);
            }
        }
    }

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(res.outPath.c_str(), GetFileExInfoStandard, &fad)) {
        res.outBytes = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    }
    if (downsampled) {
        std::wstring note = L"源 " + std::to_wstring(info.sampleRate) + L" Hz 已降采样至 " +
                           std::to_wstring(targetRate) + L" Hz 并转 WMA 有损（本机无 WMA Lossless 编码器）";
        warn = warn.empty() ? note : (note + L"；" + warn);
    }
    res.error = warn;  // 成功时也可能带有警告（如封面被压缩）
    return finish(true);
}
