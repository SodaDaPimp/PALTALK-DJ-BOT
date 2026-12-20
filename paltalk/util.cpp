#include "util.h"

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <cwctype>

#ifndef _WIN32
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#include "win_config.h"
#include <windows.h>
#endif

namespace pal {

std::u32string to_u32(const std::string& s) {
    std::u32string out;
    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        char32_t cp = 0xFFFD;
        int extra = 0;
        if (c < 0x80) { cp = c; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
        else { ++i; out.push_back(0xFFFD); continue; }
        bool ok = true;
        for (int k = 1; k <= extra; ++k) {
            if (i + (size_t)k >= n || ((unsigned char)s[i + (size_t)k] & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | ((unsigned char)s[i + (size_t)k] & 0x3F);
        }
        if (!ok) { out.push_back(0xFFFD); ++i; continue; }
        out.push_back(cp);
        i += (size_t)extra + 1;
    }
    return out;
}

std::string to_utf8(char32_t cp) {
    std::string o;
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F));
    } else {
        o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F));
        o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F));
    }
    return o;
}

std::string to_utf8(const std::u32string& s) {
    std::string o;
    for (char32_t c : s) o += to_utf8(c);
    return o;
}

bool is_space32(char32_t c) {
    return (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x20) || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F ||
           c == 0x3000;
}

std::string to_bold_unicode(const std::string& utf8) {
    std::u32string out;
    for (char32_t c : to_u32(utf8)) {
        if (c >= 'A' && c <= 'Z') out.push_back(0x1D400 + (c - 'A'));
        else if (c >= 'a' && c <= 'z') out.push_back(0x1D41A + (c - 'a'));
        else if (c >= '0' && c <= '9') out.push_back(0x1D7CE + (c - '0'));
        else out.push_back(c);
    }
    return to_utf8(out);
}

// The reverse of to_bold_unicode/to_italic_unicode/to_bold_italic_unicode: given one of their look-alike characters,
// returns the plain ASCII letter or digit it stands for, or `c` unchanged if it isn't one of theirs. Used by to_ansi()
// so a room whose connection can't carry those code points (the default) sees the words themselves, not holes where
// the letters used to be - "the look of the wording" is only ever a bonus, never something that can break the message.
static char32_t unstyle_letter(char32_t c) {
    if (c >= 0x1D400 && c <= 0x1D419) return c - 0x1D400 + 'A';           // Bold A-Z
    if (c >= 0x1D41A && c <= 0x1D433) return c - 0x1D41A + 'a';           // Bold a-z
    if (c >= 0x1D7CE && c <= 0x1D7D7) return c - 0x1D7CE + '0';           // Bold 0-9
    if (c >= 0x1D434 && c <= 0x1D44D) return c - 0x1D434 + 'A';           // Italic A-Z
    if (c == 0x210E) return 'h';                                         // Italic h (Planck's constant symbol)
    if (c >= 0x1D44E && c <= 0x1D467) return c - 0x1D44E + 'a';           // Italic a-z
    if (c >= 0x1D468 && c <= 0x1D481) return c - 0x1D468 + 'A';           // Bold Italic A-Z
    if (c >= 0x1D482 && c <= 0x1D49B) return c - 0x1D482 + 'a';           // Bold Italic a-z
    return c;
}

bool has_styled_unicode(const std::string& utf8) {
    for (char32_t c : to_u32(utf8))
        if (unstyle_letter(c) != c) return true;
    return false;
}

std::string plain_letters(const std::string& utf8) {
    std::u32string t = to_u32(utf8);
    for (char32_t& c : t) c = unstyle_letter(c);
    return to_utf8(t);
}

static bool emoji_char(char32_t c) {
    return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) || (c >= 0x2300 && c <= 0x23FF) ||
           (c >= 0x2B00 && c <= 0x2BFF) || (c >= 0x2194 && c <= 0x2199) || c == 0x21A9 || c == 0x21AA || c == 0x2139 ||
           c == 0x25B6 || c == 0x25C0 || c == 0x203C || c == 0x2049 || c == 0xFE0F || c == 0x200D;
}

bool has_emoji(const std::string& utf8) {
    for (char32_t c : to_u32(utf8)) if (emoji_char(c)) return true;
    return false;
}

std::string without_emoji(const std::string& utf8) {
    std::u32string out;
    for (char32_t c : to_u32(utf8)) if (!emoji_char(c)) out.push_back(c);
    return collapse_ws(to_utf8(out));
}

std::string collapse_ws(const std::string& s) {
    std::u32string in = to_u32(s), out;
    bool gap = false;
    for (char32_t c : in) {
        if (is_space32(c)) { gap = true; continue; }
        if (gap && !out.empty()) out.push_back(U' ');
        gap = false;
        out.push_back(c);
    }
    return to_utf8(out);
}

std::string trim(const std::string& s) {
    std::u32string in = to_u32(s);
    size_t a = 0, b = in.size();
    while (a < b && is_space32(in[a])) ++a;
    while (b > a && is_space32(in[b - 1])) --b;
    return to_utf8(in.substr(a, b - a));
}

static char32_t fold(char32_t c) {
    if (c < 128) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (c >= 0x10000) return c;
#ifdef _WIN32
    wchar_t w = (wchar_t)c;
    CharLowerBuffW(&w, 1);
    return (char32_t)w;
#else
    return (char32_t)std::towlower((wint_t)c);
#endif
}

std::string casefold(const std::string& s) {
    std::u32string in = to_u32(s);
    for (auto& c : in) c = fold(c);
    return to_utf8(in);
}

std::string norm(const std::string& s) { return casefold(collapse_ws(s)); }

size_t char_count(const std::string& s) { return to_u32(s).size(); }

std::string lower_ascii(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return s;
}

bool starts_with(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i <= text.size(); ++i) {
        if (i == text.size() || text[i] == '\n' || text[i] == '\r') {
            std::string t = trim(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else {
            cur += text[i];
        }
    }
    return out;
}

std::string join(const std::vector<std::string>& v, const std::string& sep) {
    std::string o;
    for (size_t i = 0; i < v.size(); ++i) { if (i) o += sep; o += v[i]; }
    return o;
}

std::string render(const std::string& tpl, const std::map<std::string, std::string>& values) {
    std::string out;
    size_t i = 0;
    while (i < tpl.size()) {
        if (tpl[i] == '{') {
            size_t close = tpl.find('}', i + 1);
            if (close != std::string::npos) {
                std::string key = tpl.substr(i + 1, close - i - 1);
                auto it = values.find(key);
                if (it != values.end()) { out += it->second; i = close + 1; continue; }
            }
        }
        out += tpl[i++];
    }
    return out;
}

// Windows-1252 0x80-0x9F -> Unicode
static const char32_t kCp1252High[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};

std::string to_cp1252(const std::string& utf8) {
    std::string out;
    for (char32_t c0 : to_u32(utf8)) {
        char32_t c = unstyle_letter(c0);          // a bold/italic look-alike this encoding can't carry -> its plain letter
        if (c == 0) continue;
        if (c < 0x80 || (c >= 0xA0 && c <= 0xFF)) { out += (char)c; continue; }
        for (int i = 0; i < 32; ++i)
            if (kCp1252High[i] == c) { out += (char)(0x80 + i); break; }
    }
    return out;
}

std::string from_cp1252(const std::string& bytes) {
    std::u32string u;
    for (unsigned char b : bytes) {
        if (b >= 0x80 && b < 0xA0) u.push_back(kCp1252High[b - 0x80] ? kCp1252High[b - 0x80] : 0xFFFD);
        else u.push_back(b);
    }
    return to_utf8(u);
}

std::string to_ansi(const std::string& utf8) {
#ifdef _WIN32
    std::string out;
    for (char32_t c0 : to_u32(utf8)) {
        char32_t c = unstyle_letter(c0);          // a bold/italic look-alike this encoding can't carry -> its plain letter
        if (c == 0 || c >= 0x10000) continue;
        wchar_t w = (wchar_t)c;
        char buf[8];
        BOOL used = FALSE;
        int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, &w, 1, buf, (int)sizeof buf, "?", &used);
        if (n > 0 && !used) out.append(buf, (size_t)n);
    }
    return out;
#else
    return to_cp1252(utf8);
#endif
}

std::string from_ansi(const std::string& bytes) {
#ifdef _WIN32
    if (bytes.empty()) return "";
    int n = MultiByteToWideChar(CP_ACP, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    std::wstring w((size_t)(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_ACP, 0, bytes.data(), (int)bytes.size(), &w[0], n);
    std::u32string u;
    for (size_t i = 0; i < w.size(); ++i) {
        char32_t c = w[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < w.size()) { c = 0x10000 + ((c - 0xD800) << 10) + (w[i + 1] - 0xDC00); ++i; }
        u.push_back(c);
    }
    return to_utf8(u);
#else
    return from_cp1252(bytes);
#endif
}

// ------------------------------------------------------------------- files
#ifdef _WIN32
static std::wstring wide(const std::string& utf8) {
    std::wstring w;
    for (char32_t c : to_u32(utf8)) {
        if (c >= 0x10000) { c -= 0x10000; w.push_back((wchar_t)(0xD800 + (c >> 10))); w.push_back((wchar_t)(0xDC00 + (c & 0x3FF))); }
        else w.push_back((wchar_t)c);
    }
    return w;
}
#endif

std::string path_join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    char last = a.back();
    if (last == '/' || last == '\\') return a + b;
#ifdef _WIN32
    return a + "\\" + b;
#else
    return a + "/" + b;
#endif
}

std::string app_dir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof buf / sizeof buf[0]));
    std::wstring p(buf, n);
    size_t cut = p.find_last_of(L"\\/");
    if (cut != std::wstring::npos) p.resize(cut);
    std::u32string u;
    for (size_t i = 0; i < p.size(); ++i) {
        char32_t c = p[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < p.size()) { c = 0x10000 + ((c - 0xD800) << 10) + (p[i + 1] - 0xDC00); ++i; }
        u.push_back(c);
    }
    return to_utf8(u);
#else
    return ".";
#endif
}

bool read_file(const std::string& path, std::string& out) {
#ifdef _WIN32
    FILE* f = _wfopen(wide(path).c_str(), L"rb");
#else
    FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    out.clear();
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return true;
}

bool write_file(const std::string& path, const std::string& data) {
#ifdef _WIN32
    FILE* f = _wfopen(wide(path).c_str(), L"wb");
#else
    FILE* f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (std::fclose(f) == 0) && ok;
    return ok;
}

bool append_file(const std::string& path, const std::string& data) {
#ifdef _WIN32
    FILE* f = _wfopen(wide(path).c_str(), L"ab");         // (a plain fopen can't open a path with accents or other non-English letters)
#else
    FILE* f = std::fopen(path.c_str(), "ab");
#endif
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (std::fclose(f) == 0) && ok;
    return ok;
}

bool write_file_atomic(const std::string& path, const std::string& data) {
    std::string tmp = path + ".tmp";
    if (!write_file(tmp, data)) return false;
#ifdef _WIN32
    if (MoveFileExW(wide(tmp).c_str(), wide(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    return false;
#else
    return std::rename(tmp.c_str(), path.c_str()) == 0;
#endif
}

bool ensure_dir(const std::string& path) {
#ifdef _WIN32
    std::wstring w = wide(path);
    if (CreateDirectoryW(w.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
#else
    return mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
#endif
}

bool file_exists(const std::string& path) {
#ifdef _WIN32
    return GetFileAttributesW(wide(path).c_str()) != INVALID_FILE_ATTRIBUTES;
#else
    return access(path.c_str(), F_OK) == 0;
#endif
}

void sleep_ms(int ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, nullptr);
#endif
}

double monotonic() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

std::string now_stamp(const char* format) {
    time_t t = time(nullptr);
    struct tm tmv;
#ifdef _WIN32
    const struct tm* local = std::localtime(&t);      // Windows' C runtime keeps a separate buffer for each thread
    if (local) tmv = *local; else std::memset(&tmv, 0, sizeof tmv);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[128];
    size_t n = std::strftime(buf, sizeof buf, format, &tmv);
    return std::string(buf, n);
}

}  // namespace pal
