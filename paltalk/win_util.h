// win_util.h - UTF-8 <-> UTF-16 helpers for the Windows code. (Windows only.)
#pragma once
#include "win_config.h"
#include <windows.h>

#include <string>

namespace pal {

inline std::string w2u(const wchar_t* w, int len = -1) {
    if (!w) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, &out[0], n, nullptr, nullptr);
    if (len == -1 && !out.empty() && out.back() == '\0') out.pop_back();
    return out;
}
inline std::string w2u(const std::wstring& w) { return w2u(w.c_str(), (int)w.size()); }

inline std::wstring u2w(const std::string& u) {
    if (u.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u.data(), (int)u.size(), &out[0], n);
    return out;
}

}  // namespace pal
