// dj_main_win.cpp - the window of the PALTALK DJ BOT, and the background thread that reads VirtualDJ and the room. (Windows only.)
//
// It reaches Paltalk through paltalk/paltalk.cpp (the DJ Bot's Paltalk link): it posts in the room
// through Paltalk's hidden bot text box and reads the room's chat for the DJ Bot's commands (!np, !request, !airhorn, !autoload,
// ...). What it posts and when is dj_core.cpp (tested on its own); this file reads VirtualDJ (the plugin's file and its history),
// hands the plugin the bot's orders (djbot_orders.txt), keeps the request queue in djbot_requests.txt, and draws the window.
#include "win_util.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <uxtheme.h>

#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }     // (the GDI+ headers want these, and NOMINMAX takes the macros away)
#include <objidl.h>
#include <gdiplus.h>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "dj_core.h"
#include "json.h"
#include "paltalk.h"
#include "util.h"
#include "win_factory.h"

using namespace pal;

namespace {

const wchar_t* const APP_TITLE = L"PALTALK DJ BOT Created by SodaDaPimp";
const UINT WM_APP_CLOSED = WM_APP + 1;
bool g_watch_only = false;               // --watch (for trying a copy in a live room): reads everything, never posts

// The DJ Bot look, from its banner: the DJ at the decks under the red, black and green flag - a black stage, the flag's red and
// green, the panther's gold eyes and the gold stage lights, a purple haze over the crowd.
const COLORREF BG = RGB(10, 8, 9), BOX = RGB(8, 6, 7), TEXT = RGB(246, 240, 232), SOFT = RGB(214, 202, 186);
const COLORREF DIM = RGB(150, 136, 124);
const COLORREF GOLD = RGB(255, 204, 70), RED = RGB(255, 96, 86), GOOD = RGB(110, 228, 140), WARN = RGB(255, 186, 90);
const COLORREF B_RED = RGB(196, 32, 38), B_GREEN = RGB(22, 140, 64), B_GOLD = RGB(204, 146, 20), B_PURPLE = RGB(112, 52, 170),
               B_DARK = RGB(48, 42, 42);
// Where things sit (at 100 %).
const int CLIENT_W = 660, TITLE_H = 34, BANNER_H = 240;                    // the banner: 1980 x 720, whole, at full width
const int STATUS_Y = 280, SIT_Y = 318, NOW_Y = 356, CARD_Y = 378, CARD_H = 96, ACT_Y = 482, TABS_Y = 526, PAGE_Y = 568,
          PAGE_H = 250, BUTTONS_Y = 828, LOG_Y = 872, CLIENT_H = 1000;
const int PAGES = 6;                       // Requests, Played, Settings, Room & VIPs, Admins, How it works
const int PAGE_ADMINS = 4, PAGE_HELP = 5;
const int REQ_ROW_H = 24;                  // a request in the list

enum : int {
    ID_ROOMS = 100, ID_REFRESH, ID_CONNECT, ID_SIZE, ID_MIN, ID_CLOSE, ID_POSTNOW, ID_AUTO, ID_OPENHIST, ID_PLAYED,
    ID_LINE, ID_EXAMPLE, ID_AUTOCHK, ID_ONCONNECT, ID_BOLD, ID_LOADED, ID_GAP, ID_REPEAT, ID_FOLDER, ID_BROWSE, ID_FINDIT,
    ID_COMMANDS, ID_ADMINS, ID_HELPTEXT, ID_SAVE, ID_OPENLOG, ID_LOG, ID_PLUGIN,
    ID_PAUSE, ID_MIX, ID_REQLIST, ID_AUTOLOAD, ID_REQDONE, ID_REQCLEAR, ID_REQUESTS, ID_AUTOSEARCH, ID_VIPGREET, ID_MAXREQ,
    ID_REPLAY, ID_SOUNDGAP, ID_VIPS, ID_VIPLINE, ID_ADMINLIST, ID_ADMINBOX, ID_ADDADMIN, ID_DELADMIN, ID_CONSOLE, ID_DOTCMDS,
    ID_PROTECT, ID_CLEARADMINS,
    ID_TRAY_RESTORE = 300, ID_TRAY_ANNOUNCE, ID_TRAY_AUTOLOAD, ID_TRAY_MIX, ID_TRAY_PAUSE, ID_TRAY_EXIT,
    ID_PAGE = 200, ID_TIMER = 1
};
const UINT WM_APP_TRAY = WM_APP + 2;
const UINT WM_APP_RESIZE = WM_APP + 3;   // a Window size was picked: the window is built again once the list is done with the click

std::string dj_config_path() { return path_join(app_dir(), "djbot_config.json"); }
std::string logs_dir() { return path_join(app_dir(), "logs"); }
std::string log_path() { return path_join(logs_dir(), "djbot_log.txt"); }
std::string requests_path() { return path_join(app_dir(), "djbot_requests.txt"); }
std::string stamp(const char* f = "%Y-%m-%d %H:%M:%S") { return now_stamp(f); }

// (the labels are marked for bold - Bot::say makes them bold or not, see Settings: Bold. The emoji only with bold letters:
// either one has Paltalk come to the front to type the line.)
std::string loaded_text(bool bold) {
    return "\x01" "DJ Bot Loaded:" "\x02" " Created by " "\x01" "SodaDaPimp" "\x02" + std::string(bold ? " \U0001F3A7" : "");
}
std::string bye_text(bool bold) { return "\x01" "DJ Bot Disconnected" "\x02" + std::string(bold ? " \U0001F44B" : ""); }

// Settings: Bold - the words in the config file for each choice (an older config's true is the labels, false plain)
const char* const BOLD_WORDS[] = {"off", "labels", "all"};

// ------------------------------------------------------------------ settings
struct Saved {
    dj::Config cfg;
    std::string last_room;
    int window_size = 80;
};

Saved load_saved() {
    Saved s;
    std::string text;
    if (!read_file(dj_config_path(), text)) return s;
    try {
        Json j = Json::parse(text);
        dj::Config& c = s.cfg;
        auto b = [&](const char* k, bool& v) { if (const Json* x = j.get(k); x && x->is_bool()) v = x->as_bool(); };
        auto i = [&](const char* k, int& v, int lo, int hi) {
            if (const Json* x = j.get(k); x && x->is_number()) v = std::max(lo, std::min(hi, (int)x->as_double()));
        };
        auto str = [&](const char* k, std::string& v, bool keep_empty) {
            if (const Json* x = j.get(k); x && x->is_string() && (keep_empty || !trim(x->as_string()).empty())) v = x->as_string();
        };
        b("auto_post", c.auto_post);
        if (const Json* x = j.get("bold"); x && x->is_bool()) c.bold = x->as_bool() ? dj::Config::BOLD_LABELS : dj::Config::BOLD_NONE;
        else if (x && x->is_string())
            for (int k = 0; k < 3; ++k) if (x->as_string() == BOLD_WORDS[k]) c.bold = k;
        str("line", c.line, false);
        b("post_on_connect", c.post_on_connect);
        b("post_loaded", c.post_loaded);
        b("post_disconnected", c.post_disconnected);
        b("commands", c.commands);
        i("gap_seconds", c.gap_seconds, 0, 600);
        i("repeat_minutes", c.repeat_minutes, 0, 600);
        if (const Json* a = j.get("admins"); a && a->is_array()) {
            c.admins.clear();
            for (const Json& n : a->items()) if (n.is_string() && !trim(n.as_string()).empty()) c.admins.push_back(trim(n.as_string()));
        }
        str("history_folder", c.history_folder, true);
        b("requests", c.requests);
        i("max_requests", c.max_requests, 0, 20);
        i("replay_minutes", c.replay_minutes, 0, 600);
        b("auto_search", c.auto_search);
        if (const Json* a = j.get("vips"); a && a->is_array()) {
            c.vips.clear();
            for (const Json& n : a->items()) if (n.is_string() && !trim(n.as_string()).empty()) c.vips.push_back(trim(n.as_string()));
        }
        b("vip_greet", c.vip_greet);
        str("vip_line", c.vip_line, false);
        i("sound_gap", c.sound_gap, 0, 600);
        b("dot_commands", c.dot_commands);
        b("protect_admins", c.protect_admins);
        str("last_room", s.last_room, true);
        i("window_size", s.window_size, 60, 100);
    } catch (...) {}
    return s;
}

void save_saved(const Saved& s) {
    const dj::Config& c = s.cfg;
    Json j = Json::object();
    j.set("auto_post", Json::boolean(c.auto_post));
    j.set("bold", Json::string(BOLD_WORDS[std::max(0, std::min(2, c.bold))]));
    j.set("line", Json::string(c.line));
    j.set("post_on_connect", Json::boolean(c.post_on_connect));
    j.set("post_loaded", Json::boolean(c.post_loaded));
    j.set("post_disconnected", Json::boolean(c.post_disconnected));
    j.set("commands", Json::boolean(c.commands));
    j.set("gap_seconds", Json::integer(c.gap_seconds));
    j.set("repeat_minutes", Json::integer(c.repeat_minutes));
    Json a = Json::array();
    for (auto& n : c.admins) a.push(Json::string(n));
    j.set("admins", a);
    j.set("history_folder", Json::string(c.history_folder));
    j.set("requests", Json::boolean(c.requests));
    j.set("max_requests", Json::integer(c.max_requests));
    j.set("replay_minutes", Json::integer(c.replay_minutes));
    j.set("auto_search", Json::boolean(c.auto_search));
    Json v = Json::array();
    for (auto& n : c.vips) v.push(Json::string(n));
    j.set("vips", v);
    j.set("vip_greet", Json::boolean(c.vip_greet));
    j.set("vip_line", Json::string(c.vip_line));
    j.set("sound_gap", Json::integer(c.sound_gap));
    j.set("dot_commands", Json::boolean(c.dot_commands));
    j.set("protect_admins", Json::boolean(c.protect_admins));
    j.set("last_room", Json::string(s.last_room));
    j.set("window_size", Json::integer(s.window_size));
    write_file_atomic(dj_config_path(), j.dump());
}

// ------------------------------------------------------------------ VirtualDJ's history
bool is_dir(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring known_folder(REFKNOWNFOLDERID id) {
    wchar_t* p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) out = p;
    if (p) CoTaskMemFree(p);
    return out;
}

// Where VirtualDJ keeps its history: its own folder in AppData\Local (VirtualDJ 2021 and later), or Documents\VirtualDJ (older).
// A folder that was picked by hand is used alone (its History folder, when the VirtualDJ folder itself was picked).
std::vector<std::wstring> history_folders(const std::string& picked) {
    std::vector<std::wstring> out;
    auto add = [&](const std::wstring& f) {
        if (f.empty()) return;
        for (auto& x : out) if (_wcsicmp(x.c_str(), f.c_str()) == 0) return;
        out.push_back(f);
    };
    if (!trim(picked).empty()) {
        std::wstring f = u2w(trim(picked));
        while (!f.empty() && (f.back() == L'\\' || f.back() == L'/')) f.pop_back();
        if (is_dir(f + L"\\History")) f += L"\\History";
        add(f);
        return out;
    }
    add(known_folder(FOLDERID_LocalAppData) + L"\\VirtualDJ\\History");
    const std::wstring docs = known_folder(FOLDERID_Documents);
    if (!docs.empty()) add(docs + L"\\VirtualDJ\\History");
    wchar_t prof[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH)) {
        add(std::wstring(prof) + L"\\Documents\\VirtualDJ\\History");
        add(std::wstring(prof) + L"\\OneDrive\\Documents\\VirtualDJ\\History");
    }
    return out;
}

struct FileSig {
    std::wstring path;
    ULONGLONG size = 0, mtime = 0;
    bool operator==(const FileSig& o) const { return path == o.path && size == o.size && mtime == o.mtime; }
    bool operator!=(const FileSig& o) const { return !(*this == o); }
};

void newest_m3u(const std::wstring& dir, int depth, FileSig& best) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0) newest_m3u(dir + L"\\" + name, depth - 1, best);
            continue;
        }
        if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 4, L".m3u") != 0) continue;
        const ULONGLONG t = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (best.path.empty() || t > best.mtime) {
            best.path = dir + L"\\" + name;
            best.mtime = t;
            best.size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool file_sig(const std::wstring& path, FileSig& out) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    out.path = path;
    out.size = ((ULONGLONG)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    out.mtime = ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    return true;
}

// Read without getting in VirtualDJ's way (it may be writing the file right then).
bool read_shared(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart >= 0 && sz.QuadPart < 64LL * 1024 * 1024;
    if (ok) {
        out.assign((size_t)sz.QuadPart, '\0');
        DWORD got = 0;
        ok = sz.QuadPart == 0 || ReadFile(h, &out[0], (DWORD)sz.QuadPart, &got, nullptr);
        out.resize(ok ? got : 0);
    }
    CloseHandle(h);
    return ok;
}

bool virtualdj_running() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        if (_wcsicmp(pe.szExeFile, L"virtualdj.exe") == 0 || _wcsicmp(pe.szExeFile, L"virtualdj8.exe") == 0) found = true;
    CloseHandle(snap);
    return found;
}

// When the running VirtualDJ started, as a Windows file time (0 = not running, or Windows won't say).
unsigned long long virtualdj_started() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    unsigned long long started = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !started; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"virtualdj.exe") != 0 && _wcsicmp(pe.szExeFile, L"virtualdj8.exe") != 0) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p) continue;
        FILETIME made{}, ended{}, k{}, u{};
        if (GetProcessTimes(p, &made, &ended, &k, &u)) started = ((unsigned long long)made.dwHighDateTime << 32) | made.dwLowDateTime;
        CloseHandle(p);
    }
    CloseHandle(snap);
    return started;
}

// ------------------------------------------------------------------ the DJ Bot's VirtualDJ plugin
// It is inside this program (resource 3, built from vdjplugin\djbot_vdj.cpp). Install plugin puts it into two of VirtualDJ's
// plugin folders: Plugins64\AutoStart (VirtualDJ Pro runs it from there by itself) and Plugins64\SoundEffect (it shows up
// in VirtualDJ's effects as "DJ Bot Now Playing" - VirtualDJ's free version runs a plugin only that way, once it is picked
// in an effect slot). Running, it writes what is on the decks into djbot_nowplaying.txt.
const wchar_t* const PLUGIN_FILE = L"DJBotNowPlaying.dll";
const wchar_t* const DECKS_FILE = L"djbot_nowplaying.txt";
const wchar_t* const PLUGIN_DIRS[] = {L"AutoStart", L"SoundEffect"};
// NOT_RUNNING: installed before VirtualDJ started, and still it isn't reading the decks (it wasn't picked as an effect).
enum PluginState { PLUGIN_NO_FOLDER, PLUGIN_MISSING, PLUGIN_OLD, PLUGIN_INSTALLED, PLUGIN_NOT_RUNNING, PLUGIN_WORKING };

bool plugin_bytes(const void*& data, DWORD& size) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(3), MAKEINTRESOURCEW(10));      // RT_RCDATA
    if (!r) return false;
    HGLOBAL h = LoadResource(nullptr, r);
    data = h ? LockResource(h) : nullptr;
    size = SizeofResource(nullptr, r);
    return data && size;
}

// VirtualDJ's own folder, the one its History folder is in (AppData\Local\VirtualDJ, or Documents\VirtualDJ in older versions).
std::wstring virtualdj_home(const std::string& picked) {
    for (const std::wstring& h : history_folders(picked)) {
        const std::wstring home = h.substr(0, h.find_last_of(L'\\'));
        if (is_dir(home)) return home;
    }
    return L"";
}

int plugin_state(const std::wstring& home, bool working, unsigned long long vdj_started) {
    if (home.empty()) return PLUGIN_NO_FOLDER;
    const void* data = nullptr;
    DWORD size = 0;
    const bool inside = plugin_bytes(data, size);
    int copies = 0;
    bool differs = false;
    unsigned long long newest = 0;
    for (const wchar_t* dir : PLUGIN_DIRS) {
        const std::wstring path = home + L"\\Plugins64\\" + dir + L"\\" + PLUGIN_FILE;
        std::string have;
        if (!read_shared(path, have)) continue;
        ++copies;
        if (inside && (have.size() != size || std::memcmp(have.data(), data, size) != 0)) differs = true;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a))
            newest = std::max(newest, ((unsigned long long)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime);
    }
    if (copies == 0) return PLUGIN_MISSING;
    if (differs || copies < (int)(sizeof PLUGIN_DIRS / sizeof PLUGIN_DIRS[0])) return PLUGIN_OLD;
    if (working) return PLUGIN_WORKING;
    return vdj_started && vdj_started > newest ? PLUGIN_NOT_RUNNING : PLUGIN_INSTALLED;
}

// A copy VirtualDJ has loaded can't be written over, but it can be moved aside (VirtualDJ keeps using it until it restarts), so
// an update works with VirtualDJ open too.
bool install_plugin_into(const std::wstring& dir, const void* data, DWORD size, std::string& why) {
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (!is_dir(dir)) { why = "the folder " + w2u(dir) + " couldn't be made"; return false; }
    const std::wstring dst = dir + L"\\" + PLUGIN_FILE, tmp = dst + L".new", aside = dir + L"\\DJBotNowPlaying.old";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { why = "Windows wouldn't let it write into " + w2u(dir); return false; }
    DWORD put = 0;
    const bool wrote = WriteFile(h, data, size, &put, nullptr) && put == size;
    CloseHandle(h);
    if (!wrote) { DeleteFileW(tmp.c_str()); why = "it couldn't be written into " + w2u(dir); return false; }
    if (MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(aside.c_str());
    if (MoveFileExW(dst.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING) && MoveFileExW(tmp.c_str(), dst.c_str(), 0)) return true;
    DeleteFileW(tmp.c_str());
    why = "VirtualDJ is holding the old one - close VirtualDJ and click again";
    return false;
}

bool install_plugin(const std::wstring& home, std::string& why) {
    const void* data = nullptr;
    DWORD size = 0;
    if (!plugin_bytes(data, size)) { why = "this copy of the DJ Bot has no plugin inside it"; return false; }
    if (home.empty()) { why = "VirtualDJ's folder wasn't found"; return false; }
    for (const wchar_t* dir : PLUGIN_DIRS)
        if (!install_plugin_into(home + L"\\Plugins64\\" + dir, data, size, why)) return false;
    return true;
}

struct HistoryLook {
    bool ok = false;
    std::string why;                     // when not ok
    std::string file;                    // the file the songs come from ("" = none yet)
    std::string folder;                  // the History folder
    bool changed = false;                // the songs are new since the last look
};

// Looks at VirtualDJ's history once a second. A file that has just changed is read once it has stayed the same for a look
// (VirtualDJ may be in the middle of writing it), except the very first time.
class HistoryReader {
public:
    HistoryLook look(const std::string& picked) {
        HistoryLook L;
        if (picked != picked_) { picked_ = picked; last_ = settling_ = FileSig{}; read_once_ = false; tracks_.clear(); }
        std::vector<std::wstring> found;
        FileSig best;
        for (const std::wstring& f : history_folders(picked)) {
            if (!is_dir(f)) continue;
            found.push_back(f);
            newest_m3u(f, 2, best);
        }
        if (found.empty()) {
            L.why = trim(picked).empty() ? "VirtualDJ's History folder isn't there yet (VirtualDJ makes it when it plays its first song)"
                                         : "the folder " + trim(picked) + " isn't there";
            return L;
        }
        L.folder = w2u(found.front());
        bool m3u = !best.path.empty();
        FileSig pick = best;
        if (!m3u) {
            for (const std::wstring& f : found) if (file_sig(f + L"\\tracklist.txt", pick)) { L.folder = w2u(f); break; }
        } else {
            L.folder = w2u(best.path.substr(0, best.path.find_last_of(L'\\')));
        }
        L.ok = true;
        if (pick.path.empty()) {                       // nothing played yet
            L.changed = read_once_ && !tracks_.empty();
            tracks_.clear();
            last_ = FileSig{};
            read_once_ = true;
            return L;
        }
        L.file = w2u(pick.path);
        if (pick == last_) return L;
        if (read_once_ && pick != settling_) { settling_ = pick; return L; }      // changed: read at the next look
        std::string text;
        if (!read_shared(pick.path, text)) { L.ok = false; L.why = "VirtualDJ's history file couldn't be opened (" + L.file + ")"; return L; }
        tracks_ = m3u ? dj::parse_m3u(text) : dj::parse_tracklist(text);
        last_ = settling_ = pick;
        read_once_ = true;
        L.changed = true;
        return L;
    }
    const std::vector<dj::Track>& tracks() const { return tracks_; }

private:
    std::string picked_ = "\x01";
    FileSig last_, settling_;
    bool read_once_ = false;
    std::vector<dj::Track> tracks_;
};

// The room a --watch copy posts into: nowhere (each line only goes into the log).
struct NoPostRoom : Room {
    Room* real = nullptr;
    Snapshot read() override { return real ? real->read() : Snapshot{}; }
    Result post(const std::string&) override { return {true, "watch only - not posted"}; }
    Result dot(const std::string&) override { return {false, "watch only"}; }
    Result undot(const std::string&) override { return {false, "watch only"}; }
};

// No room (not connected): the window's buttons still reach VirtualDJ and the request queue through a bot that posts nowhere.
struct NullRoom : Room {
    Snapshot read() override { return {}; }
    Result post(const std::string&) override { return {false, "not connected to a room"}; }
    Result dot(const std::string&) override { return {false, "not connected"}; }
    Result undot(const std::string&) override { return {false, "not connected"}; }
};

// ------------------------------------------------------------------ the background thread
struct Job {
    enum Kind { Refresh, Connect, Disconnect, Settings, PostNow, Quit, Pause, Mix, AutoLoad, RemoveReq, ClearReqs, SearchReq,
                ReadAdmins } kind;
    std::string text;
    dj::Config cfg;
};

struct Shared {
    std::mutex m;
    std::vector<std::string> rooms;
    bool rooms_new = false;
    std::string status = "Starting...";
    COLORREF status_color = SOFT;
    bool connected = false, connected_new = false;
    std::string room_name;
    bool have_song = false;
    dj::Track now;
    std::string song_note;               // under the song on the card: posted, waiting, ...
    COLORREF note_color = DIM;
    std::vector<dj::Track> recent;       // newest first
    bool recent_new = false;
    std::string source;                  // where the songs come from, or why they can't be read
    bool source_ok = false, vdj_running = false;
    std::string folder;                  // VirtualDJ's History folder (Open history)
    int plugin_state = -1;               // PluginState
    std::string vdj_home;                // VirtualDJ's own folder ("" = not found)
    bool live = false;                   // the decks are being read (the plugin)
    int posted = 0;
    std::deque<std::string> log;
    dj::Config chat_cfg;                 // an admin changed a setting in the room (!dj on / off)
    bool chat_cfg_new = false;
    std::vector<dj::Request> requests;   // the request queue (oldest first)
    bool requests_new = false;
    bool paused = false;                 // the bot is paused (the window's button, or !dj pause)
    std::string previous;                // the song before the one on the card
    bool can_order = false;              // VirtualDJ takes the bot's orders (plugin 1.2 running)
    std::vector<std::string> console_admins;   // the admins Paltalk's Admin Console showed (Get admins from Admin Console)
    std::string console_from;            // whose Admin Console ("" = none was open)
    bool console_new = false;
};

class Worker {
public:
    Worker(Shared& sh, HWND wnd, dj::Config cfg) : sh_(sh), wnd_(wnd), cfg_(std::move(cfg)) {
        offline_ = std::make_unique<dj::Bot>(null_room_, [] { return monotonic(); }, [] { return (long long)std::time(nullptr); },
                                             [this](const std::string& t, const std::string& l) { log(t, l); });
        offline_->cfg = cfg_;
        hook(*offline_);
        std::string saved;
        if (read_file(requests_path(), saved)) offline_->load_requests(saved);
        publish_requests(*offline_);
        thread_ = std::thread([this] { run(); });
    }
    ~Worker() { if (thread_.joinable()) thread_.join(); }
    void send(Job j) {
        { std::lock_guard<std::mutex> g(jm_); jobs_.push_back(std::move(j)); }
        cv_.notify_one();
    }
    void join() { if (thread_.joinable()) thread_.join(); }

private:
    void log(const std::string& text, const std::string& level = "info") {
        const std::string line = stamp() + "  " + (level == "info" ? "" : level == "warn" ? "[!] " : "[ERROR] ") + text;
        ensure_dir(logs_dir());
        append_file(log_path(), line + "\n");
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.log.push_back(line.substr(11));
        while (sh_.log.size() > 400) sh_.log.pop_front();
    }
    void status(const std::string& text, COLORREF color) {
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.status = text;
        sh_.status_color = color;
    }
    std::string listening() const {
        return "Connected to " + room_name_ + (g_watch_only ? " (watch only - nothing is posted)" : "") +
               (cfg_.auto_post ? " - posting every song VirtualDJ plays." : " - Auto-Post is OFF (!np still works).");
    }

    // The bot (in the room) or, not connected, the one that posts nowhere.
    dj::Bot& cur() { return bot_ ? *bot_ : *offline_; }

    void hook(dj::Bot& b) {
        b.send_order = [this](const std::string& a, const std::string& w, std::string& why) { return send_order(a, w, why); };
        b.requests_changed = [this, &b] {
            write_file_atomic(requests_path(), b.requests_text());
            publish_requests(b);
        };
    }
    void publish_requests(const dj::Bot& b) {
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.requests = b.requests();
        sh_.requests_new = true;
    }

    // An order for VirtualDJ: written into djbot_orders.txt in VirtualDJ's folder (with the other orders of the last 30 seconds),
    // where the plugin takes it (each one once, by its number) and carries it out. Its answer comes back in the plugin's file.
    long long send_order(const std::string& action, const std::string& words, std::string& why) {
        if (home_.empty()) { why = "VirtualDJ's folder wasn't found"; return 0; }
        if (!onair_.live()) {
            why = vdj_ ? "the DJ Bot plugin isn't running in VirtualDJ - put DJ Bot Now Playing in a deck's effect slot" : "VirtualDJ isn't open";
            return 0;
        }
        if (!orders_ok_) { why = "VirtualDJ runs the older DJ Bot plugin - click Update plugin, then restart VirtualDJ"; return 0; }
        const long long now = (long long)std::time(nullptr);
        long long id = now * 1000;
        if (id <= last_order_id_) id = last_order_id_ + 1;
        last_order_id_ = id;
        std::string w = words;
        for (char& c : w) if (c == '\r' || c == '\n') c = ' ';
        sent_orders_.push_back({id, now, action, w});
        while (!sent_orders_.empty() && (now - sent_orders_.front().at > 30 || sent_orders_.size() > 12)) sent_orders_.pop_front();
        std::string text = "djbot_orders 1\r\n";
        for (const auto& o : sent_orders_)
            text += "o=" + std::to_string(o.id) + "|" + std::to_string(o.at) + "|" + o.action + "|" + o.words + "\r\n";
        text += "end=1\r\n";
        if (!write_file_atomic(w2u(home_ + L"\\djbot_orders.txt"), text)) {
            sent_orders_.pop_back();
            why = "couldn't write into VirtualDJ's folder";
            return 0;
        }
        sent_ids_.insert(id);
        return id;
    }

    // The plugin's file: what is on VirtualDJ's decks right now. It is rewritten twice a second while VirtualDJ is open; a file
    // that stops changing (or says VirtualDJ closed) puts the bot back on VirtualDJ's history.
    void look_at_decks(double now) {
        home_ = virtualdj_home(cfg_.history_folder);
        std::string text;
        dj::DeckLook D;
        if (!home_.empty() && read_shared(home_ + L"\\" + DECKS_FILE, text)) D = dj::parse_decks(text);
        const bool fresh = D.ok && !D.closed && std::llabs((long long)std::time(nullptr) - D.written_at) <= 6;
        orders_ok_ = fresh && D.orders;
        if (fresh) {                                                 // (each deck's song, the way the posts name it)
            std::map<int, std::string> named;
            for (const dj::Deck& dk : D.decks) if (dk.loaded) named[dk.number] = dk.track.song();
            offline_->deck_songs = named;
            if (bot_) bot_->deck_songs = named;
        }
        for (const dj::OrderAnswer& a : D.answers) {                 // (the plugin's answers to the bot's orders)
            if (!sent_ids_.count(a.id) || !answered_.insert(a.id).second) continue;
            offline_->order_answer(a.id, a.status, a.detail);
            if (bot_) bot_->order_answer(a.id, a.status, a.detail);
        }
        if (fresh) {
            decks_stale_since_ = -1;
            const bool was = onair_.live();
            onair_.decks(D);
            if (!was) log("Reading VirtualDJ's decks (the DJ Bot plugin): each song is posted about 2 seconds after the room hears it "
                          "(in a mix: when the old song is gone, or after 6 seconds).");
            return;
        }
        if (!onair_.live()) return;
        if (decks_stale_since_ < 0) decks_stale_since_ = now;
        if (D.closed || now - decks_stale_since_ >= 5) {
            onair_.decks_gone();
            decks_stale_since_ = -1;
            log(D.closed ? "VirtualDJ closed - going by its history until it's back." : "VirtualDJ's decks can't be read any more - going by its history.");
        }
    }

    // VirtualDJ's decks (the plugin) each pass of the worker (about 3 times a second); its history, and whether VirtualDJ is
    // open, once a second (history).
    void look_at_virtualdj(bool history = true) {
        const double now = monotonic();
        if (now - vdj_checked_ >= 5) { vdj_ = virtualdj_running(); vdj_checked_ = now; }
        HistoryLook L = last_hist_;
        L.changed = false;
        if (history) {
            try { L = reader_.look(cfg_.history_folder); } catch (...) { L = HistoryLook{}; L.why = "VirtualDJ's history couldn't be read"; }
            last_hist_ = L;
        }
        hist_ok_ = L.ok;
        hist_why_ = L.why;
        if (L.ok && L.changed) onair_.history(reader_.tracks());
        try { look_at_decks(now); } catch (...) {}
        const bool ok = L.ok || onair_.live();
        const bool changed = onair_.version() != songs_version_;
        songs_version_ = onair_.version();
        if (changed) {
            const auto& t = onair_.songs();
            std::lock_guard<std::mutex> g(sh_.m);
            sh_.recent.clear();
            for (size_t i = t.size(); i > 0 && sh_.recent.size() < 60; --i) sh_.recent.push_back(t[i - 1]);
            sh_.recent_new = true;
        }
        if (bot_ && (changed || !ok)) bot_->history(onair_.songs(), ok, L.why);
        if (now - plugin_checked_ >= 3 || onair_.live() != (plugin_state_ == PLUGIN_WORKING)) {
            plugin_state_ = plugin_state(home_, onair_.live(), virtualdj_started());
            plugin_checked_ = now;
        }
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.vdj_running = vdj_;
        sh_.source_ok = ok;
        sh_.folder = L.folder;
        sh_.plugin_state = plugin_state_;
        sh_.vdj_home = w2u(home_);
        sh_.live = onair_.live();
        std::string src;
        if (onair_.live()) src = "Reading VirtualDJ's decks (the DJ Bot plugin)";
        else if (!L.ok) src = "Can't read VirtualDJ's history: " + L.why;
        else if (L.file.empty()) src = "Nothing in VirtualDJ's history yet";
        else src = "Reading VirtualDJ's history: " + L.file.substr(L.file.find_last_of("\\/") + 1);
        sh_.source = src + (vdj_ ? "   \xE2\x80\xA2   VirtualDJ is open" : "   \xE2\x80\xA2   VirtualDJ isn't open");
    }

    void publish() {
        const auto& t = onair_.songs();
        if (bot_) paused_ = bot_->paused();                           // (an admin may have typed !dj pause / resume)
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.have_song = !t.empty();
        sh_.now = t.empty() ? dj::Track{} : t.back();
        sh_.previous = t.size() < 2 ? "" : t[t.size() - 2].song();
        sh_.paused = paused_;
        sh_.can_order = onair_.live() && orders_ok_;
        sh_.posted = bot_ ? bot_->posted_count() : 0;
        if (t.empty()) {
            sh_.song_note = "";
        } else if (!bot_) {
            sh_.song_note = "Not connected - pick your room and click Connect to post it.";
            sh_.note_color = DIM;
        } else {
            const std::string song = t.back().song();
            if (paused_ && onair_.live() && onair_.on_air(t.back()) && bot_->last_posted() != song) { sh_.song_note = "Not posted - the bot is PAUSED."; sh_.note_color = WARN; }
            else if (bot_->waiting_song() == song) { sh_.song_note = "Posting it in a moment (the gap between song posts)..."; sh_.note_color = WARN; }
            else if (bot_->last_posted() == song) { sh_.song_note = "Posted in " + room_name_ + (g_watch_only ? " (watch only)" : ""); sh_.note_color = GOOD; }
            else if (!cfg_.auto_post) { sh_.song_note = "Not posted - posting new songs is OFF. Click Post it now to post it."; sh_.note_color = WARN; }
            else if (onair_.live() && !onair_.on_air(t.back())) { sh_.song_note = "Played earlier - nothing new is on air right now."; sh_.note_color = DIM; }
            else if (onair_.live()) { sh_.song_note = "Not posted (it was posted a few minutes ago) - click Post it now to post it."; sh_.note_color = DIM; }
            else { sh_.song_note = "Not posted (it played before you connected) - click Post it now to post it."; sh_.note_color = DIM; }
        }
    }

    bool said_loaded_ = false;

    void connect(const std::string& name) {
        disconnect();
        if (!plat_) { status("Couldn't connect: " + plat_error_, WARN); return; }
        RoomInfo info;
        bool found = false;
        try {
            for (const RoomInfo& r : list_rooms(PaltalkCfg(), plat_->api()))
                if (r.name == name) { info = r; found = true; break; }
        } catch (const std::exception& e) { log(std::string("Couldn't look for Paltalk rooms: ") + e.what(), "error"); }
        if (!found) { status("That room isn't open in Paltalk any more - click Refresh.", WARN); return; }
        room_ = std::make_unique<PaltalkRoom>(PaltalkCfg(), plat_->api(), plat_->ui(),
                                              [this](const std::string& t, const std::string& l) { log(t, l); }, logs_dir());
        room_->own_command = [](const std::string& s, const std::string& m, Command& out) { return dj::Bot::own_command(s, m, out); };
        room_->heard = [this](const std::string& s, const std::string&) { if (heard_.size() < 50) heard_.push_back(s); };
        Result r;
        try { r = room_->connect(info); } catch (const std::exception& e) { r = Result{false, e.what()}; }
        room_name_ = info.name;
        no_post_.real = room_.get();
        Room& target = g_watch_only ? static_cast<Room&>(no_post_) : static_cast<Room&>(*room_);
        bot_ = std::make_unique<dj::Bot>(target, [] { return monotonic(); }, [] { return (long long)std::time(nullptr); },
                                         [this](const std::string& t, const std::string& l) { log(t, l); });
        bot_->cfg = cfg_;
        bot_->onair = &onair_;
        bot_->load_requests(offline_->requests_text());              // (the queue goes with it)
        hook(*bot_);
        if (paused_) bot_->set_paused(true);
        heard_.clear();
        bot_->settings_changed = [this] {
            cfg_ = bot_->cfg;
            std::lock_guard<std::mutex> g(sh_.m);
            sh_.chat_cfg = cfg_;
            sh_.chat_cfg_new = true;
        };
        {
            std::lock_guard<std::mutex> g(sh_.m);
            sh_.connected = true;
            sh_.connected_new = true;
            sh_.room_name = info.name;
        }
        log(r.detail.empty() ? (r.ok ? "Connected to " : "Connecting to ") + info.name : r.detail, r.ok ? "info" : "warn");
        status(r.ok ? listening() : "Connecting to " + info.name + "... " + r.detail, r.ok ? GOOD : WARN);
        if (r.ok) {
            if (cfg_.post_loaded) { bot_->announce(loaded_text(cfg_.bold != dj::Config::BOLD_NONE)); bot_->hold_posts(4); }
            said_loaded_ = true;
        }
        // The first look at what VirtualDJ has played: the song on air (or, without the plugin, still playing) is posted.
        bot_->history(onair_.songs(), hist_ok_ || onair_.live(), hist_why_);
        last_room_read_ = -1e9;
    }

    void disconnect() {
        if (!room_) return;
        if (bot_ && said_loaded_ && cfg_.post_disconnected) {
            try { bot_->announce(bye_text(cfg_.bold != dj::Config::BOLD_NONE)); } catch (...) {}
        }
        said_loaded_ = false;
        if (bot_) { offline_->load_requests(bot_->requests_text()); paused_ = bot_->paused(); }
        bot_.reset();
        heard_.clear();
        try { room_->disconnect(); } catch (...) {}
        no_post_.real = nullptr;
        room_.reset();
        log("Disconnected from " + room_name_ + ".");
        room_name_.clear();
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.connected = false;
        sh_.connected_new = true;
        sh_.status = "Not connected - pick your room and click Connect.";
        sh_.status_color = SOFT;
    }

    // Get admins from Admin Console: Paltalk's "Admin Console: <room>" window (the room's Admin Console, opened from the room
    // in Paltalk) lists the room's admins on its Admins tab, each as an "Admin Item <name>". Connected, only that room's
    // console counts; not connected, any that is open. The window merges them into its list.
    void read_admin_console() {
        std::vector<std::string> found;
        std::string from;
        if (!plat_) {
            log("Get admins: couldn't use Paltalk: " + plat_error_, "warn");
        } else {
            const bool connected = room_ && !room_name_.empty();
            const std::string head = "Admin Console: ";
            try {
                for (Hwnd h : plat_->api().top_windows()) {
                    if (!plat_->api().is_visible(h)) continue;
                    const std::string title = plat_->api().win_title(h);
                    if (connected ? title != head + room_name_ : title.rfind(head, 0) != 0) continue;
                    from = title.substr(head.size());
                    ElementPtr root = plat_->ui().element_from_hwnd(h);
                    if (!root) continue;
                    for (auto& item : root->find_class("ui::rooms::ac::AdminItem")) {
                        const std::string n = item->name(), tag = "Admin Item ";
                        if (n.compare(0, tag.size(), tag) != 0) continue;
                        const std::string who = trim(n.substr(tag.size()));
                        bool twice = false;
                        for (const std::string& f : found) twice = twice || norm(f) == norm(who);
                        if (!who.empty() && !twice) found.push_back(who);
                    }
                    break;
                }
            } catch (const std::exception& e) {
                log(std::string("Get admins: Paltalk's Admin Console couldn't be read: ") + e.what(), "warn");
            } catch (...) {}
            if (from.empty())
                log("Get admins: no Admin Console" + std::string(connected ? " for " + room_name_ : "") + " is open. In Paltalk open the "
                    "room's Admin Console on its Admins tab, then click the button again.", "warn");
            else if (found.empty())
                log("Get admins: the Admin Console for " + from + " shows no admins - click its Admins tab, then the button again.", "warn");
            else
                log("Get admins: the Admin Console for " + from + " lists " + std::to_string(found.size()) +
                    (found.size() == 1 ? " admin: " : " admins: ") + pal::join(found, ", ") + ".");
        }
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.console_admins = found;
        sh_.console_from = from;
        sh_.console_new = true;
    }

    void refresh() {
        std::vector<std::string> names;
        if (plat_) {
            try {
                for (const RoomInfo& r : list_rooms(PaltalkCfg(), plat_->api()))
                    if (r.name.find("Created by SodaDaPimp") == std::string::npos) names.push_back(r.name);   // (not a bot's own window)
            } catch (const std::exception& e) { log(std::string("Couldn't look for Paltalk rooms: ") + e.what(), "error"); }
        }
        if (names.empty()) log(plat_ ? "No Paltalk room is open - open your room in Paltalk, then click Refresh." : "Couldn't use Paltalk: " + plat_error_, "warn");
        std::lock_guard<std::mutex> g(sh_.m);
        sh_.rooms = names;
        sh_.rooms_new = true;
        if (!sh_.connected) {
            sh_.status = names.empty() ? "No Paltalk room is open - open your room in Paltalk, then click Refresh."
                                       : "Not connected - pick your room and click Connect.";
            sh_.status_color = names.empty() ? WARN : SOFT;
        }
    }

    void run() {
        try { plat_ = make_platform(); } catch (const std::exception& e) { plat_error_ = e.what(); }
        refresh();
        look_at_virtualdj();
        double last_look = monotonic(), last_decks = last_look;
        bool quit = false;
        std::string last_error;
        while (!quit) {
            std::deque<Job> jobs;
            {
                std::unique_lock<std::mutex> g(jm_);
                cv_.wait_for(g, std::chrono::milliseconds(350), [this] { return !jobs_.empty(); });
                jobs.swap(jobs_);
            }
            for (Job& j : jobs) {
                try {
                    switch (j.kind) {
                        case Job::Refresh: refresh(); break;
                        case Job::Connect: connect(j.text); break;
                        case Job::Disconnect: disconnect(); break;
                        case Job::Settings: {
                            const bool folder_changed = j.cfg.history_folder != cfg_.history_folder;
                            cfg_ = j.cfg;
                            if (bot_) bot_->cfg = cfg_;
                            offline_->cfg = cfg_;
                            if (folder_changed) last_look = -1e9;
                            if (room_) status(listening(), GOOD);
                            break;
                        }
                        case Job::PostNow:
                            if (!bot_) log("Connect to your room first.", "warn");
                            else if (!bot_->post_now()) log("Nothing has played in VirtualDJ yet - there's no song to post.", "warn");
                            break;
                        case Job::Quit: quit = true; break;
                        case Job::Pause:
                            paused_ = j.text == "1";
                            if (bot_) bot_->set_paused(paused_, "the window's button");
                            else log(paused_ ? "The DJ Bot is paused." : "The DJ Bot is running again.");
                            break;
                        case Job::Mix: log("Mix Now..."); cur().mix_now(); break;
                        case Job::AutoLoad: log("Auto-load the top request..."); cur().autoload(); break;
                        case Job::RemoveReq: cur().remove_request((size_t)std::atoi(j.text.c_str())); break;
                        case Job::ClearReqs: cur().clear_requests(); break;
                        case Job::SearchReq: cur().search(j.text); break;
                        case Job::ReadAdmins: read_admin_console(); break;
                    }
                } catch (const std::exception& e) { log(std::string("Problem: ") + e.what(), "error"); }
            }
            if (quit) break;
            try {
                const double now = monotonic();
                if (now - last_look >= 1.0) { look_at_virtualdj(true); last_look = last_decks = now; }
                else if (now - last_decks >= 0.2) { look_at_virtualdj(false); last_decks = now; }   // (the decks: each pass, ~3 a second)
                if (room_ && bot_) {
                    if (now - last_room_read_ >= 3.0) {           // (keeps the hook on the room, and finds it again if Paltalk reopened it)
                        last_room_read_ = now;
                        Snapshot snap = room_->read();
                        if (!snap.ok && snap.error != last_error) {
                            log("Can't reach the room right now: " + snap.error, "warn");
                            status("Can't reach " + room_name_ + " right now: " + snap.error, WARN);
                        } else if (snap.ok && !last_error.empty()) {
                            status(listening(), GOOD);
                        }
                        last_error = snap.ok ? "" : snap.error;
                    }
                    const std::vector<Command> cmds = room_->poll_commands();
                    for (const std::string& s : heard_) bot_->heard(s);           // (a VIP's first line: the greeting first)
                    heard_.clear();
                    for (const Command& c : cmds) {
                        pal::Command mine;
                        if (!dj::Bot::own_command(c.sender, "!" + c.cmd + (c.target.empty() ? "" : " " + c.target), mine)) continue;
                        log(c.sender + " typed !" + c.cmd + (c.target.empty() ? "" : " " + c.target));
                        bot_->handle(c);
                    }
                    bot_->tick();
                }
                offline_->tick();
            } catch (const std::exception& e) {
                log(std::string("Problem (carrying on): ") + e.what(), "error");
            }
            publish();
        }
        try { disconnect(); } catch (...) {}
        PostMessageW(wnd_, WM_APP_CLOSED, 0, 0);
    }

    Shared& sh_;
    HWND wnd_;
    dj::Config cfg_;
    std::thread thread_;
    std::mutex jm_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::unique_ptr<Platform> plat_;
    std::string plat_error_ = "Paltalk isn't available on this computer";
    std::unique_ptr<PaltalkRoom> room_;
    NoPostRoom no_post_;
    std::unique_ptr<dj::Bot> bot_;
    NullRoom null_room_;
    std::unique_ptr<dj::Bot> offline_;
    bool paused_ = false;
    std::vector<std::string> heard_;                 // who typed a line, from the last look at the chat (VIP greetings)
    struct SentOrder { long long id, at; std::string action, words; };
    std::deque<SentOrder> sent_orders_;
    std::set<long long> sent_ids_, answered_;
    long long last_order_id_ = 0;
    bool orders_ok_ = false;
    std::string room_name_;
    HistoryReader reader_;
    dj::OnAir onair_{[] { return monotonic(); }, [] { return (long long)std::time(nullptr); }};
    int songs_version_ = -1, plugin_state_ = -1;
    double decks_stale_since_ = -1, plugin_checked_ = -1e9;
    std::wstring home_;
    bool hist_ok_ = false, vdj_ = false;
    std::string hist_why_ = "not read yet";
    HistoryLook last_hist_;                          // (the history's last look, for the deck looks in between)
    double vdj_checked_ = -1e9, last_room_read_ = -1e9;
};

// ------------------------------------------------------------------ the window
struct Ui {
    HWND wnd = 0, rooms = 0, refresh = 0, connect = 0, status = 0, size = 0, min = 0, close = 0;
    HWND source = 0, card = 0, postnow = 0, autobtn = 0, plugin = 0, pause = 0, mix = 0;
    HWND tabs[PAGES] = {};
    HWND reqlist = 0, autoload = 0, reqdone = 0, reqclear = 0, reqhint = 0;           // Requests
    HWND played = 0;                                                                   // Played
    HWND line = 0, example = 0, autochk = 0, onconnect = 0, bold = 0, loaded = 0, gap = 0, repeat = 0, folder = 0, browse = 0,
         findit = 0, openhist = 0;                                                     // Settings
    HWND commands = 0, requests_chk = 0, autosearch = 0, vipgreet = 0, maxreq = 0, replay = 0, soundgap = 0, vips = 0,
         vipline = 0;                                                                  // Room & VIPs
    HWND adminlist = 0, adminbox = 0, addadmin = 0, deladmin = 0, clearadmins = 0, console = 0, dotcmds = 0, protect = 0;   // Admins
    HWND help = 0;                                                                     // How it works
    HWND save = 0, openlog = 0, log = 0, tip = 0;
    HFONT font = 0, bold_font = 0, small_font = 0, section_font = 0;
    HBRUSH box = 0, sky = 0;
    HBITMAP sky_bmp = 0;
    int dpi = 96, size_pct = 80, page = 0, building = -1;
    std::map<HWND, int> page_of;
    std::map<HWND, COLORREF> color, button_color;
    Saved saved;
    Shared shared;
    std::unique_ptr<Worker> worker;
    bool closing = false, connected = false, saved_flash = false;
    ULONGLONG notice_until = 0;
    std::vector<std::string> room_names;
    std::string room_name, hist_folder, vdj_home;
    int plugin_state = -1, plugin_seen = -2;
    bool vdj_running = false;
    bool have_song = false;
    dj::Track now;
    std::string song_note, played_text;
    COLORREF note_color = DIM;
    std::string shown_fields;            // the settings as last saved / filled in (anything else is an unsaved edit)
    std::vector<dj::Request> requests;   // the request queue, as the list shows it
    bool paused = false, can_order = false;
    std::string previous;                // the song before the one on the card
    ULONGLONG clear_armed_until = 0;     // Clear All Queue was clicked once: a second click within 4 s clears it
    ULONGLONG admins_armed_until = 0;    // the same for Clear all (the admin list)
    NOTIFYICONDATAW tray{};
    bool tray_on = false;
    UINT taskbar_created = 0;
};
Ui g;

int S(int v) { return MulDiv(v, g.dpi * g.size_pct, 96 * 100); }
double scale() { return g.dpi * g.size_pct / 9600.0; }
void update_save_look();
void apply_plugin_look();
void took_console_admins(const std::vector<std::string>& found, const std::string& from);

HWND make(const wchar_t* cls, const std::string& text, DWORD style, int x, int y, int w, int h, int id, HFONT f, DWORD ex = 0) {
    HWND h2 = CreateWindowExW(ex, cls, u2w(text).c_str(), WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), g.wnd,
                              (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h2, WM_SETFONT, (WPARAM)f, TRUE);
    if (g.building >= 0) g.page_of[h2] = g.building;
    return h2;
}
HWND label(const std::string& text, int x, int y, int w, int h = 20, HFONT f = nullptr, COLORREF c = TEXT) {
    HWND h2 = make(L"STATIC", text, SS_LEFT | SS_NOPREFIX, x, y, w, h, 0, f ? f : g.font);
    g.color[h2] = c;
    return h2;
}
HWND edit(int x, int y, int w, int id, DWORD extra = 0) {
    HWND h2 = make(L"EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER | extra, x, y, w, 24, id, g.font);
    SetWindowTheme(h2, L"DarkMode_CFD", nullptr);
    return h2;
}
HWND check(const std::string& text, int x, int y, int w, int id) {
    HWND h2 = make(L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, w, 22, id, g.font);
    SetWindowTheme(h2, L"", L"");
    g.color[h2] = TEXT;
    return h2;
}
HWND button(const std::string& text, int x, int y, int w, int h, int id, COLORREF c) {
    HWND h2 = make(L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP, x, y, w, h, id, g.bold_font);
    g.button_color[h2] = c;
    return h2;
}
HWND textbox(const std::string& text, int x, int y, int w, int h, int id) {
    HWND h2 = make(L"EDIT", text, ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_BORDER, x, y, w, h, id, g.small_font);
    SetWindowTheme(h2, L"DarkMode_Explorer", nullptr);
    return h2;
}
void tip(HWND h, const std::string& text) {
    if (!g.tip || !h) return;
    static std::vector<std::wstring> keep;      // (the tooltip keeps a pointer to the words)
    keep.push_back(u2w(text));
    TOOLINFOW ti{};
    ti.cbSize = sizeof ti;
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = g.wnd;
    ti.uId = (UINT_PTR)h;
    ti.lpszText = &keep.back()[0];
    SendMessageW(g.tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

std::string text_of(HWND h) {
    const int n = GetWindowTextLengthW(h);
    std::wstring w((size_t)n + 1, L'\0');
    GetWindowTextW(h, &w[0], n + 1);
    w.resize((size_t)n);
    return w2u(w);
}
void set_text(HWND h, const std::string& s) { if (h && text_of(h) != s) SetWindowTextW(h, u2w(s).c_str()); }
void set_color(HWND h, COLORREF c) { if (g.color[h] != c) { g.color[h] = c; InvalidateRect(h, nullptr, TRUE); } }
bool checked(HWND h) { return SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED; }
void set_check(HWND h, bool on) { SendMessageW(h, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }

void add_log(const std::vector<std::string>& lines) {
    if (lines.empty() || !g.log) return;
    if (GetWindowTextLengthW(g.log) > 80000) SetWindowTextW(g.log, L"");
    std::string add;
    for (auto& l : lines) add += (GetWindowTextLengthW(g.log) || !add.empty() ? "\r\n" : "") + l;
    const int n = GetWindowTextLengthW(g.log);
    SendMessageW(g.log, EM_SETSEL, n, n);
    SendMessageW(g.log, EM_REPLACESEL, FALSE, (LPARAM)u2w(add).c_str());
    SendMessageW(g.log, EM_SCROLLCARET, 0, 0);
}

// A short note in the status line for 10 seconds (and in the log), with a beep for a problem - never a box to click OK on.
void note(const std::string& text, COLORREF color = WARN) {
    g.notice_until = GetTickCount64() + 10000;
    set_text(g.status, text);
    set_color(g.status, color);
    add_log({stamp("%H:%M:%S") + (color == WARN ? "  ! " : "  ") + text});
    if (color == WARN) MessageBeep(MB_OK);
}

void show_page(int p) {
    g.page = std::max(0, std::min(PAGES - 1, p));
    for (auto& x : g.page_of) ShowWindow(x.first, x.second == g.page ? SW_SHOWNA : SW_HIDE);
    for (int i = 0; i < PAGES; ++i) {
        if (!g.tabs[i]) continue;
        g.button_color[g.tabs[i]] = i == g.page ? B_RED : B_DARK;
        InvalidateRect(g.tabs[i], nullptr, FALSE);
    }
}

// ------------------------------------------------------------------ settings <-> window
std::string fields_signature();

std::vector<std::string> split_names(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    auto push = [&]() {
        std::string n = trim(cur);
        while (!n.empty() && n[0] == '@') n = trim(n.substr(1));
        if (!n.empty()) {
            bool have = false;
            for (auto& x : out) if (norm(x) == norm(n)) have = true;
            if (!have) out.push_back(n);
        }
        cur.clear();
    };
    for (char c : s) { if (c == ',' || c == ';' || c == '\n' || c == '\r') push(); else cur += c; }
    push();
    return out;
}

// The names in a list box, top to bottom; and a list box filled with names.
std::vector<std::string> list_items(HWND box) {
    std::vector<std::string> out;
    const int n = box ? (int)SendMessageW(box, LB_GETCOUNT, 0, 0) : 0;
    for (int i = 0; i < n; ++i) {
        const int len = (int)SendMessageW(box, LB_GETTEXTLEN, i, 0);
        std::wstring w((size_t)std::max(0, len) + 1, L'\0');
        SendMessageW(box, LB_GETTEXT, i, (LPARAM)&w[0]);
        w.resize((size_t)std::max(0, len));
        out.push_back(w2u(w));
    }
    return out;
}
void fill_list(HWND box, const std::vector<std::string>& names) {
    if (!box || list_items(box) == names) return;
    SendMessageW(box, LB_RESETCONTENT, 0, 0);
    for (const std::string& n : names) SendMessageW(box, LB_ADDSTRING, 0, (LPARAM)u2w(n).c_str());
}

void fill_fields(const dj::Config& c) {
    set_text(g.line, c.line);
    set_check(g.autochk, c.auto_post);
    set_check(g.onconnect, c.post_on_connect);
    SendMessageW(g.bold, CB_SETCURSEL, (WPARAM)std::max(0, std::min(2, c.bold)), 0);
    set_check(g.loaded, c.post_loaded && c.post_disconnected);
    set_text(g.gap, std::to_string(c.gap_seconds));
    set_text(g.repeat, std::to_string(c.repeat_minutes));
    set_text(g.folder, c.history_folder);
    set_check(g.commands, c.commands);
    set_check(g.requests_chk, c.requests);
    set_check(g.autosearch, c.auto_search);
    set_check(g.vipgreet, c.vip_greet);
    set_text(g.maxreq, std::to_string(c.max_requests));
    set_text(g.replay, std::to_string(c.replay_minutes));
    set_text(g.soundgap, std::to_string(c.sound_gap));
    fill_list(g.adminlist, c.admins);
    set_check(g.dotcmds, c.dot_commands);
    set_check(g.protect, c.protect_admins);
    set_text(g.vips, join(c.vips, ", "));
    set_text(g.vipline, c.vip_line);
    g.shown_fields = fields_signature();
    update_save_look();
}

// The settings in the window. False (and `bad` = the box to fix) when a number can't be used.
bool read_fields(dj::Config& c, std::string& why, HWND& bad) {
    auto num = [&](HWND box, const char* what, int lo, int hi, int& out) {
        const std::string t = trim(text_of(box));
        bool ok = !t.empty() && t.size() < 7;
        for (char ch : t) if (ch < '0' || ch > '9') ok = false;
        const int v = ok ? std::atoi(t.c_str()) : -1;
        if (!ok || v < lo || v > hi) {
            why = std::string(what) + " must be a number from " + std::to_string(lo) + " to " + std::to_string(hi) + ".";
            bad = box;
            return false;
        }
        out = v;
        return true;
    };
    c = g.saved.cfg;
    const std::string line = trim(text_of(g.line));
    c.line = line.empty() ? dj::Config{}.line : line;
    if (c.line.find('{') == std::string::npos) {
        why = "The line needs {song} in it (where the song's name goes) - or {artist} and {title}.";
        bad = g.line;
        return false;
    }
    c.auto_post = checked(g.autochk);
    c.post_on_connect = checked(g.onconnect);
    c.bold = std::max(0, (int)SendMessageW(g.bold, CB_GETCURSEL, 0, 0));
    c.post_loaded = c.post_disconnected = checked(g.loaded);
    if (!num(g.gap, "The wait between song posts", 0, 600, c.gap_seconds)) return false;
    if (!num(g.repeat, "The minutes before the same song is posted again", 0, 600, c.repeat_minutes)) return false;
    c.history_folder = trim(text_of(g.folder));
    c.commands = checked(g.commands);
    c.requests = checked(g.requests_chk);
    c.auto_search = checked(g.autosearch);
    c.vip_greet = checked(g.vipgreet);
    if (!num(g.maxreq, "Max requests per person", 0, 20, c.max_requests)) return false;
    if (!num(g.replay, "The replay cooldown", 0, 600, c.replay_minutes)) return false;
    if (!num(g.soundgap, "The VIPs' soundboard gap", 0, 600, c.sound_gap)) return false;
    c.admins = list_items(g.adminlist);
    c.dot_commands = checked(g.dotcmds);
    c.protect_admins = checked(g.protect);
    c.vips = split_names(text_of(g.vips));
    const std::string vl = trim(text_of(g.vipline));
    c.vip_line = vl.empty() ? dj::Config{}.vip_line : vl;
    return true;
}

std::string fields_signature() {
    std::string s;
    for (HWND h : {g.line, g.gap, g.repeat, g.folder, g.vips, g.vipline, g.maxreq, g.replay, g.soundgap}) s += text_of(h) + "\x1f";
    s += std::to_string((int)SendMessageW(g.bold, CB_GETCURSEL, 0, 0));
    for (HWND h : {g.autochk, g.onconnect, g.loaded, g.commands, g.requests_chk, g.autosearch, g.vipgreet, g.dotcmds, g.protect})
        s += checked(h) ? "1" : "0";
    return s + "\x1f" + join(list_items(g.adminlist), "|");
}

void update_save_look() {
    if (!g.save || g.saved_flash) return;
    const bool u = fields_signature() != g.shown_fields;
    const COLORREF c = u ? B_GOLD : B_GREEN;
    const std::string t = u ? "Save changes" : "Save settings";
    if (g.button_color[g.save] != c || text_of(g.save) != t) {
        g.button_color[g.save] = c;
        SetWindowTextW(g.save, u2w(t).c_str());
        InvalidateRect(g.save, nullptr, FALSE);
    }
}

void apply_auto_look() {
    const bool on = g.saved.cfg.auto_post;
    set_text(g.autobtn, on ? "Auto-Post: ON" : "Auto-Post: OFF");
    g.button_color[g.autobtn] = on ? B_GREEN : B_DARK;
    InvalidateRect(g.autobtn, nullptr, FALSE);
}

void apply_pause_look() {
    set_text(g.pause, g.paused ? "Bot: PAUSED" : "Bot: RUNNING");
    g.button_color[g.pause] = g.paused ? B_GOLD : B_GREEN;
    InvalidateRect(g.pause, nullptr, FALSE);
}

bool save_settings(bool quiet = false) {
    dj::Config c;
    std::string why;
    HWND bad = 0;
    if (!read_fields(c, why, bad)) {
        if (bad) {
            if (g.page_of.count(bad)) show_page(g.page_of[bad]);
            SetFocus(bad);
            SendMessageW(bad, EM_SETSEL, 0, -1);
        }
        note(why);
        return false;
    }
    g.saved.cfg = c;
    save_saved(g.saved);
    if (g.worker) g.worker->send(Job{Job::Settings, "", c});
    g.shown_fields = fields_signature();
    if (!quiet) {
        g.saved_flash = true;
        g.button_color[g.save] = B_GREEN;
        SetWindowTextW(g.save, L"Saved!");
        InvalidateRect(g.save, nullptr, FALSE);
        SetTimer(g.wnd, 2, 1400, nullptr);
    }
    update_save_look();
    apply_auto_look();
    return true;
}

// The line the current song would be posted as, with the settings in the window.
std::string example_line() {
    struct Quiet : Room {
        Snapshot read() override { return {}; }
        Result post(const std::string&) override { return {true, ""}; }
        Result dot(const std::string&) override { return {false, ""}; }
        Result undot(const std::string&) override { return {false, ""}; }
    } room;
    dj::Bot b(room, [] { return 0.0; }, [] { return 0LL; });
    b.cfg.line = trim(text_of(g.line));
    dj::Track t = g.now;
    if (!g.have_song) { t.path = "C:\\Music\\E-40 My Shit Bang.mp3"; t.length = 256.3; }
    return b.line_for(t);
}

void update_example() {
    set_text(g.example, (g.have_song ? "Now: " : "Like: ") + example_line());
}

// ------------------------------------------------------------------ the look
Gdiplus::Bitmap* banner_picture() {
    HMODULE me = GetModuleHandleW(nullptr);
    HRSRC r = FindResourceW(me, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10));      // RT_RCDATA
    if (!r) return nullptr;
    HGLOBAL h = LoadResource(me, r);
    const void* bytes = h ? LockResource(h) : nullptr;
    const DWORD size = SizeofResource(me, r);
    if (!bytes || !size) return nullptr;
    IStream* stream = SHCreateMemStream((const BYTE*)bytes, size);
    if (!stream) return nullptr;
    Gdiplus::Bitmap* pic = Gdiplus::Bitmap::FromStream(stream);
    stream->Release();
    if (pic && pic->GetLastStatus() != Gdiplus::Ok) { delete pic; pic = nullptr; }
    return pic;
}

void round_rect(Gdiplus::GraphicsPath& p, float x, float y, float w, float h, float r) {
    p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    p.CloseFigure();
}

Gdiplus::Color shade_of(COLORREF c, float f, BYTE a = 255) {
    auto ch = [f](int v) { return (BYTE)std::min(255.0f, std::max(0.0f, f >= 1 ? v + (255 - v) * (f - 1) : v * f)); };
    return Gdiplus::Color(a, ch(GetRValue(c)), ch(GetGValue(c)), ch(GetBValue(c)));
}

// The panther emblem (the program's icon) drawn at a size, through the Graphics' own DC so its soft edge stays.
void draw_emblem(Gdiplus::Graphics& gr, float x, float y, float d) {
    const int n = std::max(8, (int)std::lround(d));
    HICON ic = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, n, n, LR_DEFAULTCOLOR);
    if (!ic) return;
    HDC dc = gr.GetHDC();
    DrawIconEx(dc, (int)std::lround(x), (int)std::lround(y), ic, n, n, 0, nullptr, DI_NORMAL);
    gr.ReleaseHDC(dc);
    DestroyIcon(ic);
}

// The card's record: black vinyl with a gold rim, and the panther emblem for its label.
void draw_record(Gdiplus::Graphics& gr, float x, float y, float d) {
    using namespace Gdiplus;
    LinearGradientBrush rim(PointF(x, y), PointF(x + d, y + d), Color(255, 255, 214, 90), Color(255, 186, 120, 10));
    gr.FillEllipse(&rim, x - d * 0.035f, y - d * 0.035f, d * 1.07f, d * 1.07f);
    SolidBrush vinyl(Color(255, 14, 12, 12));
    gr.FillEllipse(&vinyl, x, y, d, d);
    Pen groove(Color(255, 54, 50, 48), std::max(1.0f, d / 60));
    for (float f = 0.9f; f > 0.6f; f -= 0.08f) gr.DrawEllipse(&groove, x + d * (1 - f) / 2, y + d * (1 - f) / 2, d * f, d * f);
    Pen shine(Color(70, 255, 255, 255), std::max(1.0f, d / 40));
    gr.DrawArc(&shine, x + d * 0.08f, y + d * 0.08f, d * 0.84f, d * 0.84f, 200, 50);
    draw_emblem(gr, x + d * 0.22f, y + d * 0.22f, d * 0.56f);
}

// The whole background, painted once (and again at another Window size): the title bar, the banner (the whole picture at full
// width), a neon edge under it, and the dark club body with panels behind the card and the page.
HBITMAP paint_sky(int W, int H) {
    using namespace Gdiplus;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, W, H);
    ReleaseDC(nullptr, screen);
    HGDIOBJ old = SelectObject(mem, bmp);
    {
        Graphics gr(mem);
        gr.SetSmoothingMode(SmoothingModeAntiAlias);
        gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const float k = (float)scale();
        const float th = TITLE_H * k, bh = th + BANNER_H * k;
        LinearGradientBrush bar(PointF(0, -1), PointF(0, th + 1), Color(255, 30, 16, 16), Color(255, 10, 7, 8));
        gr.FillRectangle(&bar, 0.0f, 0.0f, (float)W, th);
        LinearGradientBrush body(PointF(0, bh - 1), PointF(0, (float)H + 1), Color(255, 16, 12, 12), Color(255, 5, 4, 5));
        gr.FillRectangle(&body, 0.0f, bh, (float)W, H - bh);
        {   // the stage lights' haze in the body: red on the left, green on the right, purple low down (the crowd)
            int one = 1;
            auto haze = [&](float x, float y, float w, float h, Color c) {
                GraphicsPath p;
                p.AddEllipse(x, y, w, h);
                PathGradientBrush pg(&p);
                pg.SetCenterColor(c);
                Color edge(0, c.GetR(), c.GetG(), c.GetB());
                pg.SetSurroundColors(&edge, &one);
                gr.FillRectangle(&pg, 0.0f, bh, (float)W, H - bh);
            };
            haze(-0.35f * W, bh - 0.05f * H, 0.9f * W, 0.6f * H, Color(40, 230, 30, 36));
            haze(0.45f * W, bh + 0.05f * H, 0.9f * W, 0.6f * H, Color(34, 30, 200, 80));
            haze(0.05f * W, bh + 0.45f * H, 0.9f * W, 0.6f * H, Color(30, 140, 50, 220));
        }
        if (Bitmap* pic = banner_picture()) {
            gr.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            gr.SetPixelOffsetMode(PixelOffsetModeHighQuality);
            ImageAttributes wrap;
            wrap.SetWrapMode(WrapModeTileFlipXY);
            gr.DrawImage(pic, RectF(0, th, (float)W, BANNER_H * k), 0, 0, (REAL)pic->GetWidth(), (REAL)pic->GetHeight(), UnitPixel, &wrap);
            delete pic;
            gr.SetPixelOffsetMode(PixelOffsetModeDefault);
        } else {
            SolidBrush plain(Color(255, 30, 16, 52));
            gr.FillRectangle(&plain, 0.0f, th, (float)W, BANNER_H * k);
        }
        // the edge under the banner: the flag's red, the gold of the lights, the flag's green - and a soft shadow
        LinearGradientBrush edge(PointF(-1, 0), PointF((float)W + 1, 0), Color(255, 220, 30, 36), Color(255, 24, 170, 70));
        {
            Color cols[3] = {Color(255, 220, 30, 36), Color(255, 255, 204, 70), Color(255, 24, 170, 70)};
            REAL at[3] = {0.0f, 0.5f, 1.0f};
            edge.SetInterpolationColors(cols, at, 3);
        }
        gr.FillRectangle(&edge, 0.0f, bh - 2 * k, (float)W, 3 * k);
        LinearGradientBrush shade(PointF(0, bh), PointF(0, bh + 12 * k), Color(140, 0, 0, 0), Color(0, 0, 0, 0));
        gr.FillRectangle(&shade, 0.0f, bh + 1, (float)W, 11 * k);
        auto panel = [&](float y, float h) {
            GraphicsPath p;
            round_rect(p, 8 * k, y * k, W - 16 * k, h * k, 10 * k);
            SolidBrush fill(Color(90, 0, 0, 0));
            gr.FillPath(&fill, &p);
            Pen rim(Color(90, 255, 204, 70), 1.0f * k);
            gr.DrawPath(&rim, &p);
        };
        panel(PAGE_Y - 8, PAGE_H + 12);
        // the title bar's words and mark
        draw_emblem(gr, 9 * k, 5 * k, 24 * k);
        FontFamily fam(L"Segoe UI");
        Font big(&fam, 15.0f * k, FontStyleBold, UnitPixel), small(&fam, 11.5f * k, FontStyleRegular, UnitPixel);
        StringFormat mid;
        mid.SetLineAlignment(StringAlignmentCenter);
        mid.SetFormatFlags(StringFormatFlagsNoWrap);
        SolidBrush white(Color(255, 246, 240, 232)), pink(Color(255, 255, 204, 70));
        const RectF title(38 * k, 0, W * 0.6f, th);
        gr.DrawString(L"PALTALK DJ BOT", -1, &big, title, &mid, &white);
        RectF got;
        gr.MeasureString(L"PALTALK DJ BOT", -1, &big, title, &mid, &got);
        gr.DrawString(L"Created by SodaDaPimp", -1, &small, RectF(title.X + got.Width + 4 * k, 1 * k, W * 0.4f, th), &mid, &pink);
    }
    SelectObject(mem, old);
    DeleteDC(mem);
    return bmp;
}

void make_background() {
    if (g.sky) DeleteObject(g.sky);
    if (g.sky_bmp) DeleteObject(g.sky_bmp);
    g.sky_bmp = paint_sky(S(CLIENT_W), S(CLIENT_H));
    g.sky = CreatePatternBrush(g.sky_bmp);
}

void paint_sky_on(HDC dc, const RECT& r) {
    if (!g.sky_bmp) return;
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, g.sky_bmp);
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, mem, r.left, r.top, SRCCOPY);
    SelectObject(mem, old);
    DeleteDC(mem);
}

LRESULT on_sky(HDC dc, HWND c) {
    POINT pt{0, 0};
    MapWindowPoints(c, g.wnd, &pt, 1);
    SetBrushOrgEx(dc, -pt.x, -pt.y, nullptr);
    SetBkMode(dc, TRANSPARENT);
    return (LRESULT)g.sky;
}

void sky_behind(HWND child, HDC mem, int w, int h) {
    POINT pt{0, 0};
    MapWindowPoints(child, g.wnd, &pt, 1);
    HDC sky = CreateCompatibleDC(mem);
    HGDIOBJ o2 = SelectObject(sky, g.sky_bmp);
    BitBlt(mem, 0, 0, w, h, sky, pt.x, pt.y, SRCCOPY);
    SelectObject(sky, o2);
    DeleteDC(sky);
}

// A chunky, glossy, rounded button in the banner's neon colours.
void draw_button(const DRAWITEMSTRUCT* d) {
    using namespace Gdiplus;
    const RECT rc = d->rcItem;
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    HDC mem = CreateCompatibleDC(d->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d->hDC, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    if (g.sky_bmp) sky_behind(d->hwndItem, mem, w, h);
    const bool down = (d->itemState & ODS_SELECTED) != 0, off = (d->itemState & ODS_DISABLED) != 0;
    const bool focus = (d->itemState & ODS_FOCUS) != 0 && !(d->itemState & ODS_NOFOCUSRECT);
    {
        Graphics gr(mem);
        gr.SetSmoothingMode(SmoothingModeAntiAlias);
        gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const float k = (float)scale();
        if (d->CtlID == ID_MIN || d->CtlID == ID_CLOSE) {
            if (down) {
                SolidBrush hi(d->CtlID == ID_CLOSE ? Color(255, 196, 43, 28) : Color(60, 255, 255, 255));
                gr.FillRectangle(&hi, 0, 0, w, h);
            }
            Pen pen(Color(255, 238, 236, 255), 1.4f * k);
            const float cx = w / 2.0f, cy = h / 2.0f, r = 5.0f * k;
            if (d->CtlID == ID_MIN) gr.DrawLine(&pen, cx - r, cy, cx + r, cy);
            else { gr.DrawLine(&pen, cx - r, cy - r, cx + r, cy + r); gr.DrawLine(&pen, cx - r, cy + r, cx + r, cy - r); }
        } else {
            const auto bc = g.button_color.find(d->hwndItem);
            const COLORREF base = off ? RGB(58, 52, 52) : bc != g.button_color.end() ? bc->second : B_DARK;
            const float depth = 3 * k, r = std::min(9 * k, h / 3.0f);
            const float sink = down ? depth - 1 * k : 0;
            GraphicsPath under;
            round_rect(under, 1, depth + 1, w - 2.0f, h - depth - 2.0f, r);
            SolidBrush underb(shade_of(base, 0.45f));
            gr.FillPath(&underb, &under);
            GraphicsPath face;
            round_rect(face, 1, 1 + sink, w - 2.0f, h - depth - 2.0f, r);
            LinearGradientBrush faceb(PointF(0, 1 + sink), PointF(0, h - depth + sink), shade_of(base, down ? 0.92f : 1.16f),
                                      shade_of(base, down ? 0.76f : 0.88f));
            gr.FillPath(&faceb, &face);
            GraphicsPath shine;
            round_rect(shine, 4 * k, 2.5f * k + sink, w - 8 * k, (h - depth) * 0.38f, r * 0.8f);
            SolidBrush shineb(Color(off ? 22 : 58, 255, 255, 255));
            gr.FillPath(&shineb, &shine);
            Pen rim(focus ? Color(255, 255, 214, 90) : shade_of(base, 0.55f), (focus ? 2.0f : 1.2f) * k);
            gr.DrawPath(&rim, &face);
            wchar_t text[256] = {0};
            GetWindowTextW(d->hwndItem, text, 255);
            LOGFONTW lf{};
            GetObjectW((HFONT)SendMessageW(d->hwndItem, WM_GETFONT, 0, 0), sizeof lf, &lf);
            Font font(mem, &lf);
            FontFamily fam;
            font.GetFamily(&fam);
            StringFormat centre;
            centre.SetAlignment(StringAlignmentCenter);
            centre.SetLineAlignment(StringAlignmentCenter);
            centre.SetFormatFlags(StringFormatFlagsNoWrap);
            const RectF space(3 * k, sink, w - 6 * k, h - depth);
            GraphicsPath words;
            REAL em = (REAL)std::abs(lf.lfHeight) * 0.98f;
            for (int i = 0; i < 10; ++i) {
                words.Reset();
                words.AddString(text, -1, &fam, FontStyleBold, em, space, &centre);
                RectF got;
                words.GetBounds(&got);
                if (got.Width <= space.Width - 2 * k && got.Height <= space.Height) break;
                em *= 0.92f;
            }
            Pen edge(Color(off ? 80 : 170, 12, 6, 6), 3 * k);
            edge.SetLineJoin(LineJoinRound);
            gr.DrawPath(&edge, &words);
            SolidBrush white(off ? Color(255, 156, 146, 140) : Color(255, 255, 255, 255));
            gr.FillPath(&white, &words);
        }
    }
    BitBlt(d->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// The NOW PLAYING card: the record, the song, how long it is and when VirtualDJ logged it, and whether it was posted.
void paint_card(HWND h, HDC dc) {
    using namespace Gdiplus;
    RECT rc;
    GetClientRect(h, &rc);
    const int w = rc.right, hh = rc.bottom;
    if (w <= 0 || hh <= 0) return;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w, hh);
    HGDIOBJ old = SelectObject(mem, bmp);
    if (g.sky_bmp) sky_behind(h, mem, w, hh);
    {
        Graphics gr(mem);
        gr.SetSmoothingMode(SmoothingModeAntiAlias);
        gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const float k = (float)scale();
        GraphicsPath card;
        round_rect(card, 1, 1, w - 2.0f, hh - 2.0f, 12 * k);
        LinearGradientBrush fill(PointF(0, 0), PointF((float)w, (float)hh), Color(255, 44, 12, 14), Color(255, 8, 20, 12));
        gr.FillPath(&fill, &card);
        LinearGradientBrush rimb(PointF(0, 0), PointF((float)w, 0), Color(255, 220, 30, 36), Color(255, 24, 170, 70));
        {
            Color cols[3] = {Color(255, 220, 30, 36), Color(255, 255, 204, 70), Color(255, 24, 170, 70)};
            REAL at[3] = {0.0f, 0.5f, 1.0f};
            rimb.SetInterpolationColors(cols, at, 3);
        }
        Pen rim(&rimb, (g.have_song ? 2.0f : 1.2f) * k);
        gr.DrawPath(&rim, &card);
        const float d = hh - 20 * k;
        draw_record(gr, 12 * k, 10 * k, d);
        FontFamily fam(L"Segoe UI");
        Font song(&fam, 18 * k, FontStyleBold, UnitPixel), small(&fam, 12 * k, FontStyleRegular, UnitPixel),
             note(&fam, 12 * k, FontStyleBold, UnitPixel);
        StringFormat left;
        left.SetLineAlignment(StringAlignmentCenter);
        left.SetFormatFlags(StringFormatFlagsNoWrap);
        left.SetTrimming(StringTrimmingEllipsisCharacter);
        SolidBrush white(Color(255, 250, 246, 238)), soft(Color(255, 214, 202, 186)), dim(Color(255, 150, 136, 124)),
                   gold(Color(255, 255, 204, 70));
        const float tx = 12 * k + d + 16 * k, tw = w - tx - 12 * k;
        if (!g.have_song) {
            gr.DrawString(L"Waiting for VirtualDJ...", -1, &song, RectF(tx, 8 * k, tw, 26 * k), &left, &soft);
            gr.DrawString(L"Play a song - it shows here once the room hears it (with the plugin),", -1, &small,
                          RectF(tx, 38 * k, tw, 18 * k), &left, &dim);
            gr.DrawString(L"or once VirtualDJ puts it in its history (a while after it starts).", -1, &small,
                          RectF(tx, 56 * k, tw, 18 * k), &left, &dim);
        } else {
            gr.DrawString(u2w(g.now.song()).c_str(), -1, &song, RectF(tx, 6 * k, tw, 26 * k), &left, &white);
            std::string sub;
            if (g.now.length > 0) sub = dj::length_text(g.now.length) + " long";
            if (g.now.deck > 0) sub += (sub.empty() ? "" : "   \xE2\x80\xA2   ") + std::string("on deck ") + std::to_string(g.now.deck) +
                                       (g.now.clock.empty() ? "" : " since " + g.now.clock);
            else if (!g.now.clock.empty()) sub += (sub.empty() ? "" : "   \xE2\x80\xA2   ") + std::string("VirtualDJ logged it at ") + g.now.clock;
            if (!g.now.path.empty()) {
                const size_t dot = g.now.path.find_last_of('.');
                if (dot != std::string::npos && g.now.path.size() - dot <= 6)
                    sub += (sub.empty() ? "" : "   \xE2\x80\xA2   ") + lower_ascii(g.now.path.substr(dot + 1));
            }
            gr.DrawString(u2w(sub).c_str(), -1, &small, RectF(tx, 31 * k, tw, 18 * k), &left, &soft);
            if (!g.previous.empty()) {
                RectF got;
                gr.MeasureString(L"Previous:  ", -1, &note, PointF(0, 0), &got);
                gr.DrawString(L"Previous:", -1, &note, RectF(tx, 49 * k, tw, 18 * k), &left, &gold);
                gr.DrawString(u2w(g.previous).c_str(), -1, &small, RectF(tx + got.Width, 49 * k, tw - got.Width, 18 * k), &left, &soft);
            }
            const COLORREF c = g.note_color;
            SolidBrush nb(Color(255, GetRValue(c), GetGValue(c), GetBValue(c)));
            gr.DrawString(u2w(g.song_note).c_str(), -1, &note, RectF(tx, 68 * k, tw, 18 * k), &left, &nb);
        }
    }
    BitBlt(dc, 0, 0, w, hh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LRESULT CALLBACK card_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            paint_card(h, dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_NCHITTEST: return HTTRANSPARENT;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// A request in the list: its place (green for the next one up, red for the rest), the song, who asked, whether VirtualDJ has
// it (its search, when VDJ Auto-Search is on) and when it was asked for.
void draw_request(const DRAWITEMSTRUCT* d) {
    using namespace Gdiplus;
    const RECT rc = d->rcItem;
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    HDC mem = CreateCompatibleDC(d->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d->hDC, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    {
        Graphics gr(mem);
        gr.SetSmoothingMode(SmoothingModeAntiAlias);
        gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const float k = (float)scale();
        const bool sel = (d->itemState & ODS_SELECTED) != 0;
        const bool item = d->itemID != (UINT)-1 && d->itemID < g.requests.size();
        SolidBrush bg(sel && item ? Color(255, 92, 24, 26) : item && d->itemID % 2 ? Color(255, 20, 16, 15) : Color(255, 8, 6, 7));
        gr.FillRectangle(&bg, 0, 0, w, h);
        if (item) {
            const dj::Request& r = g.requests[d->itemID];
            FontFamily fam(L"Segoe UI");
            Font song(&fam, 12.5f * k, FontStyleBold, UnitPixel), small(&fam, 11.5f * k, FontStyleRegular, UnitPixel),
                 num(&fam, 10.5f * k, FontStyleBold, UnitPixel);
            StringFormat left, right, centre;
            for (StringFormat* f : {&left, &right, &centre}) {
                f->SetLineAlignment(StringAlignmentCenter);
                f->SetFormatFlags(StringFormatFlagsNoWrap);
                f->SetTrimming(StringTrimmingEllipsisCharacter);
            }
            right.SetAlignment(StringAlignmentFar);
            centre.SetAlignment(StringAlignmentCenter);
            SolidBrush white(Color(255, 250, 246, 238)), gold(Color(255, 255, 204, 70)), dim(Color(255, 150, 136, 124)),
                       green(Color(255, 110, 228, 140)), red(Color(255, 255, 110, 100));
            const float bd = h - 6 * k;
            SolidBrush badge(d->itemID == 0 ? Color(255, 22, 140, 64) : Color(255, 196, 32, 38));
            gr.FillEllipse(&badge, 5 * k, 3 * k, bd, bd);
            gr.DrawString(std::to_wstring(d->itemID + 1).c_str(), -1, &num, RectF(5 * k, 3 * k, bd, bd), &centre, &white);
            const float tw = 40 * k, sw = 76 * k, ww = 120 * k;
            float x = w - 6 * k - tw;
            gr.DrawString(u2w(r.at > 0 ? dj::local_clock(r.at) : "").c_str(), -1, &small, RectF(x, 0, tw, (REAL)h), &right, &dim);
            x -= sw;
            if (r.found > 0) gr.DrawString(L"in VDJ", -1, &small, RectF(x, 0, sw - 6 * k, (REAL)h), &right, &green);
            else if (r.found == 0) gr.DrawString(L"not in VDJ", -1, &small, RectF(x, 0, sw - 6 * k, (REAL)h), &right, &red);
            x -= ww;
            gr.DrawString(u2w(r.who).c_str(), -1, &small, RectF(x, 0, ww - 6 * k, (REAL)h), &right, &gold);
            const float sx = 5 * k + bd + 8 * k;
            gr.DrawString(u2w(r.song).c_str(), -1, &song, RectF(sx, 0, std::max(10.0f, x - sx), (REAL)h), &left, &white);
        }
    }
    BitBlt(d->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// ------------------------------------------------------------------ the guide
const char* const HELP_TEXT =
    "PALTALK DJ BOT - Created by SodaDaPimp\r\n"
    "Posts the song VirtualDJ is playing into your Paltalk room, takes the room's song requests, plays the\r\n"
    "soundboard for VIPs, and finds, loads and mixes the requests in VirtualDJ for you.\r\n"
    "\r\n"
    "START\r\n"
    "  1. Click Install plugin (once), then close VirtualDJ and open it again so it finds the plugin. If the\r\n"
    "     button then says \"Plugin: not running\" (the free VirtualDJ), pick it as a deck's effect in VirtualDJ:\r\n"
    "     LAYOUT > ESSENTIALS, the arrow next to a deck's effect name, the list's top arrow until it says Full,\r\n"
    "     then DJBotNowPlaying. LAYOUT > STARTER again afterwards if you like - it keeps running.\r\n"
    "  2. Open your room in Paltalk, pick it under the banner and click Connect.\r\n"
    "  3. Play music. Each new song goes into the room:  Now playing: Artist - Title [4:16]\r\n"
    "  4. For the soundboard, put your sounds on VirtualDJ's sampler pads: 1 = airhorn, 2 = hype, 3 = rewind.\r\n"
    "\r\n"
    "THE BUTTONS\r\n"
    "  Announce                posts the song the room hears right now (or the song on the card).\r\n"
    "  Bot: RUNNING / PAUSED   paused = nothing is posted by itself and only admins are answered.\r\n"
    "  Auto-Post: ON / OFF     every new song is posted, or not (admins: !dj on / !dj off).\r\n"
    "  Mix Now                 VirtualDJ mixes from the deck playing over to the other deck (it must hold a song).\r\n"
    "  Install plugin          puts the plugin into VirtualDJ. Green \"Plugin: working\" = it is reading the decks.\r\n"
    "  _ (top right)           hides the window in the tray, by the clock. Double-click the DJ icon there to get\r\n"
    "                          it back; right-click it for Announce, Auto-Load, Mix Now, Pause and Exit.\r\n"
    "\r\n"
    "REQUESTS (the Requests page)\r\n"
    "  The room asks with  !request Artist - Title. With VDJ Auto-Search on (Room & VIPs page) each request is\r\n"
    "  looked up in VirtualDJ's search, and the list shows whether the DJ has it (in VDJ / not in VDJ). A song\r\n"
    "  played in the last 45 minutes can't be asked for again, the same song can't wait twice, and each person\r\n"
    "  may have 2 requests waiting (admins: no limits). The queue is kept in djbot_requests.txt - still there\r\n"
    "  after a restart. When a requested song comes on, it leaves the queue and the post says who asked for it.\r\n"
    "  Auto-Load Top Request   looks up the oldest request in VirtualDJ and loads the top song found onto the\r\n"
    "                          deck that isn't playing - never onto the deck on air.\r\n"
    "  Done / Remove           takes the picked request off the queue.   Clear All Queue: click it twice.\r\n"
    "  Double-click a request  puts it into VirtualDJ's search box.\r\n"
    "\r\n"
    "IN THE ROOM - everybody\r\n"
    "  !np  (!song)            the song playing now.        !last              the song before it.\r\n"
    "  !lastsongs              the last 5 songs.            !djhelp            the commands.\r\n"
    "  !request (!req) Artist - Title    ask for a song.    !requests (!queue) the next 4 requests.\r\n"
    "  !myreq                  your requests.               !cancelreq [all]   take yours back.\r\n"
    "IN THE ROOM - VIPs and admins: the soundboard (VirtualDJ's sampler pads)\r\n"
    "  !airhorn (pad 1)   !hype or !djhype (pad 2)   !rewind (pad 3)   !shoutout name (pad 1 and a shoutout line).\r\n"
    "  VIPs: once every 15 seconds between them all; admins any time. !hype from anybody else is left to the room's\r\n"
    "  other bots. A VIP's first line in the room gets the VIP greeting and pad 1.\r\n"
    "IN THE ROOM - admins (SodaDaPimp and the names on the Admins page)\r\n"
    "  !autoload   !mixnow   !skipreq (the top request)   !clearreq (all of them)   !announce (the song now)\r\n"
    "  !dj on / off (posting every new song)    !dj pause / resume (the whole bot)    !dj (how it is now)\r\n"
    "  !dot @name              dots somebody in the room.   !undot @name       takes the dot off again.\r\n"
    "  Every command gets an answer; the same one typed again within 5 seconds isn't answered twice.\r\n"
    "\r\n"
    "ADMINS AND DOTS (the Admins page)\r\n"
    "  The admin list: type a name and press Enter (or Add); click one and Remove to take it off; Clear all\r\n"
    "  (click it twice) empties it. Get admins from Admin Console adds every admin of the room: in Paltalk open\r\n"
    "  the room's Admin Console on its Admins tab first. The list is saved straight away. SodaDaPimp is always\r\n"
    "  an admin.\r\n"
    "  !dot and !undot click Paltalk's own Restrict / Remove Restrictions on the name in the room's user list, so\r\n"
    "  the Paltalk account the bot runs on has to be an admin of the room. A part of a name is enough when only one\r\n"
    "  person fits (!dot @troll for Troll_King). Admins on the list can't be dotted (untick it to allow it), and\r\n"
    "  SodaDaPimp never. The room is told: \"Troll_King was dotted by Boss.\"\r\n"
    "\r\n"
    "HOW IT KNOWS THE SONG\r\n"
    "  With the plugin: VirtualDJ runs the DJ Bot's plugin (DJBotNowPlaying.dll in Plugins64\\AutoStart and\r\n"
    "  \\SoundEffect; the free VirtualDJ runs it only as an effect, which leaves the sound as it is). Twice a\r\n"
    "  second it tells the bot what is on each deck and whether the room hears it (playing, volume up). A song\r\n"
    "  is posted once the room has heard it for 2 seconds. In a mix it is posted as soon as the old song is\r\n"
    "  gone, or after 6 seconds if both keep playing. Songs cued in your headphones, a slip of a second and\r\n"
    "  quick scratches or teases over the song playing are never posted.\r\n"
    "  The plugin does four things for the bot, and nothing else: look a song up in VirtualDJ's search, load the\r\n"
    "  top song found onto a deck that isn't playing, mix over (VirtualDJ's mix_now), and play a sampler pad.\r\n"
    "  A request's words are only ever searched for - they can never become a VirtualDJ command.\r\n"
    "  Without the plugin: VirtualDJ's history (AppData\\Local\\VirtualDJ\\History). VirtualDJ writes a song there\r\n"
    "  only a while after it starts, so posts come late; requests, the soundboard and mixing need the plugin.\r\n"
    "\r\n"
    "THE LINE IT POSTS (Settings: Banner format)\r\n"
    "  {song} (or %TRACK%) = Artist - Title,  {artist},  {title},  {length} = 4:16,  {time} = when it came on.\r\n"
    "  Two songs in a row are posted at least 15 seconds apart (a newer song replaces one that is waiting),\r\n"
    "  and the same song played again within 10 minutes isn't posted twice.\r\n"
    "  Bold: Plain letters, Bold labels (\"Now playing:\", the name an answer is for, \"DJ Bot Loaded:\" in bold,\r\n"
    "  the rest plain) or Everything bold (a very long line gets just its label in bold - Paltalk drops a line\r\n"
    "  bold all the way past about 110 letters). Bold letters (or an emoji in the line) have to be typed into\r\n"
    "  the room's own text box, so Paltalk comes to the front for a moment for each post. Plain letters go in\r\n"
    "  the background and never take the screen.\r\n"
    "\r\n"
    "OTHER BOTS IN THE ROOM\r\n"
    "  The DJ Bot only answers its own commands, so it can sit in the same room as other bots. When another bot\r\n"
    "  already answers !dot and !undot in your room, untick \"Answer !dot @name and !undot @name\" on the Admins\r\n"
    "  page, or the room gets two answers.\r\n"
    "\r\n"
    "FILES (next to the program)\r\n"
    "  djbot_config.json  your settings     djbot_requests.txt  the request queue     logs\\djbot_log.txt  what it did\r\n"
    "  Start it with --watch to try it in a room without it posting anything.\r\n";

// The request list, from g.requests (the picked one stays picked), and the line under it.
void fill_requests() {
    if (!g.reqlist) return;
    const int sel = (int)SendMessageW(g.reqlist, LB_GETCURSEL, 0, 0);
    const int top = (int)SendMessageW(g.reqlist, LB_GETTOPINDEX, 0, 0);
    SendMessageW(g.reqlist, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g.reqlist, LB_RESETCONTENT, 0, 0);
    for (const dj::Request& r : g.requests) SendMessageW(g.reqlist, LB_ADDSTRING, 0, (LPARAM)u2w(r.song + "  -  " + r.who).c_str());
    if (sel >= 0 && sel < (int)g.requests.size()) SendMessageW(g.reqlist, LB_SETCURSEL, sel, 0);
    SendMessageW(g.reqlist, LB_SETTOPINDEX, std::max(0, std::min(top, (int)g.requests.size() - 1)), 0);
    SendMessageW(g.reqlist, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.reqlist, nullptr, TRUE);
    const size_t n = g.requests.size();
    set_text(g.reqhint, n == 0 ? "No requests yet - the room asks with  !request Artist - Title"
                               : std::to_string(n) + (n == 1 ? " request" : " requests") +
                                     " waiting (the green one is next up)  -  double-click one to look for it in VirtualDJ.");
}

// The admin name box: Enter adds the name (the window's dialog keys would otherwise take Enter for themselves).
LRESULT CALLBACK admin_box_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE && lp && reinterpret_cast<const MSG*>(lp)->message == WM_KEYDOWN &&
        reinterpret_cast<const MSG*>(lp)->wParam == VK_RETURN)
        return DLGC_WANTALLKEYS | DefSubclassProc(h, msg, wp, lp);
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { PostMessageW(g.wnd, WM_COMMAND, ID_ADDADMIN, 0); return 0; }
    if (msg == WM_CHAR && (wp == L'\r' || wp == L'\n')) return 0;           // (no beep)
    return DefSubclassProc(h, msg, wp, lp);
}

// ------------------------------------------------------------------ building the window
void on_create() {
    g.font = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g.bold_font = CreateFontW(-S(13), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g.small_font = CreateFontW(-S(11), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g.section_font = CreateFontW(-S(13), 0, 0, 0, FW_BLACK, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    make_background();
    g.page_of.clear();
    g.building = -1;
    g.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, g.wnd,
                            nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g.tip, TTM_SETMAXTIPWIDTH, 0, S(360));

    // the title bar: Window size, minimize (to the tray), close
    g.size = make(L"COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, CLIENT_W - 92 - 142, 5, 134, 200, ID_SIZE, g.small_font);
    SetWindowTheme(g.size, L"DarkMode_CFD", nullptr);
    for (int pct = 100; pct >= 60; pct -= 10) SendMessageW(g.size, CB_ADDSTRING, 0, (LPARAM)(L"Window size " + std::to_wstring(pct) + L"%").c_str());
    SendMessageW(g.size, CB_SETCURSEL, (WPARAM)((100 - g.size_pct) / 10), 0);
    g.min = button("", CLIENT_W - 92, 0, 46, TITLE_H, ID_MIN, B_DARK);
    g.close = button("", CLIENT_W - 46, 0, 46, TITLE_H, ID_CLOSE, B_DARK);
    tip(g.size, "Makes the whole window smaller or bigger.");
    tip(g.min, "Hides the window in the tray, by the clock. Double-click the DJ icon there to bring it back; right-click it "
               "for Announce, Auto-Load, Mix Now, Pause and Exit.");

    // under the banner: what it's doing, and the room
    g.status = label("Starting...", 16, STATUS_Y, 628, 34, g.bold_font, SOFT);
    label("Bot sits in:", 16, SIT_Y + 5, 84, 20, g.bold_font);
    g.rooms = make(L"COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 100, SIT_Y + 1, 300, 300, ID_ROOMS, g.font);
    SetWindowTheme(g.rooms, L"DarkMode_CFD", nullptr);
    g.refresh = button("Refresh", 408, SIT_Y, 92, 30, ID_REFRESH, B_PURPLE);
    g.connect = button("Connect", 508, SIT_Y, 136, 30, ID_CONNECT, B_GREEN);
    tip(g.rooms, "The Paltalk room the songs are posted in. Open it in Paltalk first, then click Refresh.");
    tip(g.connect, "Starts posting VirtualDJ's songs in the room, and answering the room's commands and requests.");

    // NOW PLAYING, and what the bot can do
    label("NOW PLAYING", 18, NOW_Y, 120, 20, g.section_font, GOLD);
    g.source = make(L"STATIC", "", SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS, 140, NOW_Y + 2, 504, 18, 0, g.small_font);
    g.color[g.source] = DIM;
    g.card = make(L"DjCard", "", 0, 16, CARD_Y, 628, CARD_H, 0, g.font);
    g.postnow = button("Announce", 16, ACT_Y, 112, 36, ID_POSTNOW, B_RED);
    g.pause = button("Bot: RUNNING", 132, ACT_Y, 128, 36, ID_PAUSE, B_GREEN);
    g.autobtn = button("Auto-Post: ON", 264, ACT_Y, 132, 36, ID_AUTO, B_GREEN);
    g.mix = button("Mix Now", 400, ACT_Y, 100, 36, ID_MIX, B_PURPLE);
    g.plugin = button("VirtualDJ plugin", 504, ACT_Y, 140, 36, ID_PLUGIN, B_DARK);
    tip(g.postnow, "Announce: posts the song the room hears right now (with the plugin), or the song on the card.");
    tip(g.pause, "Running: the bot posts songs and answers the room. Paused: nothing is posted by itself and only admins are "
                 "answered (admins: !dj pause / !dj resume).");
    tip(g.autobtn, "Auto-Post Track. On: every new song VirtualDJ plays is posted. Off: nothing is posted by itself (!np still works).");
    tip(g.mix, "VirtualDJ mixes from the deck that is playing over to the other deck (it has to hold a song - Auto-Load puts "
               "the top request there).");
    tip(g.plugin, "The DJ Bot's plugin for VirtualDJ: it tells the bot which song the room hears, and finds, loads and mixes "
                  "songs when the bot asks. Install puts it in VirtualDJ's plugin folders; VirtualDJ finds it the next time it starts.");

    // the tabs
    const char* names[PAGES] = {"Requests", "Played", "Settings", "Room & VIPs", "Admins", "How it works"};
    for (int i = 0; i < PAGES; ++i) {                      // (side by side across the window, 6 apart)
        const int x0 = i * (628 + 6) / PAGES, x1 = (i + 1) * (628 + 6) / PAGES;
        g.tabs[i] = button(names[i], 16 + x0, TABS_Y, x1 - x0 - 6, 32, ID_PAGE + i, B_DARK);
    }
    int y = PAGE_Y;

    // REQUESTS
    g.building = 0;
    g.reqlist = make(L"LISTBOX", "", LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL |
                     WS_TABSTOP | WS_BORDER, 16, y, 628, 192, ID_REQLIST, g.font);
    SetWindowTheme(g.reqlist, L"DarkMode_Explorer", nullptr);
    g.reqhint = label("", 18, y + 196, 626, 16, g.small_font, DIM);
    g.autoload = button("Auto-Load Top Request", 16, y + 214, 236, 34, ID_AUTOLOAD, B_GREEN);
    g.reqdone = button("Done / Remove", 260, y + 214, 184, 34, ID_REQDONE, B_GOLD);
    g.reqclear = button("Clear All Queue", 452, y + 214, 192, 34, ID_REQCLEAR, B_RED);
    tip(g.autoload, "Looks up the oldest request in VirtualDJ and loads the top song found onto the deck that isn't playing.");
    tip(g.reqdone, "Takes the request you picked in the list off the queue.");
    tip(g.reqclear, "Empties the whole queue (click it twice).");

    // PLAYED
    g.building = 1;
    g.played = textbox("", 16, y, 628, PAGE_H - 6, ID_PLAYED);

    // SETTINGS
    g.building = 2;
    label("Banner format - the line it posts for each song", 18, y, 400, 20, g.bold_font, RED);
    g.line = edit(16, y + 22, 628, ID_LINE);
    g.example = label("", 18, y + 50, 626, 18, g.small_font, SOFT);
    tip(g.line, "{song} (or %TRACK%) = Artist - Title (or the file's name),  {artist},  {title},  {length} = 4:16,  {time} = when it came on.");
    g.autochk = check("Auto-Post Track (every new song VirtualDJ plays)", 16, y + 72, 316, ID_AUTOCHK);
    g.onconnect = check("Post the song still playing when I Connect", 336, y + 72, 308, ID_ONCONNECT);
    label("Bold:", 18, y + 98, 38, 20);
    g.bold = make(L"COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 58, y + 95, 272, 200, ID_BOLD, g.small_font);
    SetWindowTheme(g.bold, L"DarkMode_CFD", nullptr);
    for (const char* k : {"Plain letters (posts in the background)", "Bold labels - \"Now playing:\" in bold",
                          "Everything the bot posts in bold"})
        SendMessageW(g.bold, CB_ADDSTRING, 0, (LPARAM)u2w(k).c_str());
    g.loaded = check("Post \"DJ Bot Loaded\" / \"Disconnected\"", 336, y + 96, 308, ID_LOADED);
    tip(g.bold, "Bold labels: the label at the front of each post in bold (\"Now playing:\", the name an answer is for, \"DJ Bot "
                "Loaded:\"), the rest in plain letters. Everything: every post bold all the way through (a very long line gets just "
                "its label in bold - Paltalk drops a line that is bold all the way past about 110 letters). Bold letters can only be "
                "typed into the room's own box, so the room window comes to the front for a moment each time. Plain letters post in "
                "the background.");
    label("Wait at least", 18, y + 129, 96, 20);
    g.gap = edit(112, y + 125, 48, ID_GAP, ES_NUMBER);
    label("seconds between two song posts (a newer song replaces one that's waiting).", 168, y + 129, 476, 20);
    label("Don't post the same song again within", 18, y + 157, 260, 20);
    g.repeat = edit(272, y + 153, 48, ID_REPEAT, ES_NUMBER);
    label("minutes  (0 = post it every time).", 328, y + 157, 316, 20);
    label("VirtualDJ's History folder", 18, y + 184, 300, 20, g.bold_font, RED);
    g.folder = edit(16, y + 205, 300, ID_FOLDER);
    g.browse = button("Browse...", 324, y + 203, 100, 30, ID_BROWSE, B_PURPLE);
    g.findit = button("Find it", 432, y + 203, 92, 30, ID_FINDIT, B_DARK);
    g.openhist = button("Open history", 532, y + 203, 112, 30, ID_OPENHIST, B_PURPLE);
    label("Leave it empty and the bot finds it (AppData\\Local\\VirtualDJ\\History, or Documents\\VirtualDJ\\History).",
          18, y + 234, 626, 16, g.small_font, DIM);
    tip(g.findit, "Empties the box: the bot finds VirtualDJ's History folder by itself.");
    tip(g.openhist, "Opens VirtualDJ's History folder, where it writes each song it plays.");

    // ROOM COMMANDS
    g.building = 3;
    g.commands = check("Answer the room's commands (!np, !last, ...)", 16, y, 316, ID_COMMANDS);
    g.requests_chk = check("Take song requests (!request)", 336, y, 308, ID_REQUESTS);
    g.autosearch = check("VDJ Auto-Search: look each request up", 16, y + 24, 316, ID_AUTOSEARCH);
    g.vipgreet = check("VIP Shoutouts: greet a VIP's first line", 336, y + 24, 308, ID_VIPGREET);
    tip(g.autosearch, "Each request is put into VirtualDJ's search box, so the bot can say whether you have the song.");
    tip(g.vipgreet, "The first time a VIP types in the room (since Connect) the bot posts the VIP greeting and plays sampler pad 1.");
    label("Max reqs / person", 18, y + 58, 118, 20);
    g.maxreq = edit(136, y + 54, 40, ID_MAXREQ, ES_NUMBER);
    label("Replay cooldown (min)", 192, y + 58, 148, 20);
    g.replay = edit(340, y + 54, 46, ID_REPLAY, ES_NUMBER);
    label("VIP soundboard gap (s)", 402, y + 58, 156, 20);
    g.soundgap = edit(560, y + 54, 46, ID_SOUNDGAP, ES_NUMBER);
    tip(g.maxreq, "How many requests each person may have waiting at once (0 = no limit). Admins: no limit.");
    tip(g.replay, "A song played this many minutes ago or less can't be asked for again (0 = it can). Admins may.");
    tip(g.soundgap, "Seconds between two soundboard commands from VIPs (all of them together). Admins: any time.");
    label("VIPs - the soundboard (!airhorn !hype !rewind !shoutout) and a greeting", 18, y + 92, 626, 20, g.bold_font, RED);
    g.vips = edit(16, y + 112, 628, ID_VIPS);
    label("VIP greeting  ({user} = their name)", 18, y + 148, 300, 20, g.bold_font, RED);
    g.vipline = edit(16, y + 168, 628, ID_VIPLINE);
    label("VIPs: names with commas between them, then click Save settings. The admins are on the Admins page; every "
          "command is on How it works.", 18, y + 202, 626, 32, g.small_font, DIM);

    // ADMINS: the list (names added by hand, or every admin in Paltalk's Admin Console), and !dot / !undot
    g.building = PAGE_ADMINS;
    label("ADMINS", 18, y, 300, 20, g.section_font, GOLD);
    g.adminlist = make(L"LISTBOX", "", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_BORDER | WS_TABSTOP, 16, y + 22, 308, 150,
                       ID_ADMINLIST, g.font);
    SetWindowTheme(g.adminlist, L"DarkMode_Explorer", nullptr);
    g.adminbox = edit(16, y + 180, 308, ID_ADMINBOX);
    SendMessageW(g.adminbox, EM_SETCUEBANNER, TRUE, (LPARAM)L"A name to add");
    SendMessageW(g.adminbox, EM_SETLIMITTEXT, 40, 0);
    SetWindowSubclass(g.adminbox, admin_box_proc, 1, 0);
    g.addadmin = button("Add", 16, y + 212, 86, 32, ID_ADDADMIN, B_GREEN);
    g.deladmin = button("Remove", 108, y + 212, 98, 32, ID_DELADMIN, B_RED);
    g.clearadmins = button("Clear all", 212, y + 212, 112, 32, ID_CLEARADMINS, B_DARK);
    g.admins_armed_until = 0;
    tip(g.clearadmins, "Empties the whole admin list (click it twice). SodaDaPimp stays an admin.");
    tip(g.adminlist, "Admins can use !dot / !undot and the admin commands (!autoload, !mixnow, !skipreq, !clearreq, !announce, "
                     "!dj on/off/pause/resume). SodaDaPimp always can.");
    tip(g.adminbox, "Type a Paltalk name and press Enter (or click Add).");
    tip(g.deladmin, "Takes the name you clicked in the list off it.");
    label("!DOT AND !UNDOT", 338, y, 306, 20, g.section_font, GOLD);
    g.dotcmds = check("Answer !dot @name and !undot @name", 336, y + 22, 308, ID_DOTCMDS);
    g.protect = check("Admins on the list can't be dotted", 336, y + 46, 308, ID_PROTECT);
    label("Admins only. The bot's Paltalk account has to be an admin in the room: it clicks Restrict / Remove "
          "Restrictions on the name in Paltalk's user list, like you would.", 338, y + 72, 306, 48, g.small_font, SOFT);
    tip(g.dotcmds, "Off: the DJ Bot leaves !dot and !undot to the room's other bots and says nothing - switch it off if "
                   "another bot already dots in this room, or the room gets two answers.");
    tip(g.protect, "On: !dot won't dot anybody on the admin list (or SodaDaPimp, never). !undot always works.");
    g.console = button("Get admins from Admin Console", 336, y + 128, 308, 36, ID_CONSOLE, B_PURPLE);
    tip(g.console, "In Paltalk open the room's Admin Console on its Admins tab first. Every admin it lists is added to the list "
                   "(nobody is taken off) and saved.");
    label("In Paltalk open the room's Admin Console (its Admins tab) first - every admin there is added and saved.", 338,
          y + 170, 306, 32, g.small_font, DIM);
    label("Add, Remove, Clear all and Get save the list at once.", 338, y + 214, 306, 16, g.small_font, DIM);

    // HOW IT WORKS
    g.building = PAGE_HELP;
    g.help = textbox(HELP_TEXT, 16, y, 628, PAGE_H - 6, ID_HELPTEXT);
    g.building = -1;

    // the buttons under the page, and the log
    y = BUTTONS_Y;
    g.save = button("Save settings", 16, y, 310, 36, ID_SAVE, B_GREEN);
    g.openlog = button("Open log", 334, y, 310, 36, ID_OPENLOG, B_DARK);
    label("ACTIVITY LOG", 16, LOG_Y, 300, 20, g.section_font, GOLD);
    g.log = make(L"EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER, 16, LOG_Y + 22, 628,
                 CLIENT_H - LOG_Y - 34, ID_LOG, g.small_font);
    SetWindowTheme(g.log, L"DarkMode_Explorer", nullptr);
    SendMessageW(g.log, EM_SETLIMITTEXT, 0, 0);
    fill_fields(g.saved.cfg);
    apply_auto_look();
    apply_pause_look();
    apply_plugin_look();                // (a new Window size makes the buttons again: they keep what they showed)
    fill_requests();
    update_example();
    show_page(g.page);
}
void apply_connected_look() {
    SetWindowTextW(g.connect, g.connected ? L"Disconnect" : L"Connect");
    g.button_color[g.connect] = g.connected ? B_RED : B_GREEN;
    InvalidateRect(g.connect, nullptr, TRUE);
    EnableWindow(g.rooms, !g.connected);
    EnableWindow(g.refresh, !g.connected);
    EnableWindow(g.postnow, g.connected && g.have_song);
}

void apply_plugin_look() {
    std::string t = "VirtualDJ plugin";
    COLORREF c = B_DARK;
    switch (g.plugin_state) {
        case PLUGIN_MISSING: t = "Install plugin"; c = B_GOLD; break;
        case PLUGIN_OLD: t = "Update plugin"; c = B_GOLD; break;
        case PLUGIN_INSTALLED: t = g.vdj_running ? "Restart VirtualDJ" : "Plugin installed"; c = B_PURPLE; break;
        case PLUGIN_NOT_RUNNING: t = "Plugin: not running"; c = B_GOLD; break;
        case PLUGIN_WORKING: t = "Plugin: working"; c = B_GREEN; break;
        default: break;
    }
    if (text_of(g.plugin) != t || g.button_color[g.plugin] != c) {
        set_text(g.plugin, t);
        g.button_color[g.plugin] = c;
        InvalidateRect(g.plugin, nullptr, FALSE);
    }
}

void plugin_clicked() {
    switch (g.plugin_state) {
        case PLUGIN_WORKING:
            note("The plugin is reading VirtualDJ's decks: each song is posted about 2 seconds after the room hears it "
                 "(in a mix: when the old song is gone, or after 6 seconds).", GOOD);
            return;
        case PLUGIN_NOT_RUNNING:
            note("The free VirtualDJ runs the plugin only as an effect. In VirtualDJ: LAYOUT > ESSENTIALS, a deck's effect arrow, "
                 "Full list, DJBotNowPlaying (see How it works).");
            return;
        case PLUGIN_INSTALLED:
            if (g.vdj_running) note("The plugin is installed. Close VirtualDJ and open it again (between songs) - VirtualDJ loads it when it starts.");
            else note("The plugin is installed - it starts with VirtualDJ.", GOOD);
            return;
        case PLUGIN_MISSING:
        case PLUGIN_OLD: {
            const bool update = g.plugin_state == PLUGIN_OLD;
            std::string why;
            if (!install_plugin(u2w(g.vdj_home), why)) { note("Couldn't install the plugin: " + why); return; }
            g.plugin_state = PLUGIN_INSTALLED;
            apply_plugin_look();
            note(std::string(update ? "Plugin updated." : "Plugin installed.") +
                 (g.vdj_running ? " Close VirtualDJ and open it again (between songs) - from then on the bot sees the decks."
                                : " It starts with VirtualDJ."), GOOD);
            return;
        }
        default:
            note("VirtualDJ's folder wasn't found. Open VirtualDJ once, or pick its History folder on the Settings page.");
            return;
    }
}

std::string played_list(const std::vector<dj::Track>& recent) {
    if (recent.empty()) return "Nothing has played in VirtualDJ yet. Each song VirtualDJ plays shows up here (newest at the top).";
    std::string out;
    for (const dj::Track& t : recent) {
        out += (t.clock.empty() ? std::string("     ") : t.clock) + "    " + t.song();
        if (t.length > 0) out += "   [" + dj::length_text(t.length) + "]";
        if (t.deck > 0) out += "   deck " + std::to_string(t.deck);
        out += "\r\n";
    }
    return out;
}

void on_timer() {
    std::vector<std::string> rooms, lines;
    std::vector<dj::Track> recent;
    bool rooms_new = false, connected, connected_new, recent_new = false, cfg_new = false, have_song;
    std::string status, room_name, source, song_note, folder, vdj_home;
    int plugin_state;
    bool vdj_running;
    COLORREF color, note_color;
    bool source_ok;
    dj::Track now;
    dj::Config chat_cfg;
    std::vector<dj::Request> requests;
    bool requests_new = false, paused, can_order;
    std::string previous;
    std::vector<std::string> console_admins;
    std::string console_from;
    bool console_new = false;
    {
        std::lock_guard<std::mutex> l(g.shared.m);
        if (g.shared.requests_new) { requests = g.shared.requests; requests_new = true; g.shared.requests_new = false; }
        paused = g.shared.paused;
        can_order = g.shared.can_order;
        previous = g.shared.previous;
        if (g.shared.rooms_new) { rooms = g.shared.rooms; rooms_new = true; g.shared.rooms_new = false; }
        status = g.shared.status;
        color = g.shared.status_color;
        connected = g.shared.connected;
        connected_new = g.shared.connected_new;
        g.shared.connected_new = false;
        room_name = g.shared.room_name;
        have_song = g.shared.have_song;
        now = g.shared.now;
        song_note = g.shared.song_note;
        note_color = g.shared.note_color;
        source = g.shared.source;
        source_ok = g.shared.source_ok;
        folder = g.shared.folder;
        plugin_state = g.shared.plugin_state;
        vdj_home = g.shared.vdj_home;
        vdj_running = g.shared.vdj_running;
        if (g.shared.recent_new) { recent = g.shared.recent; recent_new = true; g.shared.recent_new = false; }
        lines.assign(g.shared.log.begin(), g.shared.log.end());
        g.shared.log.clear();
        if (g.shared.chat_cfg_new) { chat_cfg = g.shared.chat_cfg; cfg_new = true; g.shared.chat_cfg_new = false; }
        if (g.shared.console_new) {
            console_admins = g.shared.console_admins;
            console_from = g.shared.console_from;
            console_new = true;
            g.shared.console_new = false;
        }
    }
    add_log(lines);
    if (console_new) took_console_admins(console_admins, console_from);
    if (connected_new) g.notice_until = 0;   // "Connecting to ..." gives way to "Connected to ..." at once
    if (rooms_new) {
        g.room_names = rooms;
        std::string keep = text_of(g.rooms);
        if (keep.empty()) keep = g.saved.last_room;
        SendMessageW(g.rooms, CB_RESETCONTENT, 0, 0);
        int pick = rooms.empty() ? -1 : 0;
        for (size_t i = 0; i < rooms.size(); ++i) {
            SendMessageW(g.rooms, CB_ADDSTRING, 0, (LPARAM)u2w(rooms[i]).c_str());
            if (rooms[i] == keep) pick = (int)i;
        }
        SendMessageW(g.rooms, CB_SETCURSEL, pick, 0);
    }
    if (GetTickCount64() >= g.notice_until) {
        set_text(g.status, status);
        set_color(g.status, color);
    }
    set_text(g.source, source);
    set_color(g.source, source_ok ? DIM : WARN);
    g.hist_folder = folder;
    const bool song_changed = have_song != g.have_song || now.key() != g.now.key() || song_note != g.song_note ||
                              note_color != g.note_color || previous != g.previous;
    const bool new_song = have_song != g.have_song || now.key() != g.now.key();
    g.have_song = have_song;
    g.now = now;
    g.song_note = song_note;
    g.note_color = note_color;
    g.previous = previous;
    if (song_changed) { InvalidateRect(g.card, nullptr, FALSE); update_example(); }
    if (new_song && g.tray_on) {                     // (the tray icon's tip says what's playing)
        const std::wstring tipw = u2w(have_song ? "PALTALK DJ BOT\nNow: " + now.song() : std::string("PALTALK DJ BOT"));
        wcsncpy_s(g.tray.szTip, tipw.c_str(), _TRUNCATE);
        g.tray.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &g.tray);
    }
    if (requests_new) { g.requests = requests; fill_requests(); }
    if (paused != g.paused) { g.paused = paused; apply_pause_look(); }
    g.can_order = can_order;
    if (recent_new) {
        const std::string t = played_list(recent);
        if (t != g.played_text) { g.played_text = t; set_text(g.played, t); }
    }
    if (connected_new || connected != g.connected) { g.connected = connected; g.room_name = room_name; }
    apply_connected_look();
    g.vdj_home = vdj_home;
    if (plugin_state != g.plugin_seen || vdj_running != g.vdj_running) {
        g.plugin_seen = plugin_state;
        g.plugin_state = plugin_state;
        g.vdj_running = vdj_running;
        apply_plugin_look();
    }
    if (cfg_new) {                      // an admin changed something from the room: shown and saved
        g.saved.cfg = chat_cfg;
        save_saved(g.saved);
        fill_fields(chat_cfg);
        apply_auto_look();
    }
    update_save_look();
}

// ------------------------------------------------------------------ the tray (the DJ icon by the clock)
void tray_add() {
    g.tray = NOTIFYICONDATAW{};
    g.tray.cbSize = sizeof g.tray;
    g.tray.hWnd = g.wnd;
    g.tray.uID = 1;
    g.tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g.tray.uCallbackMessage = WM_APP_TRAY;
    g.tray.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    wcsncpy_s(g.tray.szTip, L"PALTALK DJ BOT", _TRUNCATE);
    g.tray_on = Shell_NotifyIconW(NIM_ADD, &g.tray) != FALSE;
}

void tray_remove() {
    if (g.tray_on) Shell_NotifyIconW(NIM_DELETE, &g.tray);
    g.tray_on = false;
    if (g.tray.hIcon) { DestroyIcon(g.tray.hIcon); g.tray.hIcon = nullptr; }
}

void to_tray() {
    if (!g.tray_on) tray_add();
    if (!g.tray_on) { ShowWindow(g.wnd, SW_MINIMIZE); return; }       // (no tray: the taskbar, as usual)
    ShowWindow(g.wnd, SW_HIDE);
}

void from_tray() {
    ShowWindow(g.wnd, SW_SHOW);
    ShowWindow(g.wnd, SW_RESTORE);
    SetForegroundWindow(g.wnd);
}

void tray_menu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_TRAY_RESTORE, L"Restore Dashboard");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g.connected ? 0u : (UINT)MF_GRAYED), ID_TRAY_ANNOUNCE, L"Announce Now Playing");
    AppendMenuW(m, MF_STRING | (g.requests.empty() ? (UINT)MF_GRAYED : 0u), ID_TRAY_AUTOLOAD, L"Auto-Load Top Request");
    AppendMenuW(m, MF_STRING, ID_TRAY_MIX, L"Mix Now");
    AppendMenuW(m, MF_STRING, ID_TRAY_PAUSE, g.paused ? L"Resume Bot" : L"Pause Bot");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_TRAY_EXIT, L"Exit");
    SetMenuDefaultItem(m, ID_TRAY_RESTORE, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g.wnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g.wnd, nullptr);
    PostMessageW(g.wnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

void reset_clear_button() {
    g.clear_armed_until = 0;
    KillTimer(g.wnd, 3);
    set_text(g.reqclear, "Clear All Queue");
    g.button_color[g.reqclear] = B_RED;
    InvalidateRect(g.reqclear, nullptr, FALSE);
}

void resize_window(int pct) {
    pct = std::max(60, std::min(100, pct));
    if (pct == g.size_pct) return;
    dj::Config keep;
    std::string why;
    HWND bad = 0;
    const bool ok = read_fields(keep, why, bad);
    const std::string shown = g.shown_fields, room = text_of(g.rooms), log = text_of(g.log);
    while (HWND c = GetWindow(g.wnd, GW_CHILD)) DestroyWindow(c);
    if (g.tip) { DestroyWindow(g.tip); g.tip = 0; }
    for (HFONT* f : {&g.font, &g.bold_font, &g.small_font, &g.section_font}) { DeleteObject(*f); *f = 0; }
    g.color.clear();
    g.button_color.clear();
    g.page_of.clear();
    for (auto& t : g.tabs) t = 0;
    g.notice_until = 0;
    g.size_pct = pct;
    on_create();
    if (ok) fill_fields(keep);
    g.shown_fields = shown;
    set_text(g.played, g.played_text.empty() ? played_list({}) : g.played_text);
    for (size_t i = 0; i < g.room_names.size(); ++i) {
        SendMessageW(g.rooms, CB_ADDSTRING, 0, (LPARAM)u2w(g.room_names[i]).c_str());
        if (g.room_names[i] == room) SendMessageW(g.rooms, CB_SETCURSEL, i, 0);
    }
    SetWindowTextW(g.log, u2w(log).c_str());
    SendMessageW(g.log, EM_SETSEL, GetWindowTextLengthW(g.log), GetWindowTextLengthW(g.log));
    SendMessageW(g.log, EM_SCROLLCARET, 0, 0);
    apply_connected_look();
    RECT r{0, 0, S(CLIENT_W), S(CLIENT_H)};
    AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(g.wnd, GWL_STYLE), FALSE, 0, (UINT)g.dpi);
    SetWindowPos(g.wnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    InvalidateRect(g.wnd, nullptr, TRUE);
    g.saved.window_size = pct;
    save_saved(g.saved);
    update_save_look();
}

void open_path(const std::string& path, bool folder) {
    if (path.empty() || (folder ? !is_dir(u2w(path)) : !file_exists(path))) {
        note(folder ? "VirtualDJ's History folder isn't there yet - VirtualDJ makes it when it plays its first song."
                    : "There's nothing in " + path + " yet.");
        return;
    }
    ShellExecuteW(g.wnd, L"open", u2w(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void pick_folder() {
    BROWSEINFOW bi{};
    bi.hwndOwner = g.wnd;
    bi.lpszTitle = L"Pick VirtualDJ's History folder (or the VirtualDJ folder it is in)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
    if (!id) return;
    wchar_t path[MAX_PATH] = {0};
    const bool ok = SHGetPathFromIDListW(id, path);
    CoTaskMemFree(id);
    if (!ok) return;
    set_text(g.folder, w2u(path));
    update_save_look();
    note("Folder picked - click Save settings to use it.", GOOD);
}

// The admin list: a name added or taken off is saved straight away (with the other settings in the window).
void add_admin() {
    std::string n = trim(text_of(g.adminbox));
    while (!n.empty() && n[0] == '@') n = trim(n.substr(1));
    if (n.empty()) { note("Type a Paltalk name in the box first, then click Add."); SetFocus(g.adminbox); return; }
    for (const std::string& x : list_items(g.adminlist))
        if (norm(x) == norm(n)) { note(x + " is already on the admin list.", SOFT); return; }
    SendMessageW(g.adminlist, LB_ADDSTRING, 0, (LPARAM)u2w(n).c_str());
    if (!save_settings(true)) { SendMessageW(g.adminlist, LB_DELETESTRING, SendMessageW(g.adminlist, LB_GETCOUNT, 0, 0) - 1, 0); return; }
    SetWindowTextW(g.adminbox, L"");
    note(n + " is an admin now (saved).", GOOD);
}
void remove_admin() {
    const int i = (int)SendMessageW(g.adminlist, LB_GETCURSEL, 0, 0);
    const std::vector<std::string> all = list_items(g.adminlist);
    if (i < 0 || i >= (int)all.size()) { note(all.empty() ? "The admin list is empty." : "Click a name in the admin list first, then Remove."); return; }
    SendMessageW(g.adminlist, LB_DELETESTRING, i, 0);
    if (!save_settings(true)) { SendMessageW(g.adminlist, LB_INSERTSTRING, i, (LPARAM)u2w(all[(size_t)i]).c_str()); return; }
    note(all[(size_t)i] + " is off the admin list (saved).", GOOD);
}
void reset_clear_admins_button() {
    g.admins_armed_until = 0;
    KillTimer(g.wnd, 4);
    set_text(g.clearadmins, "Clear all");
    g.button_color[g.clearadmins] = B_DARK;
    InvalidateRect(g.clearadmins, nullptr, FALSE);
}
// Clear all: the first click asks for a second one (within 4 seconds); the second empties the list and saves it.
void clear_admins() {
    const std::vector<std::string> all = list_items(g.adminlist);
    if (all.empty()) { reset_clear_admins_button(); note("The admin list is already empty.", SOFT); return; }
    if (GetTickCount64() < g.admins_armed_until) {
        reset_clear_admins_button();
        fill_list(g.adminlist, {});
        if (!save_settings(true)) { fill_list(g.adminlist, all); return; }
        note("The admin list is empty now (" + std::to_string(all.size()) + (all.size() == 1 ? " name" : " names") +
             " taken off, saved). SodaDaPimp is still an admin.", GOOD);
        return;
    }
    g.admins_armed_until = GetTickCount64() + 4000;
    set_text(g.clearadmins, "Click again");
    g.button_color[g.clearadmins] = B_GOLD;
    InvalidateRect(g.clearadmins, nullptr, FALSE);
    SetTimer(g.wnd, 4, 4000, nullptr);
    note("Click Clear all again to take all " + std::to_string(all.size()) + (all.size() == 1 ? " name" : " names") +
         " off the admin list.", SOFT);
}

// What Get admins from Admin Console found: the new names go onto the list, which is saved.
void took_console_admins(const std::vector<std::string>& found, const std::string& from) {
    if (from.empty()) { note("No Admin Console is open - in Paltalk open the room's Admin Console on its Admins tab, then click the button again."); return; }
    if (found.empty()) { note("The Admin Console for " + from + " shows no admins - click its Admins tab, then the button again."); return; }
    std::vector<std::string> now = list_items(g.adminlist), added;
    for (const std::string& a : found) {
        bool have = false;
        for (const std::string& n : now) have = have || norm(n) == norm(a);
        if (!have) { now.push_back(a); added.push_back(a); }
    }
    if (added.empty()) { note("All " + std::to_string(found.size()) + " of " + from + "'s admins are on the list already.", GOOD); return; }
    const std::vector<std::string> before = list_items(g.adminlist);
    fill_list(g.adminlist, now);
    if (!save_settings(true)) { fill_list(g.adminlist, before); return; }
    show_page(PAGE_ADMINS);
    note("Added " + std::to_string(added.size()) + " of " + from + "'s admins (saved): " + join(added, ", ") + ".", GOOD);
}

void on_command(int id, int code) {
    if (id >= ID_PAGE && id < ID_PAGE + PAGES) { show_page(id - ID_PAGE); return; }
    switch (id) {
        case ID_SIZE:
            // Never straight away: building the window again destroys this list while it is still busy with the click that
            // picked the size (that crashed in COMCTL32). So it is posted, and done once the list has finished; while the list
            // is still open (arrow keys) it waits for it to close.
            if (code == CBN_SELCHANGE || code == CBN_CLOSEUP) PostMessageW(g.wnd, WM_APP_RESIZE, 0, 0);
            return;
        case ID_MIN: to_tray(); return;
        case ID_CLOSE: case ID_TRAY_EXIT: PostMessageW(g.wnd, WM_CLOSE, 0, 0); return;
        case ID_TRAY_RESTORE: from_tray(); return;
        case ID_TRAY_ANNOUNCE: on_command(ID_POSTNOW, BN_CLICKED); return;
        case ID_TRAY_AUTOLOAD: on_command(ID_AUTOLOAD, BN_CLICKED); return;
        case ID_TRAY_MIX: on_command(ID_MIX, BN_CLICKED); return;
        case ID_TRAY_PAUSE: on_command(ID_PAUSE, BN_CLICKED); return;
        case ID_PAUSE:
            g.paused = !g.paused;
            apply_pause_look();
            g.worker->send(Job{Job::Pause, g.paused ? "1" : "0", {}});
            note(g.paused ? "Bot: PAUSED - nothing is posted by itself and only admins are answered."
                          : "Bot: RUNNING - posting songs and answering the room.", g.paused ? WARN : GOOD);
            return;
        case ID_MIX:
            g.worker->send(Job{Job::Mix, "", {}});
            note(g.can_order ? "Mix Now: asking VirtualDJ to mix over to the other deck..." : "Mix Now: VirtualDJ can't take orders right now - see the log.",
                 g.can_order ? SOFT : WARN);
            return;
        case ID_AUTOLOAD:
            if (g.requests.empty()) { note("The request queue is empty - nothing to load.", SOFT); return; }
            g.worker->send(Job{Job::AutoLoad, "", {}});
            note("Auto-Load: looking for " + g.requests.front().song + " in VirtualDJ...", SOFT);
            return;
        case ID_REQDONE: {
            const int sel = (int)SendMessageW(g.reqlist, LB_GETCURSEL, 0, 0);
            if (sel < 0 || sel >= (int)g.requests.size()) { note(g.requests.empty() ? "The request queue is empty." : "Pick a request in the list first."); return; }
            g.worker->send(Job{Job::RemoveReq, std::to_string(sel), {}});
            return;
        }
        case ID_REQCLEAR:
            if (g.requests.empty()) { note("The request queue is already empty.", SOFT); return; }
            if (GetTickCount64() < g.clear_armed_until) {
                reset_clear_button();
                g.worker->send(Job{Job::ClearReqs, "", {}});
                return;
            }
            g.clear_armed_until = GetTickCount64() + 4000;
            set_text(g.reqclear, "Click again to clear");
            g.button_color[g.reqclear] = B_GOLD;
            InvalidateRect(g.reqclear, nullptr, FALSE);
            SetTimer(g.wnd, 3, 4000, nullptr);
            return;
        case ID_REQLIST:
            if (code == LBN_DBLCLK) {
                const int sel = (int)SendMessageW(g.reqlist, LB_GETCURSEL, 0, 0);
                if (sel < 0 || sel >= (int)g.requests.size()) return;
                g.worker->send(Job{Job::SearchReq, g.requests[sel].song, {}});
                note("Looking for " + g.requests[sel].song + " in VirtualDJ's search box...", SOFT);
            }
            return;
        case ID_REFRESH: g.worker->send(Job{Job::Refresh, "", {}}); note("Looking for open Paltalk rooms...", SOFT); return;
        case ID_CONNECT: {
            if (g.connected) { g.worker->send(Job{Job::Disconnect, "", {}}); return; }
            const std::string room = text_of(g.rooms);
            if (room.empty()) { note("Open your room in Paltalk, click Refresh, and pick it first."); return; }
            if (!save_settings(true)) return;
            g.saved.last_room = room;
            save_saved(g.saved);
            g.worker->send(Job{Job::Connect, room, {}});
            note("Connecting to " + room + "...", SOFT);
            return;
        }
        case ID_POSTNOW:
            if (!g.connected) { note("Connect to your room first."); return; }
            g.worker->send(Job{Job::PostNow, "", {}});
            return;
        case ID_AUTO:
            set_check(g.autochk, !g.saved.cfg.auto_post);
            if (save_settings(true)) note(g.saved.cfg.auto_post ? "Auto-Post: ON - every new song VirtualDJ plays goes into the room."
                                                                 : "Auto-Post: OFF - nothing is posted by itself (!np still works).", GOOD);
            else set_check(g.autochk, g.saved.cfg.auto_post);
            return;
        case ID_OPENHIST: open_path(g.hist_folder, true); return;
        case ID_PLUGIN: plugin_clicked(); return;
        case ID_BROWSE: pick_folder(); return;
        case ID_FINDIT: set_text(g.folder, ""); update_save_look(); note("The bot will find VirtualDJ's History folder - click Save settings.", GOOD); return;
        case ID_SAVE: if (save_settings()) note("Settings saved.", GOOD); return;
        case ID_OPENLOG: open_path(log_path(), false); return;
        case ID_ADDADMIN: add_admin(); return;
        case ID_DELADMIN: remove_admin(); return;
        case ID_CLEARADMINS: clear_admins(); return;
        case ID_CONSOLE:
            g.worker->send(Job{Job::ReadAdmins, "", {}});
            note("Reading Paltalk's Admin Console...", SOFT);
            return;
        case ID_LINE: if (code == EN_CHANGE) update_example(); break;
    }
    if (code == BN_CLICKED || code == EN_CHANGE || code == CBN_SELCHANGE) update_save_look();
}

LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            g.wnd = h;
            g.taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
            on_create();
            set_text(g.played, played_list({}));
            g.worker = std::make_unique<Worker>(g.shared, h, g.saved.cfg);
            SetTimer(h, ID_TIMER, 400, nullptr);
            tray_add();
            return 0;
        case WM_TIMER:
            if (wp == ID_TIMER) on_timer();
            else if (wp == 2) { KillTimer(h, 2); g.saved_flash = false; update_save_look(); }
            else if (wp == 3) reset_clear_button();
            else if (wp == 4) reset_clear_admins_button();
            return 0;
        case WM_COMMAND: on_command(LOWORD(wp), HIWORD(wp)); return 0;
        case WM_MEASUREITEM: {
            auto* mi = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            if (mi->CtlID == ID_REQLIST) { mi->itemHeight = (UINT)S(REQ_ROW_H); return TRUE; }
            break;
        }
        case WM_DRAWITEM: {
            const auto* di = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
            if (di->CtlType == ODT_LISTBOX) draw_request(di);
            else draw_button(di);
            return TRUE;
        }
        case WM_APP_RESIZE:
            if (g.size && !SendMessageW(g.size, CB_GETDROPPEDSTATE, 0, 0)) {
                const int i = (int)SendMessageW(g.size, CB_GETCURSEL, 0, 0);
                if (i >= 0) resize_window(100 - 10 * i);
            }
            return 0;
        case WM_APP_TRAY:
            switch (LOWORD(lp)) {
                case WM_LBUTTONDBLCLK: from_tray(); break;
                case WM_RBUTTONUP: case WM_CONTEXTMENU: tray_menu(); break;
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            paint_sky_on(dc, ps.rcPaint);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            HWND c = (HWND)lp;
            if (c == g.log || c == g.help || c == g.played) {
                SetTextColor(dc, TEXT);
                SetBkColor(dc, BOX);
                return (LRESULT)g.box;
            }
            SetTextColor(dc, g.color.count(c) ? g.color[c] : TEXT);
            return on_sky(dc, c);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, TEXT);
            SetBkColor(dc, BOX);
            return (LRESULT)g.box;
        }
        case WM_CTLCOLORBTN: return on_sky((HDC)wp, (HWND)lp);
        case WM_CLOSE:
            if (!g.closing) {
                g.closing = true;
                set_text(g.status, "Closing...");
                if (g.worker) g.worker->send(Job{Job::Quit, "", {}});
                else DestroyWindow(h);
            }
            return 0;
        case WM_APP_CLOSED:
            if (g.worker) g.worker->join();
            DestroyWindow(h);
            return 0;
        case WM_NCHITTEST: {
            const LRESULT hit = DefWindowProcW(h, msg, wp, lp);
            POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
            ScreenToClient(h, &pt);
            if (hit == HTCLIENT && pt.y < S(TITLE_H + BANNER_H)) return HTCAPTION;
            return hit;
        }
        case WM_DESTROY: tray_remove(); PostQuitMessage(0); return 0;
    }
    if (msg == g.taskbar_created && g.taskbar_created) { g.tray_on = false; tray_add(); return 0; }    // (Explorer restarted)
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE one = CreateMutexW(nullptr, TRUE, (L"PaltalkDJBot_SodaDaPimp_one_copy_" + std::to_wstring(std::hash<std::string>()(lower_ascii(app_dir())))).c_str());
    if (one && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(L"PaltalkDJBotMain", nullptr)) { ShowWindow(other, SW_SHOW); ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
        return 0;
    }
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    Gdiplus::GdiplusStartupInput gdi_in;
    ULONG_PTR gdi = 0;
    Gdiplus::GdiplusStartup(&gdi, &gdi_in, nullptr);
    {
        int n = 0;
        LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &n);
        for (int i = 1; args && i < n; ++i) if (std::wstring(args[i]) == L"--watch") g_watch_only = true;
        if (args) LocalFree(args);
    }
    const bool first_run = !file_exists(dj_config_path());
    g.saved = load_saved();
    if (first_run) save_saved(g.saved);
    ensure_dir(logs_dir());
    g.box = CreateSolidBrush(BOX);
    g.dpi = (int)GetDpiForSystem();
    g.size_pct = std::max(60, std::min(100, g.saved.window_size / 10 * 10));

    WNDCLASSEXW cc{};
    cc.cbSize = sizeof cc;
    cc.lpfnWndProc = card_proc;
    cc.hInstance = inst;
    cc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cc.lpszClassName = L"DjCard";
    RegisterClassExW(&cc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PaltalkDJBotMain";
    RegisterClassExW(&wc);

    const DWORD style = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT r{0, 0, S(CLIENT_W), S(CLIENT_H)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, (UINT)g.dpi);
    const int W = r.right - r.left, H = r.bottom - r.top;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int x = work.left + std::max(0, (int)(work.right - work.left - W) / 2), y = work.top + std::max(0, (int)(work.bottom - work.top - H) / 2);
    HWND h = CreateWindowExW(0, wc.lpszClassName, g_watch_only ? L"PALTALK DJ BOT Created by SodaDaPimp (watch only)" : APP_TITLE, style,
                             x, y, W, H, nullptr, nullptr, inst, nullptr);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(h, 20, &dark, sizeof dark);
    const int round = 2;
    DwmSetWindowAttribute(h, 33, &round, sizeof round);
    ShowWindow(h, show);
    UpdateWindow(h);
    if (first_run) PostMessageW(h, WM_COMMAND, ID_PAGE + PAGE_HELP, 0);      // the first time: How it works
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(h, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    Gdiplus::GdiplusShutdown(gdi);
    return 0;
}
