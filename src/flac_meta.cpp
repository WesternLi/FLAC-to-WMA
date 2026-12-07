// flac_meta.h 的实现：FLAC 元数据块解析
#include "flac_meta.h"

#include "util.h"

namespace {

// 大端读取
uint32_t RdBE32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

bool ReadExact(HANDLE h, void* buf, DWORD len) {
    uint8_t* p = (uint8_t*)buf;
    DWORD done = 0;
    while (done < len) {
        DWORD got = 0;
        if (!ReadFile(h, p + done, len - done, &got, nullptr) || got == 0) return false;
        done += got;
    }
    return true;
}

// 从 VORBIS_COMMENT / PICTURE 数据块中安全读取小端 u32
struct ByteCursor {
    const uint8_t* p;
    size_t len;
    size_t pos = 0;

    bool U32LE(uint32_t& v) {
        if (pos + 4 > len) return false;
        v = (uint32_t)p[pos] | ((uint32_t)p[pos + 1] << 8) | ((uint32_t)p[pos + 2] << 16) |
            ((uint32_t)p[pos + 3] << 24);
        pos += 4;
        return true;
    }
    bool U32BE(uint32_t& v) {
        if (pos + 4 > len) return false;
        v = RdBE32(p + pos);
        pos += 4;
        return true;
    }
    bool Bytes(size_t n, const uint8_t*& out) {
        if (pos + n > len) return false;
        out = p + pos;
        pos += n;
        return true;
    }
};

}  // namespace

std::string FlacInfo::Tag(const char* key) const {
    std::string k = ToUpperAscii(key);
    for (const auto& t : tags) {
        if (t.first == k) return t.second;
    }
    return std::string();
}

bool FlacReadInfo(const std::wstring& path, FlacInfo& info, std::wstring& err) {
    info = FlacInfo();

    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"无法打开文件：" + HrMessage(HRESULT_FROM_WIN32(GetLastError()));
        return false;
    }

    auto fail = [&](const wchar_t* msg) {
        CloseHandle(h);
        err = msg;
        return false;
    };

    uint8_t magic[4];
    if (!ReadExact(h, magic, 4) || memcmp(magic, "fLaC", 4) != 0) {
        return fail(L"不是 FLAC 文件（缺少 fLaC 标识）");
    }

    // 逐个读取元数据块；最后一块的最高位置 1
    for (;;) {
        uint8_t hdr[4];
        if (!ReadExact(h, hdr, 4)) return fail(L"读取 FLAC 元数据失败（文件可能已损坏）");

        bool last = (hdr[0] & 0x80) != 0;
        int type = hdr[0] & 0x7F;
        uint32_t len = ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | (uint32_t)hdr[3];

        // 元数据块最大 16MB，防止异常文件导致内存暴涨
        if (len > 16u * 1024 * 1024) return fail(L"FLAC 元数据块过大，文件可能已损坏");

        std::vector<uint8_t> data(len);
        if (len > 0 && !ReadExact(h, data.data(), len)) return fail(L"读取 FLAC 元数据失败");

        ByteCursor cur{data.data(), data.size(), 0};

        switch (type) {
            case 0: {  // STREAMINFO
                if (len < 34) break;
                const uint8_t* p = data.data() + 10;
                info.sampleRate = ((uint32_t)p[0] << 12) | ((uint32_t)p[1] << 4) | ((uint32_t)p[2] >> 4);
                info.channels = (uint16_t)(((p[2] >> 1) & 0x07) + 1);
                info.bitsPerSample =
                    (uint16_t)((((uint16_t)(p[2] & 0x01)) << 4 | (uint16_t)(p[3] >> 4)) + 1);
                info.totalSamples = ((uint64_t)(p[3] & 0x0F) << 32) | ((uint64_t)p[4] << 24) |
                                    ((uint64_t)p[5] << 16) | ((uint64_t)p[6] << 8) | (uint64_t)p[7];
                if (info.sampleRate > 0 && info.channels > 0) info.valid = true;
                break;
            }
            case 4: {  // VORBIS_COMMENT
                uint32_t vendorLen = 0;
                if (!cur.U32LE(vendorLen)) break;
                const uint8_t* dummy = nullptr;
                if (!cur.Bytes(vendorLen, dummy)) break;
                uint32_t count = 0;
                if (!cur.U32LE(count)) break;
                if (count > 8192) count = 8192;
                for (uint32_t i = 0; i < count; ++i) {
                    uint32_t slen = 0;
                    if (!cur.U32LE(slen)) break;
                    const uint8_t* s = nullptr;
                    if (!cur.Bytes(slen, s)) break;
                    std::string entry((const char*)s, slen);
                    size_t eq = entry.find('=');
                    if (eq == std::string::npos || eq == 0) continue;
                    std::string key = ToUpperAscii(entry.substr(0, eq));
                    std::string val = entry.substr(eq + 1);
                    info.tags.emplace_back(std::move(key), std::move(val));
                }
                break;
            }
            case 6: {  // PICTURE
                FlacPicture pic;
                uint32_t u = 0;
                if (!cur.U32BE(u)) break;
                pic.type = u;
                if (!cur.U32BE(u)) break;
                const uint8_t* s = nullptr;
                if (!cur.Bytes(u, s)) break;
                pic.mime.assign((const char*)s, u);
                if (!cur.U32BE(u)) break;
                if (!cur.Bytes(u, s)) break;
                pic.description.assign((const char*)s, u);
                // width / height / depth / colors
                if (!cur.U32BE(u)) break;
                if (!cur.U32BE(u)) break;
                if (!cur.U32BE(u)) break;
                if (!cur.U32BE(u)) break;
                if (!cur.U32BE(u)) break;
                if (!cur.Bytes(u, s)) break;
                pic.data.assign(s, s + u);
                if (!pic.data.empty()) info.pictures.push_back(std::move(pic));
                break;
            }
            default:
                break;
        }

        if (last) break;
    }

    CloseHandle(h);

    if (!info.valid) {
        err = L"缺少 STREAMINFO 元数据，无法确定音频格式";
        return false;
    }
    return true;
}
