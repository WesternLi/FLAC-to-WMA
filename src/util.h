// util.h - 通用小工具：字符串转换、路径、错误信息、COM 智能指针
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

// ---------------- 字符串 ----------------
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::string ToUpperAscii(const std::string& s);
std::wstring TrimW(const std::wstring& s);
std::wstring HrMessage(HRESULT hr);

// ---------------- 路径 ----------------
std::wstring PathFileName(const std::wstring& path);   // C:\a\b.flac -> b.flac
std::wstring PathBaseName(const std::wstring& path);   // C:\a\b.flac -> b
std::wstring PathDirectory(const std::wstring& path);  // C:\a\b.flac -> C:\a
std::wstring PathExtLower(const std::wstring& path);   // C:\a\b.flac -> .flac
std::wstring PathChangeExt(const std::wstring& path, const wchar_t* ext);
std::wstring PathJoin(const std::wstring& dir, const std::wstring& name);
bool FileExists(const std::wstring& path);
bool DirExists(const std::wstring& path);
bool EnsureDirectory(const std::wstring& dir);         // 递归创建目录

// ---------------- 其它 ----------------
std::wstring FormatClock(double seconds);              // 3.5 -> L"0:03"
std::wstring FormatSize(uint64_t bytes);               // -> L"3.2 MB"
std::wstring FormatPercent(double fraction);           // 0.253 -> L"25%"

// ---------------- COM 智能指针（只支持单线程引用计数语义）----------------
template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    explicit ComPtr(T* p) : p_(p) {}
    ~ComPtr() { Reset(); }

    void Reset() {
        if (p_) {
            p_->Release();
            p_ = nullptr;
        }
    }
    // 供 Foo(..., put()) 使用：先释放旧对象，返回接收新指针的地址
    T** put() {
        Reset();
        return &p_;
    }
    void attach(T* p) {
        Reset();
        p_ = p;
    }
    T* detach() {
        T* t = p_;
        p_ = nullptr;
        return t;
    }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

private:
    T* p_ = nullptr;
};
