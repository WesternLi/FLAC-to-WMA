// pcm_decode.h 的实现
#include "pcm_decode.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <vector>

#include "util.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

namespace {

bool g_mfStarted = false;

// ---------------- ffmpeg 回退：临时 WAV ----------------

std::wstring FindFfmpeg() {
    wchar_t modPath[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, modPath, MAX_PATH);
    std::wstring cand = PathJoin(PathDirectory(modPath), L"ffmpeg.exe");
    if (FileExists(cand)) return cand;

    wchar_t found[MAX_PATH] = L"";
    DWORD r = SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, found, nullptr);
    if (r > 0 && r < MAX_PATH) return found;
    return std::wstring();
}

bool RunProcess(const std::wstring& cmdLine, DWORD& exitCode) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdLine;
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// 读取 WAV 文件头，定位 data 块
struct WavInfo {
    uint32_t channels = 0;
    uint32_t sampleRate = 0;
    uint32_t bitsPerSample = 0;
    uint32_t blockAlign = 0;
    uint64_t dataOffset = 0;
    uint64_t dataBytes = 0;
};

bool ParseWavHeader(HANDLE h, WavInfo& w) {
    auto rd = [&](void* buf, DWORD n) -> bool {
        DWORD got = 0, done = 0;
        uint8_t* p = (uint8_t*)buf;
        while (done < n) {
            if (!ReadFile(h, p + done, n - done, &got, nullptr) || got == 0) return false;
            done += got;
        }
        return true;
    };
    uint8_t hdr[12];
    if (!rd(hdr, 12) || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) return false;

    bool haveFmt = false;
    for (;;) {
        uint8_t ch[8];
        if (!rd(ch, 8)) return false;
        uint32_t size = (uint32_t)ch[4] | ((uint32_t)ch[5] << 8) | ((uint32_t)ch[6] << 16) |
                        ((uint32_t)ch[7] << 24);
        if (memcmp(ch, "fmt ", 4) == 0) {
            std::vector<uint8_t> fmt(size < 64 ? size : 64);
            if (!rd(fmt.data(), (DWORD)fmt.size())) return false;
            if (size > fmt.size()) SetFilePointer(h, (LONG)(size - fmt.size()), nullptr, FILE_CURRENT);
            if (fmt.size() < 16) return false;
            w.channels = (uint32_t)fmt[2] | ((uint32_t)fmt[3] << 8);
            w.sampleRate = (uint32_t)fmt[4] | ((uint32_t)fmt[5] << 8) | ((uint32_t)fmt[6] << 16) |
                           ((uint32_t)fmt[7] << 24);
            w.blockAlign = (uint32_t)fmt[12] | ((uint32_t)fmt[13] << 8);
            w.bitsPerSample = (uint32_t)fmt[14] | ((uint32_t)fmt[15] << 8);
            haveFmt = true;
        } else if (memcmp(ch, "data", 4) == 0) {
            LARGE_INTEGER pos;
            if (!haveFmt) return false;
            SetFilePointerEx(h, LARGE_INTEGER{}, &pos, FILE_CURRENT);
            w.dataOffset = (uint64_t)pos.QuadPart;
            w.dataBytes = size;
            return true;
        } else {
            // 跳过未知块（块按字对齐）
            LONG skip = (LONG)((size + 1) & ~1u);
            SetFilePointer(h, skip, nullptr, FILE_CURRENT);
        }
    }
}

}  // namespace

bool MfInitialize(std::wstring& err) {
    if (g_mfStarted) return true;
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr)) {
        err = L"Media Foundation 初始化失败：" + HrMessage(hr);
        return false;
    }
    g_mfStarted = true;
    return true;
}

void MfShutdown() {
    if (g_mfStarted) {
        MFShutdown();
        g_mfStarted = false;
    }
}

// ---------------- FlacDecoder ----------------

struct FlacDecoder::Impl {
    int mode = 0;  // 0 = Media Foundation，1 = 临时 WAV

    // Media Foundation
    ComPtr<IMFSourceReader> reader;
    bool mfEof = false;

    // WAV 回退
    HANDLE wav = INVALID_HANDLE_VALUE;
    uint64_t wavRemaining = 0;
    std::wstring tempWav;

    // MF 解码：大样本的剩余字节暂存，留到下次 Read
    std::vector<uint8_t> leftover;
    size_t leftoverPos = 0;

    // 统计
    uint64_t totalFrames = 0;
};

FlacDecoder::FlacDecoder() : impl_(new Impl) {}
FlacDecoder::~FlacDecoder() { Close(); }

void FlacDecoder::Close() {
    if (!impl_) return;
    impl_->reader.Reset();
    if (impl_->wav != INVALID_HANDLE_VALUE) {
        CloseHandle(impl_->wav);
        impl_->wav = INVALID_HANDLE_VALUE;
    }
    if (!impl_->tempWav.empty()) {
        DeleteFileW(impl_->tempWav.c_str());
        impl_->tempWav.clear();
    }
}

bool FlacDecoder::Open(const std::wstring& path, const FlacInfo& info, uint32_t targetSampleRate,
                       std::wstring& err) {
    Close();

    // WMA Lossless 只支持 16/24 位：小于等于 16 位用 16 位，超过 16 位用 24 位容器
    uint16_t outBits = (info.bitsPerSample <= 16) ? 16 : 24;

    PcmFormat want;
    want.sampleRate = targetSampleRate ? targetSampleRate : info.sampleRate;
    want.channels = info.channels;
    want.bitsPerSample = outBits;

    // ---------- 尝试 Media Foundation ----------
    if (MfInitialize(err)) {
        IMFSourceReader* raw = nullptr;
        HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &raw);
        if (SUCCEEDED(hr)) {
            ComPtr<IMFSourceReader> reader;
            reader.attach(raw);
            reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
            reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);

            IMFMediaType* t = nullptr;
            hr = MFCreateMediaType(&t);
            ComPtr<IMFMediaType> pmt;
            pmt.attach(t);
            bool typeOk = SUCCEEDED(hr);
            if (typeOk) typeOk = SUCCEEDED(pmt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
            if (typeOk) typeOk = SUCCEEDED(pmt->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM));
            if (typeOk) typeOk = SUCCEEDED(pmt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, outBits));
            if (typeOk) typeOk = SUCCEEDED(pmt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, want.sampleRate));
            if (typeOk) typeOk = SUCCEEDED(pmt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, want.channels));
            if (typeOk) typeOk = SUCCEEDED(pmt->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, want.blockAlign()));
            if (typeOk)
                typeOk = SUCCEEDED(pmt->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, want.bytesPerSecond()));
            if (typeOk) typeOk = SUCCEEDED(pmt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));

            if (typeOk) {
                hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr,
                                                  pmt.get());
                typeOk = SUCCEEDED(hr);
            }

            if (typeOk) {
                // 读回实际生效的格式
                ComPtr<IMFMediaType> cur;
                hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, cur.put());
                if (SUCCEEDED(hr)) {
                    UINT32 v = 0;
                    if (SUCCEEDED(cur->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)))
                        fmt_.sampleRate = v;
                    if (SUCCEEDED(cur->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)))
                        fmt_.channels = (uint16_t)v;
                    if (SUCCEEDED(cur->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &v)))
                        fmt_.bitsPerSample = (uint16_t)v;
                }

                // 时长（可选）
                PROPVARIANT var;
                PropVariantInit(&var);
                hr = reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION,
                                                      &var);
                if (SUCCEEDED(hr) && var.vt == VT_UI8) durationSec_ = var.uhVal.QuadPart / 1e7;
                PropVariantClear(&var);
                if (durationSec_ <= 0.0) durationSec_ = info.DurationSec();

                impl_->reader.attach(reader.detach());
                impl_->mode = 0;
                impl_->mfEof = false;
                impl_->totalFrames =
                    (fmt_.sampleRate > 0) ? (uint64_t)(durationSec_ * fmt_.sampleRate + 0.5) : 0;
                return true;
            }
        }
    }

    // ---------- 回退：ffmpeg 解码到临时 WAV ----------
    std::wstring ffmpeg = FindFfmpeg();
    if (ffmpeg.empty()) {
        err = L"无法解码该 FLAC（系统缺少 FLAC 解码支持，且未找到 ffmpeg.exe）";
        return false;
    }

    wchar_t tmpDir[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmpDir);
    wchar_t tmpName[MAX_PATH] = L"";
    if (GetTempFileNameW(tmpDir, L"f2w", 0, tmpName) == 0) {
        err = L"无法创建临时文件";
        return false;
    }
    std::wstring tempWav = tmpName;

    std::wstring codec = (outBits == 24) ? L"pcm_s24le" : L"pcm_s16le";
    std::wstring cmd = L"\"" + ffmpeg + L"\" -y -v error -i \"" + path + L"\" -map 0:a:0 -c:a " +
                       codec + L" -f wav \"" + tempWav + L"\"";

    DWORD exitCode = 1;
    if (!RunProcess(cmd, exitCode) || exitCode != 0) {
        DeleteFileW(tempWav.c_str());
        err = L"ffmpeg 解码失败（exit code " + std::to_wstring(exitCode) + L"）";
        return false;
    }

    HANDLE h = CreateFileW(tempWav.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    WavInfo wi;
    bool ok = (h != INVALID_HANDLE_VALUE) && ParseWavHeader(h, wi);
    if (!ok) {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        DeleteFileW(tempWav.c_str());
        err = L"解析 ffmpeg 输出的 WAV 失败";
        return false;
    }

    fmt_.sampleRate = wi.sampleRate;
    fmt_.channels = (uint16_t)wi.channels;
    fmt_.bitsPerSample = (uint16_t)wi.bitsPerSample;
    durationSec_ = (fmt_.bytesPerSecond() > 0)
                       ? (double)wi.dataBytes / (double)fmt_.bytesPerSecond()
                       : 0.0;

    impl_->mode = 1;
    impl_->wav = h;
    impl_->wavRemaining = wi.dataBytes;
    impl_->tempWav = tempWav;
    impl_->totalFrames =
        (fmt_.blockAlign() > 0) ? (wi.dataBytes / fmt_.blockAlign()) : 0;
    SetFilePointer(h, (LONG)wi.dataOffset, nullptr, FILE_BEGIN);
    return true;
}

bool FlacDecoder::Read(uint8_t* buffer, size_t maxBytes, size_t& bytesRead, std::wstring& err) {
    bytesRead = 0;
    if (!impl_) return false;

    if (impl_->mode == 0) {
        if (!impl_->reader) return false;
        // 先排空上次大样本的剩余
        while (impl_->leftoverPos < impl_->leftover.size() && bytesRead < maxBytes) {
            size_t avail = impl_->leftover.size() - impl_->leftoverPos;
            size_t space = maxBytes - bytesRead;
            size_t n = (avail < space) ? avail : space;
            memcpy(buffer + bytesRead, impl_->leftover.data() + impl_->leftoverPos, n);
            bytesRead += n;
            impl_->leftoverPos += n;
        }
        if (impl_->leftoverPos >= impl_->leftover.size()) {
            impl_->leftover.clear();
            impl_->leftoverPos = 0;
        }
        if (bytesRead >= maxBytes) return true;

        while (bytesRead < maxBytes && !impl_->mfEof) {
            DWORD flags = 0;
            DWORD actualStream = 0;
            LONGLONG timestamp = 0;
            IMFSample* sampleRaw = nullptr;
            HRESULT hr = impl_->reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0,
                                                   &actualStream, &flags,
                                                   &timestamp, &sampleRaw);
            if (FAILED(hr)) {
                err = L"解码失败：" + HrMessage(hr);
                return false;
            }
            ComPtr<IMFSample> sample;
            sample.attach(sampleRaw);

            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                impl_->mfEof = true;
                break;
            }
            if (flags & (MF_SOURCE_READERF_STREAMTICK | MF_SOURCE_READERF_NEWSTREAM |
                         MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED |
                         MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) {
                continue;
            }
            if (!sample) continue;

            ComPtr<IMFMediaBuffer> buf;
            hr = sample->ConvertToContiguousBuffer(buf.put());
            if (FAILED(hr)) {
                err = L"解码失败：" + HrMessage(hr);
                return false;
            }
            BYTE* data = nullptr;
            DWORD maxLen = 0, curLen = 0;
            hr = buf->Lock(&data, &maxLen, &curLen);
            if (FAILED(hr)) {
                err = L"解码失败：" + HrMessage(hr);
                return false;
            }
            size_t space = maxBytes - bytesRead;
            size_t copyLen = (curLen < space) ? curLen : space;
            memcpy(buffer + bytesRead, data, copyLen);
            bytesRead += copyLen;
            if (copyLen < curLen) {
                // 样本比缓冲剩余空间大：存下剩余，下次 Read 再取
                impl_->leftover.assign(data + copyLen, data + curLen);
                impl_->leftoverPos = 0;
            }
            buf->Unlock();
        }
        return true;
    }

    // WAV 回退
    if (impl_->wav == INVALID_HANDLE_VALUE) return false;
    size_t toRead = maxBytes;
    if ((uint64_t)toRead > impl_->wavRemaining) toRead = (size_t)impl_->wavRemaining;
    if (toRead == 0) return true;  // EOF
    DWORD got = 0;
    if (!ReadFile(impl_->wav, buffer, (DWORD)toRead, &got, nullptr)) {
        err = L"读取解码数据失败";
        return false;
    }
    impl_->wavRemaining -= got;
    bytesRead = got;
    return true;
}
