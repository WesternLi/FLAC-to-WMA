// util.h 的实现
#include "util.h"

#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

// ---------------- 字符串 ----------------

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

std::string ToUpperAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    }
    return out;
}

std::wstring TrimW(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && iswspace(s[b])) ++b;
    while (e > b && iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::wstring HrMessage(HRESULT hr) {
    wchar_t buf[512] = L"";
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, (DWORD)hr, 0, buf, 512, nullptr);
    std::wstring msg = (n > 0) ? TrimW(buf) : L"未知错误";
    wchar_t code[32];
    swprintf(code, 32, L" (0x%08X)", (unsigned)hr);
    return msg + code;
}

// ---------------- 路径 ----------------

std::wstring PathFileName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? path : path.substr(p + 1);
}

std::wstring PathBaseName(const std::wstring& path) {
    std::wstring name = PathFileName(path);
    size_t p = name.find_last_of(L'.');
    return (p == std::wstring::npos || p == 0) ? name : name.substr(0, p);
}

std::wstring PathDirectory(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? std::wstring() : path.substr(0, p);
}

std::wstring PathExtLower(const std::wstring& path) {
    std::wstring name = PathFileName(path);
    size_t p = name.find_last_of(L'.');
    if (p == std::wstring::npos || p == 0) return std::wstring();
    std::wstring ext = name.substr(p);
    for (auto& c : ext) c = (wchar_t)towlower(c);
    return ext;
}

std::wstring PathChangeExt(const std::wstring& path, const wchar_t* ext) {
    size_t p = path.find_last_of(L'.');
    size_t sep = path.find_last_of(L"\\/");
    if (p == std::wstring::npos || (sep != std::wstring::npos && p < sep)) return path + ext;
    return path.substr(0, p) + ext;
}

std::wstring PathJoin(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    if (!name.empty() && (name[0] == L'\\' || name[0] == L'/')) return name;
    wchar_t last = dir[dir.size() - 1];
    if (last == L'\\' || last == L'/') return dir + name;
    return dir + L"\\" + name;
}

bool FileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return (a != INVALID_FILE_ATTRIBUTES) && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return (a != INVALID_FILE_ATTRIBUTES) && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool EnsureDirectory(const std::wstring& dir) {
    if (dir.empty()) return false;
    if (DirExists(dir)) return true;
    int r = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return (r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS);
}

// ---------------- 其它 ----------------

std::wstring FormatClock(double seconds) {
    if (!(seconds > 0.0)) return L"--:--";
    long long total = (long long)(seconds + 0.5);
    long long m = total / 60, s = total % 60;
    long long h = m / 60;
    m %= 60;
    wchar_t buf[32];
    if (h > 0)
        swprintf(buf, 32, L"%lld:%02lld:%02lld", h, m, s);
    else
        swprintf(buf, 32, L"%lld:%02lld", m, s);
    return buf;
}

std::wstring FormatSize(uint64_t bytes) {
    wchar_t buf[64];
    if (bytes < 1024) {
        swprintf(buf, 64, L"%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024ULL * 1024) {
        swprintf(buf, 64, L"%.1f KB", bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024 * 1024) {
        swprintf(buf, 64, L"%.1f MB", bytes / (1024.0 * 1024.0));
    } else {
        swprintf(buf, 64, L"%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

std::wstring FormatPercent(double fraction) {
    if (!(fraction >= 0.0)) return L"";
    int pct = (int)(fraction * 100.0 + 0.5);
    if (pct > 100) pct = 100;
    wchar_t buf[16];
    swprintf(buf, 16, L"%d%%", pct);
    return buf;
}
