// djbot_vdj.cpp - the PALTALK DJ BOT's VirtualDJ plugin ("DJ Bot Now Playing"). 64-bit, built with Visual C++ like VirtualDJ
// itself (build_plugin.bat), from VirtualDJ's own plugin SDK headers (vdjPlugin8.h, vdjDsp8.h; VirtualDJ8_SDK_20211003.zip).
//
// The same DLL is two kinds of VirtualDJ plugin, because VirtualDJ's free (Home) version doesn't run plugins from the
// AutoStart folder:
//   - Plugins64\AutoStart: VirtualDJ Pro runs it by itself when it starts.
//   - Plugins64\SoundEffect: it shows up in VirtualDJ's effects as "DJ Bot Now Playing"; put in an effect slot of any deck it
//     runs. As an effect it lets the sound through exactly as it comes (it never touches the samples), on or off.
// However many copies VirtualDJ makes (one per deck, or both kinds), one reader does the work. Twice a second it asks
// VirtualDJ what is on each deck - the song, where in the song the deck is, and whether the audience hears it (is_audible:
// playing with its volume up) - and writes that into djbot_nowplaying.txt in VirtualDJ's own folder, where the DJ Bot reads it.
//
// Orders (1.2): the DJ Bot can ask it, through djbot_orders.txt in the same folder, to do four things - and only these four:
//   search <text>   put the text in VirtualDJ's search box (a song somebody asked for with !request)
//   load <text>     search, then load the top song found onto a deck that isn't playing (never the deck on air)
//   mix             mix from the deck on air over to the other deck (VirtualDJ's own mix_now)
//   pad <1-8>       play one of the sampler's pads
// It builds VirtualDJ's commands itself; the words of a search are cleaned (letters, digits, a few signs) so a song name can
// never become a command. An order older than 20 seconds is never carried out. It answers each order in djbot_nowplaying.txt
// ("r=<order>|<what happened>|<details>"). Nothing else ever makes it send VirtualDJ a command.
//
// The asking (and the orders) happen on the thread VirtualDJ loaded the plugin on (its window thread, through a timer); the file
// writing on a thread of its own so a slow disk never holds VirtualDJ up. What VirtualDJ does with the plugin (loads the DLL,
// asks for which kind, loads it, lets it go) and each order go into a short log, djbot_plugin_log.txt next to the file.
#include "vdjPlugin8.h"
#include "vdjDsp8.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

const int DECKS = 4;
const int MIX_DECKS = 2;                                             // loads and mixes use decks 1 and 2 (the two on screen)
const UINT TICK_MS = 500;
const char* const PLUGIN_VERSION = "1.2";
const wchar_t* const FILE_NAME = L"djbot_nowplaying.txt";
const wchar_t* const ORDERS_NAME = L"djbot_orders.txt";
const wchar_t* const LOG_NAME = L"djbot_plugin_log.txt";
const wchar_t* const WINDOW_CLASS = L"DJBotNowPlayingTimer";
const DWORD LOG_MAX_BYTES = 256 * 1024;
const long long ORDER_MAX_AGE = 20;                                  // seconds

HMODULE g_module = nullptr;                                         // (set in DllMain)

// The file holds one value per line, so a song name never gets to break a line.
std::string one_line(const char* s) {
    std::string out;
    for (; *s; ++s) out += (*s == '\r' || *s == '\n' || *s == '\t' || *s == '|') ? ' ' : *s;
    return out;
}

std::string number(double v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.3f", v);
    return b;
}

std::string utf8(const std::wstring& w) {
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring module_path(HMODULE m) {
    wchar_t path[MAX_PATH * 2] = {0};
    return GetModuleFileNameW(m, path, MAX_PATH * 2) ? path : L"";
}

// The folder of this DLL is ...\VirtualDJ\Plugins64\AutoStart (or \SoundEffect). VirtualDJ's own folder is two above it.
std::wstring virtualdj_folder() {
    std::wstring p = module_path(g_module);
    if (p.empty()) return L"";
    p = p.substr(0, p.find_last_of(L'\\'));
    std::wstring low = p;
    for (auto& c : low) c = (wchar_t)towlower(c);
    const size_t plug = low.rfind(L"\\plugins64");
    return plug != std::wstring::npos ? p.substr(0, plug) : p;
}

// The words of a search, made safe to put between double quotes in a VirtualDJ command: letters (any language), digits, and
// ' - . , ! ? / : + # inside words. Anything else (a double quote above all) becomes a space, and a "word" of signs only
// (the - in "Artist - Title") is left out. At most 120 bytes.
std::string clean_search(const std::string& s) {
    std::string out, word;
    bool real = false;                                               // the word has a letter or digit in it
    auto flush = [&]() {
        size_t from = 0;
        while (from < word.size() && word[from] == '-') ++from;      // (no word starting with -)
        if (real && from < word.size()) out += (out.empty() ? "" : " ") + word.substr(from);
        word.clear();
        real = false;
    };
    for (unsigned char c : s) {
        const bool alnum = c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (alnum) { word += (char)c; real = true; }
        else if (c != 0 && std::strchr("'-.,!?/:+#", c)) word += (char)c;
        else flush();
    }
    flush();
    if (out.size() > 120) {
        size_t n = 120;
        while (n > 0 && ((unsigned char)out[n] & 0xC0) == 0x80) --n;
        out.resize(n);
    }
    return out;
}

// ---- the log ----------------------------------------------------------------------------------------------------------
SRWLOCK g_log_lock = SRWLOCK_INIT;                                  // (no destructor: safe however the DLL is unloaded)

void log(const std::string& line) {
    const std::wstring dir = virtualdj_folder();
    if (dir.empty()) return;
    const std::wstring path = dir + L"\\" + LOG_NAME;
    AcquireSRWLockExclusive(&g_log_lock);
    WIN32_FILE_ATTRIBUTE_DATA a{};
    const bool big = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) && (a.nFileSizeHigh || a.nFileSizeLow > LOG_MAX_BYTES);
    HANDLE h = CreateFileW(path.c_str(), big ? GENERIC_WRITE : FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           big ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        char stamp[64];
        std::snprintf(stamp, sizeof stamp, "%04d-%02d-%02d %02d:%02d:%02d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        const std::string s = stamp + line + "\r\n";
        DWORD put = 0;
        WriteFile(h, s.data(), (DWORD)s.size(), &put, nullptr);
        CloseHandle(h);
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

void fill_info(TVdjPluginInfo8* info) {
    info->PluginName = "DJ Bot Now Playing";
    info->Author = "SodaDaPimp";
    info->Description = "Tells the PALTALK DJ BOT which song is on air, and finds, loads and mixes songs when the bot asks "
                        "(lets the sound through as it is).";
    info->Version = PLUGIN_VERSION;
    info->Bitmap = nullptr;
    info->Flags = 0;
}

bool read_shared(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart >= 0 && sz.QuadPart < 1024 * 1024;
    if (ok) {
        out.assign((size_t)sz.QuadPart, '\0');
        DWORD got = 0;
        ok = sz.QuadPart == 0 || ReadFile(h, &out[0], (DWORD)sz.QuadPart, &got, nullptr);
        out.resize(ok ? got : 0);
    }
    CloseHandle(h);
    return ok;
}

// ---- the one reader ---------------------------------------------------------------------------------------------------
// Every loaded copy of the plugin joins it; it runs while at least one is loaded and asks VirtualDJ through the first.
class Reader {
public:
    void join(IVdjPlugin8* p, const char* kind);
    void leave(IVdjPlugin8* p, const char* kind);

private:
    struct Order { long long id = 0, at = 0; std::string action, arg; };
    struct Op { Order o; int step = 0, wait = 0, deck = 0, tries = 0; std::string before; };
    struct DeckNow { bool loaded = false, audible = false, playing = false; std::string path, song; };

    static LRESULT CALLBACK window_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp);
    void tick();
    std::string look();
    void write_loop();
    bool write_file(const std::string& text);
    // orders (on the window thread only, with members_m_ held)
    void orders(IVdjPlugin8* vdj);
    void read_orders();
    bool run_op(IVdjPlugin8* vdj, Op& op);                          // true = finished (answered)
    void answer(const Order& o, const std::string& status, const std::string& detail);
    DeckNow deck_now(IVdjPlugin8* vdj, int d);
    bool send(IVdjPlugin8* vdj, const std::string& command, const Order& o);

    std::mutex life_m_;                                             // join / leave, one at a time
    std::mutex members_m_;                                          // members_ (held while asking, so none goes away mid-ask)
    std::vector<IVdjPlugin8*> members_;
    HWND wnd_ = nullptr;
    std::wstring file_, temp_, orders_file_;
    std::thread writer_;
    std::mutex m_;
    std::condition_variable cv_;
    std::string text_;
    bool dirty_ = false, quit_ = false;
    std::atomic<long long> ticks_{0};
    long long seq_ = 0;
    std::atomic<const char*> mode_{"timer"};
    double last_pos_[DECKS + 1] = {0};
    bool moving_[DECKS + 1] = {false};
    bool told_first_look_ = false;
    std::string orders_text_;                                       // the orders file as last read
    std::deque<long long> taken_;                                   // the orders already taken (their numbers)
    std::deque<Op> ops_;                                            // orders being carried out, one at a time
    std::deque<std::string> answers_;                               // "id|status|detail", the newest few
};

// (made once and never deleted: VirtualDJ may unload the DLL without letting the plugin go, and a running thread in a
// global's destructor would crash it on the way out)
Reader& reader() {
    static Reader* r = new Reader();
    return *r;
}

void Reader::join(IVdjPlugin8* p, const char* kind) {
    std::lock_guard<std::mutex> life(life_m_);
    size_t count;
    {
        std::lock_guard<std::mutex> g(members_m_);
        members_.push_back(p);
        count = members_.size();
    }
    log(std::string("loaded as ") + kind + " (copies running: " + std::to_string(count) + ", " +
        (IsGUIThread(FALSE) ? "window thread" : "no-window thread") + ")");
    if (count != 1) return;                                         // (already reading)
    const std::wstring dir = virtualdj_folder();
    if (dir.empty()) return;
    file_ = dir + L"\\" + FILE_NAME;
    temp_ = file_ + L".tmp";
    orders_file_ = dir + L"\\" + ORDERS_NAME;
    {
        std::lock_guard<std::mutex> g(m_);
        quit_ = false;
        dirty_ = false;
        text_.clear();
    }
    ticks_ = 0;
    mode_ = "timer";
    told_first_look_ = false;
    {
        std::lock_guard<std::mutex> g(members_m_);
        orders_text_.clear();
        ops_.clear();
        answers_.clear();
    }
    writer_ = std::thread([this] { write_loop(); });
    // The asking runs on this thread (VirtualDJ's window thread) through a timer on a hidden message-only window.
    if (IsGUIThread(FALSE)) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = &Reader::window_proc;
        wc.hInstance = g_module;
        wc.lpszClassName = WINDOW_CLASS;
        RegisterClassExW(&wc);
        wnd_ = CreateWindowExW(0, WINDOW_CLASS, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_module, nullptr);
        if (wnd_) {
            SetWindowLongPtrW(wnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetTimer(wnd_, 1, TICK_MS, nullptr);
        }
    }
}

void Reader::leave(IVdjPlugin8* p, const char* kind) {
    std::lock_guard<std::mutex> life(life_m_);
    bool was_member = false;
    size_t left;
    {
        std::lock_guard<std::mutex> g(members_m_);                  // (waits for an ask in progress to finish)
        auto it = std::find(members_.begin(), members_.end(), p);
        if (it != members_.end()) { members_.erase(it); was_member = true; }
        left = members_.size();
    }
    if (!was_member) return;
    log(std::string("let go as ") + kind + " (copies still running: " + std::to_string(left) + ")");
    if (left) return;                                               // (another copy keeps it reading)
    if (wnd_) {
        SetWindowLongPtrW(wnd_, GWLP_USERDATA, 0);                  // (no more ticks, whatever thread this is)
        if (GetWindowThreadProcessId(wnd_, nullptr) == GetCurrentThreadId()) {
            KillTimer(wnd_, 1);
            DestroyWindow(wnd_);
        } else {
            DWORD_PTR r = 0;
            SendMessageTimeoutW(wnd_, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG, 2000, &r);
        }
        wnd_ = nullptr;
        UnregisterClassW(WINDOW_CLASS, g_module);                   // (so a later load registers it afresh)
    }
    if (writer_.joinable()) {
        { std::lock_guard<std::mutex> g(m_); quit_ = true; }
        cv_.notify_one();
        writer_.join();
    }
}

LRESULT CALLBACK Reader::window_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER) {
        auto* self = reinterpret_cast<Reader*>(GetWindowLongPtrW(wnd, GWLP_USERDATA));
        if (self) self->tick();
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

void Reader::tick() {
    {
        std::lock_guard<std::mutex> g(members_m_);
        if (!members_.empty()) orders(members_.front());           // (the window thread: the only place orders are carried out)
    }
    const std::string text = look();
    ++ticks_;
    if (text.empty()) return;
    {
        std::lock_guard<std::mutex> g(m_);
        text_ = text;
        dirty_ = true;
    }
    cv_.notify_one();
}

std::string Reader::look() {
    std::lock_guard<std::mutex> g(members_m_);
    if (members_.empty()) return "";
    IVdjPlugin8* const vdj = members_.front();
    std::string s = "djbot_nowplaying 1\r\n";
    s += "written=" + std::to_string((long long)std::time(nullptr)) + "\r\n";
    s += "seq=" + std::to_string(++seq_) + "\r\n";
    s += std::string("plugin=") + PLUGIN_VERSION + "\r\n";
    s += std::string("mode=") + mode_.load() + "\r\n";
    int answered = 0;
    std::string unanswered;
    // A value VirtualDJ answered is written as name=value; one it didn't, as name_hr=<its answer code> (for checking).
    auto ask = [&](const std::string& query, const std::string& name) {
        double v = 0;
        const HRESULT hr = vdj->GetInfo(query.c_str(), &v);
        if (hr == S_OK) { s += name + "=" + number(v) + "\r\n"; ++answered; }
        else { s += name + "_hr=" + std::to_string((long)hr) + "\r\n"; unanswered += " " + name; }
        return hr == S_OK ? v : -1.0;
    };
    ask("get_activedeck", "activedeck");
    char buf[1024];
    for (int d = 1; d <= DECKS; ++d) {
        const std::string deck = "deck " + std::to_string(d) + " ";
        const std::string k = "d" + std::to_string(d) + ".";
        ask(deck + "loaded", k + "loaded");
        ask(deck + "is_audible", k + "audible");
        ask(deck + "play", k + "playing");
        const double pos = ask(deck + "get_position", k + "pos");
        moving_[d] = pos >= 0 && pos != last_pos_[d];
        s += k + "moving=" + std::string(moving_[d] ? "1" : "0") + "\r\n";      // (the deck is playing)
        last_pos_[d] = pos;
        ask(deck + "get_songlength", k + "len");
        static const char* const strings[][2] = {
            {"get_title", "title"}, {"get_artist", "artist"}, {"get_remix", "remix"}, {"get_filepath", "path"}};
        for (const auto& q : strings) {
            buf[0] = 0;
            if (vdj->GetStringInfo((deck + q[0]).c_str(), buf, (int)sizeof buf) == S_OK) {
                buf[sizeof buf - 1] = 0;
                s += k + q[1] + "=" + one_line(buf) + "\r\n";
            }
        }
    }
    // Orders are carried out on the window thread only (VirtualDJ's commands belong there).
    if (std::strcmp(mode_.load(), "timer") == 0) s += "orders=1\r\n";
    for (const std::string& a : answers_) s += "r=" + a + "\r\n";
    s += "end=1\r\n";
    if (!told_first_look_) {
        told_first_look_ = true;
        log("reading the decks (" + std::string(mode_.load()) + "): " + std::to_string(answered) + " answers" +
            (unanswered.empty() ? std::string(", all answered") : ", not answered:" + unanswered));
    }
    return s;
}

// ---- orders -----------------------------------------------------------------------------------------------------------
void Reader::orders(IVdjPlugin8* vdj) {
    read_orders();
    // One order at a time; one that waits for VirtualDJ (a search to finish, a song to load) goes on at the next tick.
    for (int guard = 0; guard < 8 && !ops_.empty(); ++guard) {
        Op& op = ops_.front();
        if (op.wait > 0) { --op.wait; return; }
        if (!run_op(vdj, op)) return;
        ops_.pop_front();
    }
}

void Reader::read_orders() {
    if (orders_file_.empty()) return;
    std::string text;                                               // (a small file: read twice a second, looked at when it changes)
    if (!read_shared(orders_file_, text) || text == orders_text_) return;
    if (text.rfind("djbot_orders 1", 0) != 0 || text.find("end=1") == std::string::npos) return;   // (half written: next tick)
    orders_text_ = text;
    const long long now = (long long)std::time(nullptr);
    size_t at = 0;
    while (at < text.size()) {
        size_t nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(at, nl - at);
        at = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("o=", 0) != 0) continue;
        // o=<number>|<unix time>|<action>|<words>
        std::vector<std::string> part;
        size_t from = 2;
        for (int i = 0; i < 3; ++i) {
            const size_t bar = line.find('|', from);
            if (bar == std::string::npos) break;
            part.push_back(line.substr(from, bar - from));
            from = bar + 1;
        }
        if (part.size() != 3) continue;
        part.push_back(line.substr(from));
        Order o;
        o.id = std::atoll(part[0].c_str());
        o.at = std::atoll(part[1].c_str());
        o.action = part[2];
        o.arg = part[3];
        if (o.id <= 0 || std::find(taken_.begin(), taken_.end(), o.id) != taken_.end()) continue;
        taken_.push_back(o.id);
        while (taken_.size() > 64) taken_.pop_front();
        if (now - o.at > ORDER_MAX_AGE || o.at - now > 60) { answer(o, "stale", ""); continue; }
        if (o.action != "search" && o.action != "load" && o.action != "mix" && o.action != "pad") { answer(o, "unknown", ""); continue; }
        if (ops_.size() >= 6) { answer(o, "busy", "too many orders at once"); continue; }
        Op op;
        op.o = o;
        ops_.push_back(op);
        log("order " + std::to_string(o.id) + ": " + o.action + (o.arg.empty() ? "" : " \"" + o.arg + "\""));
    }
}

void Reader::answer(const Order& o, const std::string& status, const std::string& detail) {
    std::string d = detail;                                         // (its parts are split by |; a song name never has one)
    for (auto& c : d) if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    answers_.push_back(std::to_string(o.id) + "|" + status + "|" + d);
    while (answers_.size() > 12) answers_.pop_front();
    log("order " + std::to_string(o.id) + " (" + o.action + "): " + status + (detail.empty() ? "" : " - " + detail));
}

bool Reader::send(IVdjPlugin8* vdj, const std::string& command, const Order& o) {
    const HRESULT hr = vdj->SendCommand(command.c_str());
    log("order " + std::to_string(o.id) + " sent VirtualDJ: " + command + (hr == S_OK ? "" : "  (answer " + std::to_string((long)hr) + ")"));
    return hr == S_OK;
}

Reader::DeckNow Reader::deck_now(IVdjPlugin8* vdj, int d) {
    DeckNow n;
    const std::string deck = "deck " + std::to_string(d) + " ";
    double v = 0;
    n.loaded = vdj->GetInfo((deck + "loaded").c_str(), &v) == S_OK && v >= 0.5;
    v = 0;
    n.audible = vdj->GetInfo((deck + "is_audible").c_str(), &v) == S_OK && v >= 0.5;
    v = 0;
    n.playing = (vdj->GetInfo((deck + "play").c_str(), &v) == S_OK && v >= 0.5) || moving_[d];
    char buf[1024];
    buf[0] = 0;
    if (vdj->GetStringInfo((deck + "get_filepath").c_str(), buf, (int)sizeof buf) == S_OK) { buf[sizeof buf - 1] = 0; n.path = one_line(buf); }
    std::string artist, title;
    buf[0] = 0;
    if (vdj->GetStringInfo((deck + "get_artist").c_str(), buf, (int)sizeof buf) == S_OK) { buf[sizeof buf - 1] = 0; artist = one_line(buf); }
    buf[0] = 0;
    if (vdj->GetStringInfo((deck + "get_title").c_str(), buf, (int)sizeof buf) == S_OK) { buf[sizeof buf - 1] = 0; title = one_line(buf); }
    n.song = artist.empty() ? title : title.empty() ? artist : artist + " - " + title;
    if (n.song.empty() && !n.path.empty()) n.song = n.path.substr(n.path.find_last_of("\\/") + 1);
    return n;
}

// One step of an order. Steps that wait for VirtualDJ set op.wait (ticks) and return false.
bool Reader::run_op(IVdjPlugin8* vdj, Op& op) {
    const Order& o = op.o;
    if (o.action == "pad") {
        const int n = std::atoi(o.arg.c_str());
        if (n < 1 || n > 8) { answer(o, "error", "a pad is 1 to 8"); return true; }
        if (!send(vdj, "sampler_play " + std::to_string(n), o)) { answer(o, "refused", "VirtualDJ didn't take sampler_play"); return true; }
        answer(o, "played", std::to_string(n));
        return true;
    }
    if (o.action == "search" || o.action == "load") {
        if (op.step == 0) {
            const std::string words = clean_search(o.arg);
            if (words.empty()) { answer(o, "error", "nothing to look for"); return true; }
            if (!send(vdj, "search \"" + words + "\"", o)) { answer(o, "refused", "VirtualDJ didn't take the search"); return true; }
            op.step = 1;
            op.wait = 2;                                            // (a second for VirtualDJ to show what it found)
            return false;
        }
        double count = -1;
        const bool counted = vdj->GetInfo("file_count", &count) == S_OK;
        if (o.action == "search") {
            if (!counted) answer(o, "searched", "");
            else answer(o, count >= 0.5 ? "found" : "notfound", std::to_string((long long)(count + 0.5)));
            return true;
        }
        if (op.step == 1) {
            if (counted && count < 0.5) { answer(o, "notfound", "0"); return true; }
            // The deck to load: one that isn't playing - one the room doesn't hear first, then deck 1 before deck 2.
            int pick = 0;
            DeckNow best;
            for (int d = 1; d <= MIX_DECKS; ++d) {
                const DeckNow n = deck_now(vdj, d);
                if (n.playing) continue;
                if (!pick || (best.audible && !n.audible)) { pick = d; best = n; }
            }
            if (!pick) { answer(o, "busy", "both decks are playing"); return true; }
            op.deck = pick;
            op.before = best.path;
            if (!send(vdj, "browser_window 'songs' & browser_scroll 'top' & deck " + std::to_string(pick) + " load", o)) {
                answer(o, "refused", "VirtualDJ didn't take the load");
                return true;
            }
            op.step = 2;
            op.wait = 1;
            return false;
        }
        const DeckNow n = deck_now(vdj, op.deck);
        if (n.loaded && !n.path.empty() && n.path != op.before) {
            answer(o, "loaded", std::to_string(op.deck) + "|" + n.song);
            return true;
        }
        if (++op.tries < 4) { op.wait = 1; return false; }
        answer(o, "notloaded", std::to_string(op.deck));
        return true;
    }
    if (o.action == "mix") {
        if (op.step == 0) {
            DeckNow d[MIX_DECKS + 1];
            for (int i = 1; i <= MIX_DECKS; ++i) d[i] = deck_now(vdj, i);
            int from = 0;
            for (int i = 1; i <= MIX_DECKS; ++i) if (d[i].playing && d[i].audible) { from = i; break; }
            if (!from) for (int i = 1; i <= MIX_DECKS; ++i) if (d[i].playing) { from = i; break; }
            if (!from) { answer(o, "nothing", "no deck is playing"); return true; }
            const int to = from == 1 ? 2 : 1;
            if (d[to].playing) { answer(o, "both", std::to_string(to)); return true; }
            if (!d[to].loaded) { answer(o, "empty", std::to_string(to)); return true; }
            op.deck = to;
            if (!send(vdj, "mix_now 4000ms", o)) { answer(o, "refused", "VirtualDJ didn't take mix_now"); return true; }
            op.step = 1;
            op.wait = 3;
            return false;
        }
        const DeckNow n = deck_now(vdj, op.deck);
        if (n.playing) { answer(o, "mixing", std::to_string(op.deck) + "|" + n.song + (op.step == 1 ? "" : "|auto_crossfade")); return true; }
        if (op.step == 1) {
            // mix_now didn't start the other deck: start it and slide the crossfader over.
            send(vdj, "deck " + std::to_string(op.deck) + " play & auto_crossfade 4000ms", o);
            op.step = 2;
            op.wait = 2;
            return false;
        }
        answer(o, "failed", std::to_string(op.deck));
        return true;
    }
    answer(o, "unknown", "");
    return true;
}

// The file is written next to itself first and then put in place, so the bot never reads half of it.
bool Reader::write_file(const std::string& text) {
    HANDLE h = CreateFileW(temp_.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &put, nullptr) && put == text.size();
    CloseHandle(h);
    if (!ok) return false;
    if (MoveFileExW(temp_.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    // (the bot had it open just then: write it in place instead)
    h = CreateFileW(file_.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok2 = WriteFile(h, text.data(), (DWORD)text.size(), &put, nullptr) && put == text.size();
    CloseHandle(h);
    DeleteFileW(temp_.c_str());
    return ok2;
}

void Reader::write_loop() {
    const auto started = std::chrono::steady_clock::now();
    bool asking_here = false;
    for (;;) {
        std::string text;
        {
            std::unique_lock<std::mutex> g(m_);
            cv_.wait_for(g, std::chrono::milliseconds(TICK_MS), [this] { return dirty_ || quit_; });
            if (quit_) break;
            if (dirty_) { text.swap(text_); dirty_ = false; }
        }
        // The window timer never ran (VirtualDJ loaded the plugin on a thread without windows): ask from here instead.
        if (!asking_here && ticks_ == 0 && std::chrono::steady_clock::now() - started > std::chrono::seconds(6)) {
            asking_here = true;
            mode_ = "thread";
        }
        if (asking_here) text = look();
        if (!text.empty()) write_file(text);
    }
    // VirtualDJ is closing (or unloading the plugin): say so, so the bot goes back to VirtualDJ's history at once.
    write_file("djbot_nowplaying 1\r\nwritten=" + std::to_string((long long)std::time(nullptr)) + "\r\nclosed=1\r\nend=1\r\n");
}

// ---- the two kinds of plugin ------------------------------------------------------------------------------------------
class AutoStartPlugin : public IVdjPluginStartStop8 {
public:
    HRESULT VDJ_API OnGetPluginInfo(TVdjPluginInfo8* info) override { fill_info(info); return S_OK; }
    HRESULT VDJ_API OnLoad() override {
        if (!loaded_) { loaded_ = true; reader().join(this, "an AutoStart plugin"); }
        return S_OK;
    }
    HRESULT VDJ_API OnStart() override { return S_OK; }
    HRESULT VDJ_API OnStop() override { return S_OK; }
    ULONG VDJ_API Release() override {
        if (loaded_) reader().leave(this, "an AutoStart plugin");
        delete this;
        return 0;
    }

private:
    bool loaded_ = false;
};

class EffectPlugin : public IVdjPluginDsp8 {
public:
    HRESULT VDJ_API OnGetPluginInfo(TVdjPluginInfo8* info) override { fill_info(info); return S_OK; }
    HRESULT VDJ_API OnLoad() override {
        if (!loaded_) { loaded_ = true; reader().join(this, "a sound effect"); }
        return S_OK;
    }
    HRESULT VDJ_API OnStart() override { return S_OK; }
    HRESULT VDJ_API OnStop() override { return S_OK; }
    // The sound goes through exactly as it comes: the samples are never touched.
    HRESULT VDJ_API OnProcessSamples(float*, int) override { return S_OK; }
    ULONG VDJ_API Release() override {
        if (loaded_) reader().leave(this, "a sound effect");
        delete this;
        return 0;
    }

private:
    bool loaded_ = false;
};

bool same(const GUID& a, const GUID& b) { return std::memcmp(&a, &b, sizeof(GUID)) == 0; }

std::string guid_text(const GUID& g) {
    char b[64];
    std::snprintf(b, sizeof b, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g.Data1, g.Data2, g.Data3, g.Data4[0],
                  g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return b;
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID) {
    if (why == DLL_PROCESS_ATTACH) {
        g_module = h;
        DisableThreadLibraryCalls(h);
        std::wstring exe = module_path(nullptr);
        exe = exe.substr(exe.find_last_of(L'\\') + 1);
        log("plugin " + std::string(PLUGIN_VERSION) + " loaded into " + utf8(exe) + " from " + utf8(module_path(h)));
    }
    return TRUE;
}

extern "C" VDJ_EXPORT HRESULT VDJ_API DllGetClassObject(const GUID& rclsid, const GUID& riid, void** ppObject) {
    if (!same(rclsid, CLSID_VdjPlugin8)) {
        log("asked for a class it isn't: " + guid_text(rclsid));
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    if (same(riid, IID_IVdjPluginBasic8) || same(riid, IID_IVdjPluginStartStop8)) {
        static std::atomic<int> told{0};
        if (told++ < 3) log(same(riid, IID_IVdjPluginBasic8) ? "asked for a basic plugin - yes" : "asked for a start/stop plugin - yes");
        *ppObject = new AutoStartPlugin();
        return NO_ERROR;
    }
    if (same(riid, IID_IVdjPluginDsp8)) {
        static std::atomic<int> told{0};
        if (told++ < 3) log("asked for a sound effect - yes");
        *ppObject = new EffectPlugin();
        return NO_ERROR;
    }
    log("asked for a kind it isn't: " + guid_text(riid));
    return CLASS_E_CLASSNOTAVAILABLE;
}
