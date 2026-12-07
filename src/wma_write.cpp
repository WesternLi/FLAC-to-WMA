// wma_write.h 的实现
#include "util.h"

#include <mmreg.h>
#include <objbase.h>
#include <oleauto.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wmsdkidl.h>

#include <algorithm>
#include <cstring>

#include "wma_write.h"

#pragma comment(lib, "wmvcore.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "uuid.lib")

// wmsdkidl.h 未声明 WMCreateEditor，这里补上（wmvcore.dll 导出）
extern "C" HRESULT WINAPI WMCreateEditor(IWMMetadataEditor** ppEditor);

namespace {

// IWMHeaderInfo3::AddAttribute 的长度参数是 DWORD，但为兼容播放器，封面超过 2MB 时自动缩图
const size_t kMaxAttributeBytes = 2u * 1024 * 1024;

void AppendWarn(std::wstring& err, const std::wstring& w) {
    if (!err.empty()) err += L"；";
    err += w;
}

// 平铺 blob 读取 IWMMediaProps 的媒体类型（GetMediaType(NULL,&cb) 查询大小语义）
WM_MEDIA_TYPE* GetMT(IWMMediaProps* pProps) {
    DWORD cb = 0;
    if (FAILED(pProps->GetMediaType(NULL, &cb)) || cb == 0) return NULL;
    WM_MEDIA_TYPE* pmt = (WM_MEDIA_TYPE*)CoTaskMemAlloc(cb);
    if (!pmt) return NULL;
    if (FAILED(pProps->GetMediaType(pmt, &cb))) {
        CoTaskMemFree(pmt);
        return NULL;
    }
    return pmt;
}

}  // namespace

// ---------------- WMA 编码器 (IWMWriter) ----------------

struct WmaLosslessWriter::Impl {
    IWMProfileManager* pPM = nullptr;
    IWMProfile* pProfile = nullptr;
    IWMStreamConfig* pCfg = nullptr;
    IWMWriter* pWriter = nullptr;
    DWORD inputNum = 0;
    uint64_t framesWritten = 0;
    std::wstring path;
};

WmaLosslessWriter::WmaLosslessWriter() : impl_(new Impl) {}
WmaLosslessWriter::~WmaLosslessWriter() {
    if (impl_ && impl_->pWriter) Abort();
}

uint64_t WmaLosslessWriter::FramesWritten() const { return impl_ ? impl_->framesWritten : 0; }

const wchar_t* WmaLosslessWriter::codecName() const {
    switch (codec_) {
        case WmaCodec::Lossless: return L"WMA Lossless";
        case WmaCodec::WmaV9: return L"WMA V9 (有损)";
        case WmaCodec::WmaV8: return L"WMA V8 (有损)";
        default: return L"(无)";
    }
}

bool WmaLosslessWriter::Open(const std::wstring& outPath, const PcmFormat& fmt, bool allowLossy,
                             std::wstring& err) {
    if (!impl_) impl_.reset(new Impl);
    if (impl_->pWriter) {
        err = L"编码器已经打开";
        return false;
    }
    if (!fmt.valid()) {
        err = L"无效的音频格式";
        return false;
    }
    fmt_ = fmt;
    codec_ = WmaCodec::None;
    impl_->path = outPath;
    impl_->framesWritten = 0;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool needUninit = (hr == S_OK);

    hr = WMCreateProfileManager(&impl_->pPM);
    if (FAILED(hr)) {
        err = L"初始化 WMA 编码器失败（WMCreateProfileManager）：" + HrMessage(hr);
        return false;
    }
    IWMCodecInfo* pCI = nullptr;
    hr = impl_->pPM->QueryInterface(IID_IWMCodecInfo, (void**)&pCI);
    if (FAILED(hr)) {
        err = L"初始化 WMA 编码器失败（IWMCodecInfo）：" + HrMessage(hr);
        return false;
    }

    // 挑选编码配置（按优先级）：
    //  1) Lossless 且 rate/ch/bits 精确匹配 → 原样使用（文档要求枚举类型不修改）
    //  2) Lossless（任意格式）→ 适配到输入格式（无损本就支持任意 rate/ch/bits，含 192 kHz）
    //  3) 有损 V9/V8 且精确匹配 → 原样使用（需 allowLossy；有损码率阶梯固定，最高 48 kHz）
    IWMStreamConfig* exactLossless = nullptr;
    IWMStreamConfig* anyLossless = nullptr;
    IWMStreamConfig* exactLossy = nullptr;
    int lossyRank = 0;  // 2=V9 1=V8
    bool haveLossyExact = false;
    DWORD cCodecs = 0;
    pCI->GetCodecInfoCount(WMMEDIATYPE_Audio, &cCodecs);
    for (DWORD i = 0; i < cCodecs; i++) {
        DWORD cFmt = 0;
        pCI->GetCodecFormatCount(WMMEDIATYPE_Audio, i, &cFmt);
        for (DWORD j = 0; j < cFmt; j++) {
            IWMStreamConfig* c = nullptr;
            if (FAILED(pCI->GetCodecFormat(WMMEDIATYPE_Audio, i, j, &c))) continue;
            IWMMediaProps* mp = nullptr;
            if (SUCCEEDED(c->QueryInterface(__uuidof(IWMMediaProps), (void**)&mp))) {
                WM_MEDIA_TYPE* pmt = GetMT(mp);
                if (pmt && pmt->formattype == WMFORMAT_WaveFormatEx && pmt->cbFormat >= 18) {
                    WAVEFORMATEX* w = (WAVEFORMATEX*)pmt->pbFormat;
                    bool exact = (w->nSamplesPerSec == fmt.sampleRate && w->nChannels == fmt.channels &&
                                  w->wBitsPerSample == fmt.bitsPerSample);
                    if (w->wFormatTag == 0x163) {
                        if (exact && !exactLossless) { c->AddRef(); exactLossless = c; }
                        else if (!exact && !anyLossless) { c->AddRef(); anyLossless = c; }
                    } else if (w->wFormatTag == 0x162 || w->wFormatTag == 0x161) {
                        int r = (w->wFormatTag == 0x162) ? 2 : 1;
                        if (exact) {
                            haveLossyExact = true;
                            if (r > lossyRank) {
                                if (exactLossy) exactLossy->Release();
                                c->AddRef(); exactLossy = c; lossyRank = r;
                            }
                        }
                    }
                }
                if (pmt) CoTaskMemFree(pmt);
                mp->Release();
            }
            c->Release();
        }
    }
    pCI->Release();

    IWMStreamConfig* chosen = nullptr;
    if (exactLossless) {
        chosen = exactLossless;  // 原样使用
        codec_ = WmaCodec::Lossless;
    } else if (anyLossless) {
        // 适配无损配置到输入格式（无损支持任意 rate/ch/bits）
        IWMMediaProps* mp = nullptr;
        if (SUCCEEDED(anyLossless->QueryInterface(__uuidof(IWMMediaProps), (void**)&mp))) {
            WM_MEDIA_TYPE* pmt = GetMT(mp);
            if (pmt && pmt->formattype == WMFORMAT_WaveFormatEx && pmt->cbFormat >= 18) {
                WAVEFORMATEX* w = (WAVEFORMATEX*)pmt->pbFormat;
                w->nChannels = fmt.channels;
                w->nSamplesPerSec = fmt.sampleRate;
                w->wBitsPerSample = fmt.bitsPerSample;
                w->nBlockAlign = (WORD)fmt.blockAlign();
                w->nAvgBytesPerSec = fmt.bytesPerSecond();
                pmt->lSampleSize = fmt.blockAlign();
                mp->SetMediaType(pmt);
            }
            if (pmt) CoTaskMemFree(pmt);
            mp->Release();
        }
        chosen = anyLossless;
        codec_ = WmaCodec::Lossless;
    } else if (exactLossy && allowLossy) {
        chosen = exactLossy;
        codec_ = (lossyRank == 2) ? WmaCodec::WmaV9 : WmaCodec::WmaV8;
    }

    // 释放未选用的候选
    if (exactLossless && exactLossless != chosen) exactLossless->Release();
    if (anyLossless && anyLossless != chosen) anyLossless->Release();
    if (exactLossy && exactLossy != chosen) exactLossy->Release();

    if (!chosen) {
        if (haveLossyExact && !allowLossy) {
            err = L"本系统没有 WMA Lossless 编码器，仅有 WMA 有损。可勾选“允许降级为 WMA 有损”后重试。";
        } else if (fmt.sampleRate > 48000) {
            err = L"采样率 " + std::to_wstring(fmt.sampleRate) +
                  L" Hz 仅 WMA Lossless 支持（WMA 有损最高 48 kHz），但本系统没有 WMA Lossless 编码器，无法转换为 WMA。"
                  L"请在带 WMA Lossless 编码器的系统上运行，或改用其它无损格式。";
        } else {
            err = L"未找到匹配的 WMA 编码格式（" + std::to_wstring(fmt.sampleRate) + L" Hz / " +
                  std::to_wstring(fmt.channels) + L" 声道 / " + std::to_wstring(fmt.bitsPerSample) +
                  L" 位）：WMA 有损码率阶梯未覆盖该组合，且本系统无 WMA Lossless 编码器。";
        }
        if (needUninit) CoUninitialize();
        return false;
    }
    impl_->pCfg = chosen;  // 接管引用

    hr = impl_->pPM->CreateEmptyProfile(WMT_VER_9_0, &impl_->pProfile);
    if (SUCCEEDED(hr)) {
        impl_->pCfg->SetStreamNumber(1);
        hr = impl_->pProfile->AddStream(impl_->pCfg);
    }
    if (FAILED(hr)) {
        err = L"构建 WMA 编码 profile 失败：" + HrMessage(hr);
        Abort();
        return false;
    }

    hr = WMCreateWriter(nullptr, &impl_->pWriter);
    if (SUCCEEDED(hr)) hr = impl_->pWriter->SetProfile(impl_->pProfile);
    if (SUCCEEDED(hr)) hr = impl_->pWriter->SetOutputFilename(outPath.c_str());
    if (FAILED(hr)) {
        err = L"创建输出文件失败：" + HrMessage(hr);
        Abort();
        return false;
    }

    // 设置 PCM 输入格式
    IWMInputMediaProps* pInput = nullptr;
    hr = impl_->pWriter->GetInputProps(0, &pInput);
    if (SUCCEEDED(hr)) {
        WAVEFORMATEX wf = {};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = fmt.channels;
        wf.nSamplesPerSec = fmt.sampleRate;
        wf.wBitsPerSample = fmt.bitsPerSample;
        wf.nBlockAlign = (WORD)fmt.blockAlign();
        wf.nAvgBytesPerSec = fmt.bytesPerSecond();
        WM_MEDIA_TYPE mt = {};
        mt.majortype = WMMEDIATYPE_Audio;
        mt.subtype = WMMEDIASUBTYPE_PCM;
        mt.bFixedSizeSamples = TRUE;
        mt.lSampleSize = fmt.blockAlign();
        mt.formattype = WMFORMAT_WaveFormatEx;
        mt.cbFormat = sizeof(WAVEFORMATEX);
        mt.pbFormat = (BYTE*)&wf;
        if (SUCCEEDED(pInput->SetMediaType(&mt))) hr = impl_->pWriter->SetInputProps(0, pInput);
        else hr = E_FAIL;
        pInput->Release();
    }
    if (FAILED(hr)) {
        err = L"设置 WMA 编码输入格式失败：" + HrMessage(hr);
        Abort();
        return false;
    }

    hr = impl_->pWriter->BeginWriting();
    if (FAILED(hr)) {
        err = L"启动 WMA 编码失败：" + HrMessage(hr);
        Abort();
        return false;
    }
    return true;
}

bool WmaLosslessWriter::WritePcm(const uint8_t* data, size_t bytes, std::wstring& err) {
    if (!impl_ || !impl_->pWriter) {
        err = L"编码器未打开";
        return false;
    }
    if (bytes == 0) return true;
    if (bytes % fmt_.blockAlign() != 0) {
        err = L"内部错误：PCM 数据未按帧对齐";
        return false;
    }

    const size_t kMaxChunk = 1u << 20;
    size_t offset = 0;
    while (offset < bytes) {
        size_t chunk = (std::min)(kMaxChunk, bytes - offset);
        chunk -= chunk % fmt_.blockAlign();
        if (chunk == 0) break;

        uint64_t frames = chunk / fmt_.blockAlign();
        QWORD t = (QWORD)((double)impl_->framesWritten * 1e7 / (double)fmt_.sampleRate);

        INSSBuffer* pSampleRaw = nullptr;
        HRESULT hr = impl_->pWriter->AllocateSample((DWORD)chunk, &pSampleRaw);
        if (FAILED(hr)) {
            err = L"编码失败：" + HrMessage(hr);
            return false;
        }
        ComPtr<INSSBuffer> sample;
        sample.attach(pSampleRaw);
        BYTE* pData = nullptr;
        hr = sample->GetBuffer(&pData);
        if (FAILED(hr)) {
            err = L"编码失败：" + HrMessage(hr);
            return false;
        }
        memcpy(pData, data + offset, chunk);
        sample->SetLength((DWORD)chunk);

        hr = impl_->pWriter->WriteSample(0, t, 0, sample.get());
        if (FAILED(hr)) {
            err = L"编码失败：" + HrMessage(hr);
            return false;
        }

        impl_->framesWritten += frames;
        offset += chunk;
    }
    return true;
}

bool WmaLosslessWriter::Finish(std::wstring& err) {
    if (!impl_ || !impl_->pWriter) {
        err = L"编码器未打开";
        return false;
    }
    HRESULT hr = impl_->pWriter->EndWriting();
    if (FAILED(hr)) {
        err = L"写入输出文件失败：" + HrMessage(hr);
        Abort();
        return false;
    }
    impl_->pWriter->Release();
    impl_->pWriter = nullptr;
    return true;
}

void WmaLosslessWriter::Abort() {
    if (!impl_) return;
    if (impl_->pWriter) {
        impl_->pWriter->Release();
        impl_->pWriter = nullptr;
    }
    if (impl_->pCfg) {
        impl_->pCfg->Release();
        impl_->pCfg = nullptr;
    }
    if (impl_->pProfile) {
        impl_->pProfile->Release();
        impl_->pProfile = nullptr;
    }
    if (impl_->pPM) {
        impl_->pPM->Release();
        impl_->pPM = nullptr;
    }
    if (!impl_->path.empty()) {
        DeleteFileW(impl_->path.c_str());
        impl_->path.clear();
    }
    codec_ = WmaCodec::None;
}

// ---------------- WM/Picture 二进制 ----------------

namespace {

// WM/Picture 属性值布局（与 Windows Media Player 写入的格式一致）：
//   type(1) + 图片大小(4, LE) + MIME(UTF-16LE + NUL) + 描述(UTF-16LE + NUL) + 图片数据
std::vector<uint8_t> BuildPictureBlob(uint32_t type, const std::string& mime,
                                      const std::string& desc, const std::vector<uint8_t>& img) {
    std::vector<uint8_t> b;
    std::wstring wmime = Utf8ToWide(mime);
    std::wstring wdesc = Utf8ToWide(desc);
    b.reserve(32 + (wmime.size() + wdesc.size() + 2) * 2 + img.size());

    b.push_back((uint8_t)(type & 0xFF));
    uint32_t len = (uint32_t)img.size();
    b.insert(b.end(), (const uint8_t*)&len, (const uint8_t*)&len + 4);

    auto appendStr = [&b](const std::wstring& s) {
        for (wchar_t c : s) {
            uint16_t u = (uint16_t)c;
            b.push_back((uint8_t)(u & 0xFF));
            b.push_back((uint8_t)(u >> 8));
        }
        b.push_back(0);
        b.push_back(0);
    };
    appendStr(wmime);
    appendStr(wdesc);
    b.insert(b.end(), img.begin(), img.end());
    return b;
}

// 用 WIC 把图片重新编码为 JPEG（可缩小尺寸），用于塞进属性大小上限
bool WicShrinkToJpeg(const std::vector<uint8_t>& src, uint32_t maxDim, float quality,
                     std::vector<uint8_t>& out) {
    out.clear();

    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool needUninit = (hrCo == S_OK);

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IWICImagingFactory), (void**)factory.put());
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        return false;
    }

    ComPtr<IStream> srcStream;
    srcStream.attach(SHCreateMemStream(src.data(), (UINT)src.size()));
    if (!srcStream) {
        if (needUninit) CoUninitialize();
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromStream(srcStream.get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                          decoder.put());
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.put());
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        return false;
    }

    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    UINT nw = w, nh = h;
    if (w == 0 || h == 0) {
        if (needUninit) CoUninitialize();
        return false;
    }
    if (w > maxDim || h > maxDim) {
        double scale = (double)maxDim / (double)((w > h) ? w : h);
        nw = (UINT)(w * scale + 0.5);
        nh = (UINT)(h * scale + 0.5);
        if (nw == 0) nw = 1;
        if (nh == 0) nh = 1;
    }

    ComPtr<IWICBitmapScaler> scaler;
    hr = factory->CreateBitmapScaler(scaler.put());
    if (SUCCEEDED(hr)) {
        hr = scaler->Initialize(frame.get(), nw, nh, WICBitmapInterpolationModeFant);
    }
    IWICBitmapSource* source = scaler ? (IWICBitmapSource*)scaler.get() : (IWICBitmapSource*)frame.get();
    if (FAILED(hr)) source = (IWICBitmapSource*)frame.get();

    ComPtr<IStream> outStream;
    outStream.attach(SHCreateMemStream(nullptr, 0));
    if (!outStream) {
        if (needUninit) CoUninitialize();
        return false;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, encoder.put());
    if (SUCCEEDED(hr)) hr = encoder->Initialize(outStream.get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        return false;
    }

    ComPtr<IWICBitmapFrameEncode> fe;
    ComPtr<IPropertyBag2> opts;
    hr = encoder->CreateNewFrame(fe.put(), opts.put());
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        return false;
    }
    if (opts) {
        PROPBAG2 opt{};
        opt.pstrName = (LPOLESTR)L"ImageQuality";
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = quality;
        opts->Write(1, &opt, &v);
        VariantClear(&v);
    }
    fe->Initialize(opts.get());
    fe->SetSize(nw, nh);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    fe->SetPixelFormat(&fmt);
    hr = fe->WriteSource(source, nullptr);
    if (SUCCEEDED(hr)) hr = fe->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        return false;
    }

    STATSTG st{};
    outStream->Stat(&st, STATFLAG_NONAME);
    out.resize((size_t)st.cbSize.QuadPart);
    LARGE_INTEGER zero{};
    outStream->Seek(zero, STREAM_SEEK_SET, nullptr);
    ULONG got = 0;
    if (!out.empty()) outStream->Read(out.data(), (ULONG)out.size(), &got);
    out.resize(got);

    if (needUninit) CoUninitialize();
    return !out.empty();
}

}  // namespace

std::vector<uint8_t> BuildWmPictureBlob(const FlacPicture& pic, std::wstring& warn) {
    warn.clear();
    if (pic.data.empty()) return {};

    std::vector<uint8_t> blob = BuildPictureBlob(pic.type, pic.mime, pic.description, pic.data);
    if (blob.size() <= kMaxAttributeBytes) return blob;

    // 超过上限：用 WIC 压缩
    static const uint32_t kDims[] = {1000, 800, 600, 500, 400, 320, 240};
    for (uint32_t dim : kDims) {
        for (float q : {0.85f, 0.7f}) {
            std::vector<uint8_t> img;
            if (!WicShrinkToJpeg(pic.data, dim, q, img)) {
                warn = L"封面图片无法解码，已跳过";
                return {};
            }
            blob = BuildPictureBlob(pic.type, "image/jpeg", pic.description, img);
            if (blob.size() <= kMaxAttributeBytes) {
                warn = L"封面超过 WMA 标签大小限制，已自动压缩为 " + FormatSize(img.size());
                return blob;
            }
        }
    }
    warn = L"封面图片过大，无法压缩到 WMA 标签限制以内，已跳过";
    return {};
}

// ---------------- WMA Lossless 可用性检测 ----------------

bool WmaLosslessAvailable() {
    static int cached = -1;  // -1 未知，0 无，1 有
    if (cached >= 0) return cached == 1;
    cached = 0;

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool needUninit = (hrInit == S_OK);
    IWMProfileManager* pPM = nullptr;
    if (SUCCEEDED(WMCreateProfileManager(&pPM))) {
        IWMCodecInfo* pCI = nullptr;
        if (SUCCEEDED(pPM->QueryInterface(IID_IWMCodecInfo, (void**)&pCI))) {
            DWORD cCodecs = 0;
            pCI->GetCodecInfoCount(WMMEDIATYPE_Audio, &cCodecs);
            for (DWORD i = 0; i < cCodecs && cached == 0; i++) {
                DWORD cFmt = 0;
                pCI->GetCodecFormatCount(WMMEDIATYPE_Audio, i, &cFmt);
                for (DWORD j = 0; j < cFmt; j++) {
                    IWMStreamConfig* c = nullptr;
                    if (FAILED(pCI->GetCodecFormat(WMMEDIATYPE_Audio, i, j, &c))) continue;
                    IWMMediaProps* mp = nullptr;
                    if (SUCCEEDED(c->QueryInterface(__uuidof(IWMMediaProps), (void**)&mp))) {
                        WM_MEDIA_TYPE* pmt = GetMT(mp);
                        if (pmt && pmt->formattype == WMFORMAT_WaveFormatEx && pmt->cbFormat >= 18) {
                            if (((WAVEFORMATEX*)pmt->pbFormat)->wFormatTag == 0x163) cached = 1;
                        }
                        if (pmt) CoTaskMemFree(pmt);
                        mp->Release();
                    }
                    c->Release();
                    if (cached == 1) break;
                }
            }
            pCI->Release();
        }
        pPM->Release();
    }
    if (needUninit) CoUninitialize();
    return cached == 1;
}

// ---------------- 标签写入 ----------------

bool WmaWriteMetadata(const std::wstring& wmaPath,
                      const std::vector<std::pair<std::wstring, std::wstring>>& attributes,
                      const std::vector<FlacPicture>& pictures,
                      std::wstring& err) {
    err.clear();
    if (attributes.empty() && pictures.empty()) return true;

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool needUninit = (hrInit == S_OK);

    ComPtr<IWMMetadataEditor> editor;
    HRESULT hr = WMCreateEditor(editor.put());
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        err = L"创建元数据编辑器失败：" + HrMessage(hr);
        return false;
    }
    hr = editor->Open(wmaPath.c_str());
    if (FAILED(hr)) {
        if (needUninit) CoUninitialize();
        err = L"打开输出文件写入标签失败：" + HrMessage(hr);
        return false;
    }

    ComPtr<IWMHeaderInfo3> hi;
    hr = editor->QueryInterface(__uuidof(IWMHeaderInfo3), (void**)hi.put());
    if (FAILED(hr)) {
        editor->Close();
        if (needUninit) CoUninitialize();
        err = L"获取标签接口失败：" + HrMessage(hr);
        return false;
    }

    // 文本标签（每次输出都是全新文件，无需删除旧属性）
    for (const auto& kv : attributes) {
        const std::wstring& value = kv.second;
        if (value.empty()) continue;
        DWORD bytes = (DWORD)((value.size() + 1) * sizeof(wchar_t));
        if (bytes > kMaxAttributeBytes) {
            AppendWarn(err, L"标签 " + kv.first + L" 过长，已跳过");
            continue;
        }
        WORD idx = 0;
        hr = hi->AddAttribute(0, kv.first.c_str(), &idx, WMT_TYPE_STRING, 0,
                              (const BYTE*)value.c_str(), bytes);
        if (FAILED(hr)) AppendWarn(err, L"写入标签 " + kv.first + L" 失败：" + HrMessage(hr));
    }

    // 封面（WM/Picture 需传 WM_PICTURE 结构体，SDK 内部序列化为文件里的扁平格式）
    for (const auto& pic : pictures) {
        if (pic.data.empty()) continue;
        std::string mime = pic.mime.empty() ? "image/jpeg" : pic.mime;
        std::vector<uint8_t> img = pic.data;
        // 图片过大时用 WIC 压缩（保持文件合理大小）
        if (img.size() > kMaxAttributeBytes) {
            std::vector<uint8_t> shrunk;
            if (WicShrinkToJpeg(pic.data, 800, 0.85f, shrunk)) {
                img = std::move(shrunk);
                mime = "image/jpeg";
                AppendWarn(err, L"封面过大，已自动压缩为 " + FormatSize(img.size()));
            } else {
                AppendWarn(err, L"封面过大且压缩失败，已跳过");
                continue;
            }
        }
        std::wstring wMime = Utf8ToWide(mime);
        std::wstring wDesc = Utf8ToWide(pic.description);
        WM_PICTURE wp = {};
        wp.pwszMIMEType = (LPWSTR)wMime.c_str();
        wp.bPictureType = (BYTE)(pic.type & 0xFF);
        wp.pwszDescription = (LPWSTR)(wDesc.empty() ? L"" : wDesc.c_str());
        wp.dwDataLen = (DWORD)img.size();
        wp.pbData = img.empty() ? nullptr : img.data();

        WORD idx = 0;
        hr = hi->AddAttribute(0, g_wszWMPicture, &idx, WMT_TYPE_BINARY, 0, (const BYTE*)&wp,
                              (DWORD)sizeof(WM_PICTURE));
        if (FAILED(hr)) AppendWarn(err, L"写入封面失败：" + HrMessage(hr));
    }

    hr = editor->Flush();
    if (FAILED(hr)) AppendWarn(err, L"保存标签失败：" + HrMessage(hr));
    editor->Close();
    if (needUninit) CoUninitialize();
    return SUCCEEDED(hr);
}
