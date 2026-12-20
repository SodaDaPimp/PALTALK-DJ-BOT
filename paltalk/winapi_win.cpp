// winapi_win.cpp - the real Win32 side of the Paltalk hook: windows, messages, and reading Paltalk's
// hidden user list through memory allocated inside Paltalk's own process.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>

#include "parse.h"
#include "util.h"
#include "win_factory.h"
#include "win_util.h"

namespace pal {
namespace {

constexpr UINT LVM_GETITEMCOUNT_ = 0x1004;
constexpr UINT LVM_GETITEMTEXTA_ = 0x102D;
constexpr UINT LVM_GETITEMW_ = 0x104B;
constexpr UINT LVM_GETITEMTEXTW_ = 0x1073;
constexpr uint32_t LVIF_TEXT_ = 0x0001;
constexpr uint32_t LVIF_IMAGE_ = 0x0002;
constexpr int TEXT_CHARS = 260;
constexpr int TEXT_OFFSET = 128;            // the text buffer sits after the LVITEM inside our remote block
constexpr int REMOTE_BLOCK = TEXT_OFFSET + TEXT_CHARS * 2 + 16;

// Sends a message to a window of another program, giving up if it doesn't answer.
LRESULT send_msg(HWND hwnd, UINT msg, WPARAM wp = 0, LPARAM lp = 0, UINT timeout_ms = 2500) {
    DWORD_PTR result = 0;
    SetLastError(0);
    LRESULT ok = SendMessageTimeoutW(hwnd, msg, wp, lp, SMTO_ABORTIFHUNG, timeout_ms, &result);
    if (!ok) {
        DWORD err = GetLastError();
        std::string why = (err == 0 || err == 1460) ? "timed out / Paltalk not responding" : "error " + std::to_string(err);
        if (err == ERROR_ACCESS_DENIED)
            why = "access denied - if Paltalk runs as administrator, run the DJ Bot as administrator too";
        char buf[160];
        std::snprintf(buf, sizeof buf, "message 0x%X to window 0x%llX failed (", (unsigned)msg,
                      (unsigned long long)(uintptr_t)hwnd);
        throw std::runtime_error(std::string(buf) + why + ")");
    }
    return (LRESULT)result;
}

HWND H(Hwnd h) { return reinterpret_cast<HWND>(h); }
Hwnd U(HWND h) { return reinterpret_cast<Hwnd>(h); }

bool target_is_32bit(HANDLE proc) {
    BOOL target_wow = FALSE, self_wow = FALSE;
    typedef BOOL(WINAPI * IsWow64Fn)(HANDLE, PBOOL);
    IsWow64Fn fn = reinterpret_cast<IsWow64Fn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process")));
    if (!fn) return false;
    if (!fn(proc, &target_wow)) target_wow = FALSE;
    if (sizeof(void*) == 8) return target_wow != FALSE;
    // We are a 32-bit program: the target is 32-bit unless this is 64-bit Windows and it isn't WOW64.
    fn(GetCurrentProcess(), &self_wow);
    if (!self_wow) return true;
    return target_wow != FALSE;
}

// A small block of memory inside Paltalk's process, needed because the ListView messages pass pointers
// that must be valid in Paltalk.
class RemoteBuffer {
public:
    explicit RemoteBuffer(unsigned pid) {
        h_ = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_QUERY_LIMITED_INFORMATION,
                         FALSE, pid);
        if (!h_)
            throw std::runtime_error("can't open the Paltalk process (error " + std::to_string(GetLastError()) +
                                     "). If Paltalk runs as administrator, run the DJ Bot as administrator too.");
        addr_ = VirtualAllocEx(h_, nullptr, REMOTE_BLOCK, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!addr_) {
            DWORD err = GetLastError();
            CloseHandle(h_);
            h_ = nullptr;
            throw std::runtime_error("can't reserve memory in Paltalk (error " + std::to_string(err) + ")");
        }
        is32_ = target_is_32bit(h_);
    }
    ~RemoteBuffer() {
        if (addr_ && h_) VirtualFreeEx(h_, addr_, 0, MEM_RELEASE);
        if (h_) CloseHandle(h_);
    }
    RemoteBuffer(const RemoteBuffer&) = delete;
    RemoteBuffer& operator=(const RemoteBuffer&) = delete;

    void write(size_t offset, const void* data, size_t n) {
        SIZE_T done = 0;
        if (!WriteProcessMemory(h_, static_cast<char*>(addr_) + offset, data, n, &done))
            throw std::runtime_error("WriteProcessMemory failed (error " + std::to_string(GetLastError()) + ")");
    }
    std::string read_abs(uint64_t address, size_t n) {
        std::string out(n, '\0');
        SIZE_T done = 0;
        if (!ReadProcessMemory(h_, reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address)), &out[0], n, &done))
            throw std::runtime_error("ReadProcessMemory failed (error " + std::to_string(GetLastError()) + ")");
        out.resize(done);
        return out;
    }
    std::string read(size_t offset, size_t n) { return read_abs(address() + offset, n); }
    uint64_t address() const { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(addr_)); }
    bool is32() const { return is32_; }

private:
    HANDLE h_ = nullptr;
    LPVOID addr_ = nullptr;
    bool is32_ = false;
};

// LVITEMW written byte by byte, so it is right for both 32- and 64-bit Paltalk whatever we are built as.
struct LvLayout {
    size_t size, psz_text, cch_max, image;
    bool wide_ptr;
};
const LvLayout LV32{60, 20, 24, 28, false};
const LvLayout LV64{88, 24, 32, 36, true};

void put32(std::string& s, size_t off, uint32_t v) { std::memcpy(&s[off], &v, 4); }
void put64(std::string& s, size_t off, uint64_t v) { std::memcpy(&s[off], &v, 8); }
uint32_t get32(const std::string& s, size_t off) { uint32_t v = 0; if (off + 4 <= s.size()) std::memcpy(&v, &s[off], 4); return v; }
uint64_t get64(const std::string& s, size_t off) { uint64_t v = 0; if (off + 8 <= s.size()) std::memcpy(&v, &s[off], 8); return v; }

// Paltalk's hidden user list (a ListView living inside Paltalk's own process).
class RemoteList : public ListSource {
public:
    RemoteList(HWND hwnd, unsigned pid) : hwnd_(hwnd), buf_(pid), lv_(buf_.is32() ? LV32 : LV64) {}

    int count() override { return (int)send_msg(hwnd_, LVM_GETITEMCOUNT_); }
    bool is_32bit() const override { return buf_.is32(); }

    bool image(int index, int& icon) override {
        std::string out;
        LRESULT ret = get_item(index, LVIF_IMAGE_, out);
        if (!ret) return false;
        icon = (int)get32(out, lv_.image);
        return true;
    }

    std::string text(int index) override {
        static const char* order[] = {"item_w", "text_w", "text_a"};
        for (const char* m : order) {
            if (!method_.empty() && method_ != m) continue;
            std::string t;
            try { t = try_method(m, index); } catch (const std::exception&) { t.clear(); }
            if (!t.empty()) { method_ = m; return t; }
        }
        if (!method_.empty()) method_.clear();      // the remembered method stopped working - try all again
        return "";
    }

private:
    LRESULT get_item(int index, uint32_t mask, std::string& out) {
        std::string lv(lv_.size, '\0');
        put32(lv, 0, mask);
        put32(lv, 4, (uint32_t)index);          // iItem
        put32(lv, 8, 0);                        // iSubItem
        put32(lv, lv_.image, (uint32_t)-1);
        if (mask & LVIF_TEXT_) {
            set_text_pointer(lv);
            std::string zeros((size_t)TEXT_CHARS * 2, '\0');
            buf_.write(TEXT_OFFSET, zeros.data(), zeros.size());
        }
        buf_.write(0, lv.data(), lv.size());
        // Paltalk's hook takes the person's position from the message itself, not from the structure
        // (sending 0 here made everyone look like the first person in the list).
        LRESULT ret = send_msg(hwnd_, LVM_GETITEMW_, (WPARAM)index, (LPARAM)buf_.address());
        out = buf_.read(0, lv_.size);
        return ret;
    }
    void set_text_pointer(std::string& lv) {
        uint64_t p = buf_.address() + TEXT_OFFSET;
        if (lv_.wide_ptr) put64(lv, lv_.psz_text, p); else put32(lv, lv_.psz_text, (uint32_t)p);
        put32(lv, lv_.cch_max, (uint32_t)TEXT_CHARS);
    }
    uint64_t text_pointer(const std::string& lv) const {
        return lv_.wide_ptr ? get64(lv, lv_.psz_text) : get32(lv, lv_.psz_text);
    }

    std::string try_method(const std::string& m, int index) {
        if (m == "item_w") {
            std::string out;
            LRESULT ret = get_item(index, LVIF_TEXT_, out);
            if (!ret) return "";
            uint64_t ours = buf_.address() + TEXT_OFFSET;
            uint64_t p = text_pointer(out);
            if (p && p != ours) return decode_wide(buf_.read_abs(p, (size_t)TEXT_CHARS * 2));
            return decode_wide(buf_.read(TEXT_OFFSET, (size_t)TEXT_CHARS * 2));
        }
        bool wide = (m == "text_w");
        std::string lv(lv_.size, '\0');
        set_text_pointer(lv);
        std::string zeros((size_t)TEXT_CHARS * 2, '\0');
        buf_.write(TEXT_OFFSET, zeros.data(), zeros.size());
        buf_.write(0, lv.data(), lv.size());
        send_msg(hwnd_, wide ? LVM_GETITEMTEXTW_ : LVM_GETITEMTEXTA_, (WPARAM)index, (LPARAM)buf_.address());
        std::string raw = buf_.read(TEXT_OFFSET, (size_t)TEXT_CHARS * 2);
        return wide ? decode_wide(raw) : decode_ansi(raw);
    }

    HWND hwnd_;
    RemoteBuffer buf_;
    const LvLayout& lv_;
    std::string method_;
};

class RealWinApi : public WinApi {
public:
    std::vector<Hwnd> top_windows() override {
        std::vector<Hwnd> out;
        EnumWindows(&RealWinApi::collect, reinterpret_cast<LPARAM>(&out));
        return out;
    }
    std::vector<Hwnd> child_windows(Hwnd parent) override {
        std::vector<Hwnd> out;
        EnumChildWindows(H(parent), &RealWinApi::collect, reinterpret_cast<LPARAM>(&out));
        return out;
    }
    std::string win_class(Hwnd h) override {
        wchar_t buf[256];
        int n = GetClassNameW(H(h), buf, 256);
        return n > 0 ? w2u(buf, n) : std::string();
    }
    std::string win_title(Hwnd h) override {
        int n = GetWindowTextLengthW(H(h));
        if (n <= 0) return "";
        std::wstring w((size_t)n + 1, L'\0');
        int got = GetWindowTextW(H(h), &w[0], n + 1);
        return got > 0 ? w2u(w.c_str(), got) : std::string();
    }
    unsigned win_pid(Hwnd h) override {
        DWORD pid = 0;
        GetWindowThreadProcessId(H(h), &pid);
        return (unsigned)pid;
    }
    bool is_window(Hwnd h) override { return h && IsWindow(H(h)); }
    bool is_visible(Hwnd h) override { return IsWindowVisible(H(h)) != 0; }
    bool window_rect(Hwnd h, Rect& r) override {
        RECT rc;
        if (!GetWindowRect(H(h), &rc)) return false;
        r = Rect{(int)rc.left, (int)rc.top, (int)rc.right, (int)rc.bottom};
        return true;
    }
    std::string process_name(unsigned pid) override {
        auto it = exe_cache_.find(pid);
        if (it != exe_cache_.end()) return it->second;
        std::string name;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            wchar_t buf[1024];
            DWORD size = 1024;
            if (QueryFullProcessImageNameW(h, 0, buf, &size)) {
                std::string full = w2u(buf, (int)size);
                size_t slash = full.find_last_of("\\/");
                name = slash == std::string::npos ? full : full.substr(slash + 1);
            }
            CloseHandle(h);
        }
        exe_cache_[pid] = name;
        return name;
    }
    unsigned self_pid() override { return (unsigned)GetCurrentProcessId(); }
    long list_count(Hwnd list) override { return (long)(int)send_msg(H(list), LVM_GETITEMCOUNT_); }
    std::unique_ptr<ListSource> open_list(Hwnd list, unsigned pid) override {
        return std::make_unique<RemoteList>(H(list), pid);
    }
    std::string read_text(Hwnd box) override {
        LRESULT n = send_msg(H(box), WM_GETTEXTLENGTH);
        if (n <= 0) return "";
        size_t cap = (size_t)std::min<LRESULT>(n, 2000000);
        cap += cap / 8 + 1024;
        std::string raw((cap + 2) * 2, '\0');
        const LRESULT got = send_msg(H(box), WM_GETTEXT, (WPARAM)(cap + 1), (LPARAM)&raw[0]);
        // SendMessageW's WM_GETTEXT always answers in UTF-16 (Windows converts for an ANSI box too), and says how many
        // characters it copied - so that is read as UTF-16, never guessed at. Guessing from the first few hundred bytes
        // went wrong once the oldest lines in the box were the bot's own bold-letter posts: the whole chat came back
        // as one letter, "S", and no command anybody typed was seen until those lines had scrolled away.
        if (got > 0 && (size_t)got <= cap) return utf16le_to_utf8(raw.substr(0, (size_t)got * 2));
        return decode_text(raw);
    }
    long text_length(Hwnd box) override { return (long)send_msg(H(box), WM_GETTEXTLENGTH); }
    void set_text(Hwnd box, const std::vector<char>& buffer) override {
        send_msg(H(box), WM_SETTEXT, 0, (LPARAM)buffer.data());
    }

private:
    static BOOL CALLBACK collect(HWND h, LPARAM lp) {
        try {
            reinterpret_cast<std::vector<Hwnd>*>(lp)->push_back(U(h));
        } catch (...) {
            return FALSE;       // (out of memory) stop the enumeration: nothing may escape into Windows
        }
        return TRUE;
    }
    std::map<unsigned, std::string> exe_cache_;
};

}  // namespace

std::unique_ptr<WinApi> make_winapi() { return std::make_unique<RealWinApi>(); }

}  // namespace pal
