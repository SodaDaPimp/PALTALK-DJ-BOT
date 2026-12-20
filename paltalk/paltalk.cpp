#include "paltalk.h"
#include "chatview.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <exception>

#include "parse.h"
#include "png.h"

namespace pal {

const char* const CLS_TALKER = "ui::rooms::TalkerWidget";
const char* const CLS_MEMBER_ROW = "ui::rooms::member_list::MemberItemWidget";
const char* const CLS_MEMBER_LIST = "ui::rooms::member_list::RoomMemberListWidget";
const char* const CLS_QUEUE_TITLE = "ui::rooms::member_list::MicQueueTitleItemWidget";
const char* const CLS_USERNAME = "ui::widgets::UsernameWidget";
const char* const CLS_SEARCH = "ui::rooms::member_list::SearchWidget";

namespace {

// 'text' in quotes, for the log.
std::string quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'' || c == '\\') { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    return out + "'";
}

// first n characters (not bytes) of UTF-8 text
std::string clip(const std::string& s, size_t n) {
    std::u32string u = to_u32(s);
    if (u.size() <= n) return s;
    return to_utf8(u.substr(0, n));
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) { s.replace(pos, from.size(), to); pos += to.size(); }
    return s;
}

std::string rect_text(const Rect& r) {
    return "(" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," +
           std::to_string(r.bottom) + ")";
}

bool visible_el(const ElementPtr& e) {
    try { return !e->offscreen() && !e->rect().empty(); } catch (...) { return false; }
}

std::string el_name(const ElementPtr& e) { try { return e->name(); } catch (...) { return ""; } }
std::string el_class(const ElementPtr& e) { try { return e->class_name(); } catch (...) { return ""; } }
std::string el_type(const ElementPtr& e) { try { return e->control_type(); } catch (...) { return ""; } }

bool contains(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

template <class V>
bool in_vec(const std::vector<V>& v, const V& x) { return std::find(v.begin(), v.end(), x) != v.end(); }

std::string stamp() { return now_stamp("%Y-%m-%d %H:%M:%S"); }

struct WinInfo { Hwnd h = 0; std::string cls, title; unsigned pid = 0; bool visible = false; };

}  // namespace

// ------------------------------------------------------------------ small pure helpers
std::string menu_label(const std::string& text) {
    std::string t = text;
    size_t tab = t.find('\t');
    if (tab != std::string::npos) t = t.substr(0, tab);
    t = replace_all(t, "&", "");
    while (!t.empty() && t.back() == '.') t.pop_back();
    t = replace_all(t, "\xE2\x80\xA6", "");          // the "..." character
    return casefold(collapse_ws(t));
}

static bool word_char(unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; }

bool same_nickname(const std::string& label, const std::string& target) {
    const std::string a = casefold(collapse_ws(label)), b = casefold(collapse_ws(target));
    return !b.empty() && a == b;
}

bool has_whole_nickname(const std::string& label, const std::string& target) {
    const std::string hay = casefold(collapse_ws(label)), needle = casefold(collapse_ws(target));
    if (needle.empty()) return false;
    size_t at = hay.find(needle);
    while (at != std::string::npos) {
        const bool before_ok = at == 0 || !word_char((unsigned char)hay[at - 1]);
        const size_t end = at + needle.size();
        const bool after_ok = end >= hay.size() || !word_char((unsigned char)hay[end]);
        if (before_ok && after_ok) return true;
        at = hay.find(needle, at + 1);
    }
    return false;
}

RowChoice choose_person_row(const std::vector<std::string>& labels, const std::string& target) {
    RowChoice c;
    const size_t n = labels.size();
    if (n == 0) { c.problem = "nobody called '" + target + "' is in the room"; return c; }
    std::vector<int> exact, whole, unreadable;
    for (size_t i = 0; i < n; ++i) {
        if (trim(labels[i]).empty()) { unreadable.push_back((int)i); continue; }
        if (same_nickname(labels[i], target)) exact.push_back((int)i);
        else if (has_whole_nickname(labels[i], target)) whole.push_back((int)i);
    }
    if (exact.size() == 1) { c.index = exact[0]; return c; }
    if (exact.size() > 1) { c.problem = std::to_string(exact.size()) + " people are called exactly '" + target + "'"; return c; }
    if (whole.size() == 1 && unreadable.empty()) { c.index = whole[0]; return c; }
    if (n == 1 && unreadable.size() == 1) { c.index = 0; return c; }       // a name that can't be read: the one row the search left
    if (n == 1) {
        c.problem = "the only person the search found is '" + trim(labels[0]) + "', not '" + target + "' - not clicked";
        return c;
    }
    c.problem = std::to_string(n) + " people match '" + target + "' - type the full nickname";
    return c;
}

MenuPick pick_menu_item(const std::vector<std::string>& labels, const std::vector<int>& toggles,
                        const std::string& want, const std::vector<std::string>& dot_words,
                        const std::vector<std::string>& undot_words) {
    auto prep = [](const std::vector<std::string>& v) {
        std::vector<std::string> out;
        for (auto& w : v) if (!trim(w).empty()) out.push_back(menu_label(w));
        return out;
    };
    std::vector<std::string> dw = prep(dot_words), uw = prep(undot_words);
    auto find = [&](const std::vector<std::string>& words) -> int {
        for (size_t i = 0; i < labels.size(); ++i)
            if (in_vec(words, labels[i])) return (int)i;
        for (size_t i = 0; i < labels.size(); ++i)
            for (auto& w : words)
                if (starts_with(labels[i], w + " ")) return (int)i;
        return -1;
    };
    auto toggle = [&](int i) { return i >= 0 && (size_t)i < toggles.size() ? toggles[(size_t)i] : -1; };
    int u = find(uw), d = find(dw);
    MenuPick p;
    if (want == "dot") {
        if (d >= 0 && toggle(d) == 1) { p.index = d; p.action = "already"; p.state = "dotted"; return p; }
        if (d >= 0) { p.index = d; p.action = "click"; p.state = toggle(d) == 0 ? "clear" : ""; return p; }
        if (u >= 0) { p.index = u; p.action = "already"; p.state = "dotted"; return p; }   // the menu offers "unrestrict": already dotted
        p.action = "missing";
        return p;
    }
    if (u >= 0) { p.index = u; p.action = "click"; p.state = "dotted"; return p; }
    if (d >= 0 && toggle(d) == 1) { p.index = d; p.action = "click"; p.state = "dotted"; return p; }   // "Restrict" is a checked toggle
    if (d >= 0 && toggle(d) == 0) { p.index = d; p.action = "already"; p.state = "clear"; return p; }
    p.action = "missing";
    return p;
}

bool is_paltalk(WinApi& api, unsigned pid, const std::string& want) {
    if (pid == api.self_pid()) return false;
    std::string name = lower_ascii(api.process_name(pid));
    if (want.empty() || !contains(name, want)) return false;
    for (const char* other : {"timer", "bot", "sodadapimp"})          // (a room bot or a timer with "Paltalk" in its name)
        if (contains(name, other)) return false;
    return true;
}

// -------------------------------------------------------------------------- room listing
std::vector<RoomInfo> list_rooms(const PaltalkCfg& cfg, WinApi& api) {
    std::vector<WinInfo> wins;
    for (Hwnd h : api.top_windows()) {
        try {
            WinInfo w;
            w.h = h; w.cls = api.win_class(h); w.title = api.win_title(h); w.pid = api.win_pid(h);
            w.visible = api.is_visible(h);
            wins.push_back(w);
        } catch (...) {}
    }
    std::string want = lower_ascii(cfg.process_name_contains);
    std::set<unsigned> pal_pids;
    for (auto& w : wins) if (is_paltalk(api, w.pid, want)) pal_pids.insert(w.pid);
    std::set<std::string> hook_classes(cfg.room_window_classes.begin(), cfg.room_window_classes.end());
    std::set<std::string> child_classes(cfg.input_control_classes.begin(), cfg.input_control_classes.end());
    child_classes.insert(cfg.list_control_classes.begin(), cfg.list_control_classes.end());
    std::set<std::string> ignore;
    for (auto& t : cfg.ignore_window_titles) ignore.insert(casefold(trim(t)));

    OMap<RoomInfo> rooms;
    for (auto& w : wins) {
        std::string title = trim(w.title);
        if (title.empty() || !(pal_pids.count(w.pid) || hook_classes.count(w.cls))) continue;
        bool is_hook = hook_classes.count(w.cls) > 0;
        if (!is_hook && pal_pids.count(w.pid)) {
            try {
                for (Hwnd c : api.child_windows(w.h))
                    if (child_classes.count(api.win_class(c))) { is_hook = true; break; }
            } catch (...) {}
        }
        if (!is_hook && (!w.visible || ignore.count(casefold(title)))) continue;
        std::string key = casefold(title);
        bool fresh = !rooms.contains(key);
        RoomInfo& r = rooms[key];
        if (fresh) r.name = title;
        if (!r.pid) r.pid = w.pid;
        if (is_hook && !r.hook_hwnd) r.hook_hwnd = w.h;
        if (w.visible && !hook_classes.count(w.cls) && !r.ui_hwnd) r.ui_hwnd = w.h;
    }

    // A visible window titled "My Room - Paltalk" belongs to the hook room "My Room".
    std::vector<std::string> hook_keys;
    for (auto& kv : rooms.items()) if (kv.second.hook_hwnd) hook_keys.push_back(kv.first);
    std::vector<std::string> keys;
    for (auto& kv : rooms.items()) keys.push_back(kv.first);
    for (auto& key : keys) {
        RoomInfo* r = rooms.find(key);
        if (!r || r->hook_hwnd) continue;
        for (auto& hk : hook_keys) {
            RoomInfo* h = rooms.find(hk);
            if (h && contains(key, casefold(h->name))) {
                if (!h->ui_hwnd) h->ui_hwnd = r->ui_hwnd;
                rooms.erase(key);
                break;
            }
        }
    }
    std::vector<RoomInfo> found;
    bool any_hook = false;
    for (auto& kv : rooms.items()) { found.push_back(kv.second); any_hook = any_hook || kv.second.hook_hwnd; }
    if (any_hook) {            // real rooms have the bot hook; the rest are IM windows
        std::vector<RoomInfo> only;
        for (auto& r : found) if (r.hook_hwnd) only.push_back(r);
        found = only;
    }
    std::stable_sort(found.begin(), found.end(), [](const RoomInfo& a, const RoomInfo& b) {
        int ka = a.hook_hwnd ? 0 : 1, kb = b.hook_hwnd ? 0 : 1;
        if (ka != kb) return ka < kb;
        return casefold(a.name) < casefold(b.name);
    });
    return found;
}

// ------------------------------------------------------------------------ the hook
PaltalkRoom::PaltalkRoom(PaltalkCfg cfg, WinApi& api, UiDriver& ui, LogFn log, std::string logs_dir)
    : cfg_(std::move(cfg)), api_(api), ui_(ui), log_(std::move(log)), logs_dir_(std::move(logs_dir)) {
    if (!log_) log_ = [](const std::string&, const std::string&) {};
    if (logs_dir_.empty()) logs_dir_ = path_join(app_dir(), "logs");
    last_reacquire_ = -1e9;
}

Result PaltalkRoom::connect(const RoomInfo& room) {
    disconnect();
    room_ = room;
    have_room_ = true;
    chat_memory_.clear();                          // another room's chat says nothing about this one
    return acquire(true);
}

Hwnd PaltalkRoom::find_hook_by_title(const std::string& name) {
    // Only the very same name: "Politics" must never be found inside "Mainstream Politics Hot Topics", which is another room.
    const std::string want = casefold(trim(name));
    for (Hwnd h : api_.top_windows()) {
        try {
            if (!in_vec(cfg_.room_window_classes, api_.win_class(h))) continue;
            if (casefold(trim(api_.win_title(h))) == want) return h;
        } catch (...) {}
    }
    return 0;
}

// Does a window with this title belong to the room the bot is connected to? "My Room" and "My Room - Paltalk" do. A title that is another
// open room's own name does not, nor does one that merely has the name in the middle of it.
bool PaltalkRoom::title_of_this_room(const std::string& title, const std::vector<Hwnd>& tops) {
    const std::string t = casefold(trim(title)), want = casefold(trim(room_.name));
    if (want.empty() || t.empty()) return false;
    if (t == want) return true;
    bool ours = false;
    for (const char* sep : {" - ", " | ", " (", " ["}) {
        const std::string before = want + sep, after = sep + want;
        if (starts_with(t, before)) ours = true;
        if (t.size() > after.size() && t.compare(t.size() - after.size(), after.size(), after) == 0) ours = true;
    }
    if (!ours) return false;
    for (Hwnd h : tops) {
        try {
            if (in_vec(cfg_.room_window_classes, api_.win_class(h)) && casefold(trim(api_.win_title(h))) == t) return false;
        } catch (...) {}
    }
    return true;
}

bool PaltalkRoom::room_open() {
    if (!have_room_) return false;
    const std::vector<Hwnd> tops = api_.top_windows();
    for (Hwnd h : tops) {
        try {
            if (h != 0 && h == room_.hook_hwnd && api_.is_window(h)) return true;
            if (in_vec(cfg_.room_window_classes, api_.win_class(h)) && casefold(trim(api_.win_title(h))) == casefold(trim(room_.name))) return true;
            if (api_.is_visible(h) && (pid_ == 0 || api_.win_pid(h) == pid_) && title_of_this_room(api_.win_title(h), tops)) return true;
        } catch (...) {}
    }
    return false;
}

Result PaltalkRoom::acquire(bool first) {
    if (!have_room_) return {false, "No room selected."};
    Hwnd hook = (room_.hook_hwnd && api_.is_window(room_.hook_hwnd)) ? room_.hook_hwnd : 0;
    if (!hook) {
        hook = find_hook_by_title(room_.name);
        room_.hook_hwnd = hook;
    }
    if (room_.ui_hwnd && !api_.is_window(room_.ui_hwnd)) room_.ui_hwnd = 0;
    hook_ = hook;
    std::vector<Hwnd> roots;
    if (hook) roots.push_back(hook);
    if (room_.ui_hwnd) roots.push_back(room_.ui_hwnd);
    std::vector<std::pair<Hwnd, std::string>> kids;
    for (Hwnd r : roots) {
        try {
            for (Hwnd c : api_.child_windows(r)) {
                try { kids.emplace_back(c, api_.win_class(c)); } catch (...) {}
            }
        } catch (...) {}
    }
    auto find_inputs = [&]() {
        std::vector<Hwnd> found;
        for (auto& k : kids) if (in_vec(cfg_.input_control_classes, k.second)) found.push_back(k.first);
        return found;
    };
    std::vector<Hwnd> inputs = find_inputs();
    if (inputs.empty() && (hook || room_.ui_hwnd)) {
        // Right after a (re)connect, Paltalk's own text box can still be mid-creation the instant we look for it -
        // give it a moment and look again once before giving up and falling back to typing into the room (which
        // can't carry the bold/colour styling below).
        sleep(300);
        kids.clear();
        for (Hwnd r : roots) {
            try {
                for (Hwnd c : api_.child_windows(r)) {
                    try { kids.emplace_back(c, api_.win_class(c)); } catch (...) {}
                }
            } catch (...) {}
        }
        inputs = find_inputs();
    }
    size_t idx = (size_t)std::max(0, cfg_.input_control_index);
    input_ = inputs.size() > idx ? inputs[idx] : (!inputs.empty() ? inputs[0] : 0);
    chat_.clear();
    for (Hwnd c : inputs) if (c != input_) chat_.push_back(c);
    chat_seen_.clear();
    chat_len_.clear();
    chat_read_at_.clear();
    chat_settle_until_.clear();

    Hwnd best = 0;
    long best_n = 0;
    for (auto& k : kids) {
        if (!in_vec(cfg_.list_control_classes, k.second)) continue;
        long n = 0;
        try { n = api_.list_count(k.first); } catch (...) { continue; }
        if (n > 0 && n < 20000 && n > best_n) { best = k.first; best_n = n; }
    }
    list_ = best;
    Hwnd any = best ? best : (hook ? hook : room_.ui_hwnd);
    pid_ = any ? api_.win_pid(any) : room_.pid;

    reader_.reset();
    std::vector<std::string> problems;
    if (best) {
        sleep(settle_ms);
        try {
            reader_ = api_.open_list(best, pid_);
        } catch (const std::exception& e) {
            problems.push_back(std::string("can't read the user list: ") + e.what());
        }
    } else {
        problems.push_back("couldn't find Paltalk's user list for this room");
    }
    if (!input_) problems.push_back("no bot text box found - will type into the room instead");

    std::string status = "Connected to '" + room_.name + "'";
    if (!hook && !room_.ui_hwnd && !room_open())
        return {false, "'" + room_.name + "' isn't open in Paltalk right now - open the room and the bot picks it up by itself."};
    if (reader_) status += " - " + std::to_string(best_n) + " people, Paltalk is " +
                           (reader_->is_32bit() ? "32-bit" : "64-bit");
    if (!problems.empty()) status += ". Note: " + join(problems, "; ") + ".";
    if (!first && reader_) log_("Re-found the room windows for '" + room_.name + "'.", "info");
    return {reader_ != nullptr, status};
}

void PaltalkRoom::disconnect() {
    reader_.reset();
    list_ = input_ = hook_ = 0;
    checks_.clear();                               // nothing is sent again into a room that was left
}

// The user list can change while it is being read (somebody joins or leaves, or the list sorts itself again): a row number then points at
// somebody else, and the wrong person would be taken for the one on the mic. So the list is read again if it moved during the look.
Snapshot PaltalkRoom::read() {
    for (int attempt = 0; attempt < 3; ++attempt) {
        bool steady = true;
        Snapshot snap = read_once(steady);
        if (!snap.ok || steady) return snap;
        last_snap_at_ = -1e9;                         // a look that moved while it was taken is never reused for a dot
    }
    Snapshot bad;
    bad.ok = false;
    bad.error = "the room's user list kept changing while it was being read - trying again";
    return bad;
}

Snapshot PaltalkRoom::read_once(bool& steady) {
    steady = true;
    Snapshot bad;
    bad.ok = false;
    if (!list_ || !api_.is_window(list_) || !reader_) {
        double now = clock();
        if (now - last_reacquire_ < 5) {
            bad.error = "can't find the room's user list (is the room still open?)";
            return bad;
        }
        last_reacquire_ = now;
        acquire(false);
        if (!reader_) {
            bad.error = "can't find the room's user list (is the room still open?)";
            return bad;
        }
    }
    int n = 0;
    try {
        n = reader_->count();
    } catch (const std::exception& e) {
        bad.error = e.what();
        return bad;
    }
    if (n <= 0 || n > 20000) {
        bad.error = "Paltalk's bot hook reports " + std::to_string(n) + " people - it may not work in this "
                    "Paltalk version";
        return bad;
    }
    std::vector<int> images((size_t)n, -9999);
    std::vector<bool> have_image((size_t)n, false);
    try {
        for (int i = 0; i < n; ++i) {
            int icon = 0;
            if (reader_->image(i, icon)) { images[(size_t)i] = icon; have_image[(size_t)i] = true; }
        }
    } catch (const std::exception& e) {
        bad.error = e.what();
        return bad;
    }

    Snapshot snap;
    int unnamed = 0;
    std::vector<int> flagged;                         // the rows that show somebody on the mic
    for (int i = 0; i < n; ++i) {
        if (!(have_image[(size_t)i] && in_vec(cfg_.mic_icons, images[(size_t)i]))) continue;
        flagged.push_back(i);
        std::string name;
        try { name = reader_->text(i); } catch (...) { name.clear(); }
        if (!name.empty()) {
            Member m;
            m.name = name;
            m.on_mic = true;
            snap.members.push_back(m);
        } else {
            ++unnamed;
        }
    }
    // Did the list stay as it was? Same number of people, and every flagged row still shows the same picture.
    try {
        if (reader_->count() != n) steady = false;
        for (int i : flagged) {
            int icon = 0;
            if (!steady) break;
            if (have_image[(size_t)i] && (!reader_->image(i, icon) || icon != images[(size_t)i])) steady = false;
        }
    } catch (...) {
        steady = false;
    }
    snap.ok = true;
    snap.total = n;
    if (unnamed) snap.note = std::to_string(unnamed) + " person(s) on the mic but their nickname couldn't be read.";
    last_snap_ = snap;
    last_snap_at_ = clock();
    return snap;
}

// Asked for only when somebody types a command with a nickname in it. If any row can't be read, or reading takes too long, the answer
// is "can't tell" (empty): nobody must be said not to be in the room because of a slow moment.
std::vector<std::string> PaltalkRoom::everyone() {
    std::vector<std::string> out;
    if (!list_ || !reader_ || !api_.is_window(list_)) return {};
    try {
        const int n = reader_->count();
        if (n <= 0 || n > 2000) return {};
        const double began = clock();
        for (int i = 0; i < n; ++i) {
            const std::string name = clean_name(reader_->text(i));
            if (name.empty()) return {};
            out.push_back(name);
            if (clock() - began > 1.5) return {};
        }
        if (reader_->count() != n) return {};          // the list moved while it was read
    } catch (...) {
        return {};
    }
    return out;
}

// ---------------------------------------------------------------- chat commands
static std::vector<std::string> chat_lines(const std::string& text) {
    std::string t = text;
    std::replace(t.begin(), t.end(), '\r', '\n');
    return split_lines(t);
}

namespace {
constexpr size_t FEW_CHAT_LINES = 3;           // a chat box with no more lines than this was only just opened (or emptied)
constexpr double CHAT_SETTLE_SECONDS = 20;     // for this long after that, Paltalk may still put the room's earlier chat into it
constexpr size_t SETTLE_BLOCK_LINES = 3;       // ...and more new lines than this at one look are that, not typing
constexpr size_t HISTORY_BLOCK_LINES = 40;     // more new lines than this at one look are never typing (a look is a quarter second)
constexpr size_t CHAT_MEMORY_LINES = 400;      // how much of the room's chat is remembered to know it again
}  // namespace

void PaltalkRoom::remember_chat(const std::vector<std::string>& cleaned_lines) {
    chat_memory_.insert(chat_memory_.end(), cleaned_lines.begin(), cleaned_lines.end());
    if (chat_memory_.size() > CHAT_MEMORY_LINES)
        chat_memory_.erase(chat_memory_.begin(), chat_memory_.end() - (long)CHAT_MEMORY_LINES);
}

// A chat box was only just opened, emptied or filled again from scratch: for a while, the room's earlier chat may come into it.
void PaltalkRoom::begin_settling(Hwnd box, double now) {
    chat_settle_until_[box] = now + CHAT_SETTLE_SECONDS;
    chat_before_ = std::set<std::string>(chat_memory_.begin(), chat_memory_.end());
}

std::vector<Command> PaltalkRoom::poll_commands() {
    std::vector<Command> found;
    if (own_command) {                          // (orders whispered to the admins: only the chat view shows whispers)
        scan_chat_view();
        found.swap(whisper_cmds_);
    }
    for (Hwnd h : chat_) {
        if (!api_.is_window(h)) continue;
        // Reading a whole chat history is slow, and while it is being read Paltalk is slow to answer everything else. The
        // length of the box is cheap to ask and changes when somebody says something, so the text is read only then (and
        // every few seconds anyway, in case Paltalk dropped old lines and the length did not change).
        long len = -1;
        try { len = api_.text_length(h); } catch (...) {}
        const double now = clock();
        auto was = chat_len_.find(h);
        if (len >= 0 && was != chat_len_.end() && was->second == len && chat_seen_.count(h) &&
            now - chat_read_at_[h] < chat_reread_seconds)
            continue;
        std::string text;
        try { text = api_.read_text(h); } catch (...) { continue; }
        chat_len_[h] = len;
        chat_read_at_[h] = now;
        std::vector<std::string> lines = chat_lines(text);
        auto seen = chat_seen_.find(h);
        std::vector<std::string> fresh;
        bool few_before = false;                        // the box held next to nothing last time (only just opened, or emptied)
        if (seen == chat_seen_.end()) {
            // The first look: everything already in the box is old. A box with next to nothing in it was only just opened, and
            // Paltalk may still put the room's earlier chat into it.
            std::vector<std::string> old;
            for (size_t i = lines.size() > CHAT_MEMORY_LINES ? lines.size() - CHAT_MEMORY_LINES : 0; i < lines.size(); ++i)
                old.push_back(clean_name(lines[i]));
            remember_chat(old);
            if (lines.size() <= FEW_CHAT_LINES) begin_settling(h, now);
        } else {
            few_before = seen->second.size() <= FEW_CHAT_LINES;
            if (seen->second.empty()) {
                fresh = lines;
            } else {
                bool found = false;
                fresh = new_lines(lines, seen->second, &found);
                if (!found) begin_settling(h, now);     // the box was emptied, or filled again from scratch
            }
        }
        size_t keep = std::min(lines.size(), TAIL_KEEP);
        chat_seen_[h] = std::vector<std::string>(lines.end() - (long)keep, lines.end());
        size_t start = lines.size() - fresh.size();
        // Which new lines the bot posted itself.
        std::vector<std::string> cleaned(fresh.size());
        std::vector<char> own(fresh.size(), 0);
        size_t theirs = 0;
        for (size_t i = 0; i < fresh.size(); ++i) {
            cleaned[i] = clean_name(fresh[i]);
            // A post typed into the room in bold letters (and with an emoji) stands in the chat in those letters, while sent_ keeps
            // it the way remember_sent() wrote it down: plain letters, no emoji. Compared both ways.
            const std::string plain = clean_name(from_cp1252(to_cp1252(cleaned[i])));
            for (auto& s : sent_) if (!s.empty() && (contains(cleaned[i], s) || contains(plain, s))) { own[i] = 1; break; }
            if (!own[i]) ++theirs;
        }
        const auto settle = chat_settle_until_.find(h);
        const bool settling = few_before || (settle != chat_settle_until_.end() && now < settle->second);
        // The room's earlier chat, put back by Paltalk when it joined the room again: a lot of lines at once into a box that is
        // settling, a run of lines that already stood in the chat, or more lines at once than anybody types. None of it is acted
        // on - the commands in it were done the first time.
        const bool put_back = theirs > HISTORY_BLOCK_LINES ||
                              (theirs > SETTLE_BLOCK_LINES && (settling || repeats_earlier_chat(cleaned, chat_memory_)));
        if (put_back) {
            chat_settle_until_[h] = now + CHAT_SETTLE_SECONDS;      // more of it may still come
            log_("Paltalk put " + std::to_string(theirs) + " earlier chat lines back into the chat (it does that when it joins the room "
                 "again) - none of them were taken as commands.", "info");
        }
        const ChatStyle style = fresh.empty() ? ChatStyle::Unknown : chat_style(lines);
        for (size_t i = 0; i < fresh.size(); ++i) {
            const std::string& cleaned_line = cleaned[i];
            std::string prev = (start + i > 0) ? lines[start + i - 1] : "";
            if (!checks_.empty() && (!put_back || own[i])) check_own_line(fresh[i], prev, style, now);
            if (own[i]) {                               // the bot's own post - never a command
                const std::string me = chat_line_sender(fresh[i], prev, style);
                if (!me.empty()) own_nick_ = me;
                continue;
            }
            if (put_back) continue;
            // While the box settles, the earlier chat may also come back a few lines at a time: a line just as it stood in the room's
            // chat before is one of those.
            if (settling && chat_before_.count(cleaned_line)) continue;
            // Anything somebody typed has a nickname in front ("Nick:" or the nickname on the line above); Paltalk's own lines (dots,
            // people coming and going) have none and are never commands.
            std::string message;
            const std::string from = chat_line_parts(fresh[i], prev, style, message);
            if (from.empty()) continue;
            if (heard && !trim(message).empty()) heard(from, message);
            Command c;
            if (own_command && own_command(from, message, c)) found.push_back(c);
        }
        remember_chat(cleaned);
    }
    if (!checks_.empty()) settle_checks(clock());
    return found;
}

// ------------------------------------------------- did the bot's own line come out right?
static std::string box_words(const std::string& text);

namespace {
constexpr double CHECK_KEEP_SECONDS = 20;      // a line not seen in the chat by then is forgotten (never sent again for that)
constexpr double GARBLE_WAIT_SECONDS = 3;      // a garbled row is acted on only if the real line hasn't come after all by then
constexpr double RESEND_MAX_AGE_SECONDS = 15;  // ...and only while the line is still fresh
constexpr double PLAIN_SECONDS = 120;          // then bold letters and emoji are left out for this long
constexpr double PLAIN_LONG_SECONDS = 600;     // ...or this long, when it happens again soon after
constexpr double RESEND_WINDOW_SECONDS = 600;
constexpr size_t RESEND_MAX = 3;               // lines sent again in that window, at most
constexpr size_t CHECKS_KEPT = 10;

size_t utf16_units(const std::u32string& u) {
    size_t n = 0;
    for (char32_t c : u) n += c >= 0x10000 ? 2 : 1;
    return n;
}

// A row of one and the same symbol (and nothing else but spaces) - what a garbled line looks like: "->->->->->". 'count' is how
// many there are. Any letter, digit or ordinary sign means it is somebody's real words.
bool one_symbol_row(const std::string& text, size_t& count, std::string& symbol) {
    char32_t sym = 0;
    count = 0;
    for (char32_t c : to_u32(text)) {
        if (c == U' ' || c == 0xFE0F || c == 0xFE0E) continue;      // spaces, and the "show as emoji / as text" marks
        if (c < 0x80) return false;
        if (sym && c != sym) return false;
        sym = c;
        ++count;
    }
    if (count < 10) return false;
    symbol = to_utf8(std::u32string(1, sym));
    return true;
}
}  // namespace

void PaltalkRoom::remember_sent(const std::string& text) {
    sent_.push_back(clean_name(from_cp1252(to_cp1252(collapse_ws(text)))));
    if (sent_.size() > 40) sent_.erase(sent_.begin(), sent_.end() - 40);
}

void PaltalkRoom::expect_line(const std::string& text) {
    // Before the chat's first read (right after connecting: "DJ Bot Loaded: ...") the line will be among the lines that are
    // already there when the chat is first read, so it would never count as new - there is nothing to check it against.
    if (chat_seen_.empty()) return;
    LineCheck c;
    c.text = text;
    c.words = box_words(text);
    if (c.words.size() < 3) return;                 // nothing to know it by in the chat
    const std::u32string u = to_u32(text);
    c.chars = u.size();
    c.u16 = utf16_units(u);
    c.at = clock();
    checks_.push_back(c);
    if (checks_.size() > CHECKS_KEPT) checks_.erase(checks_.begin());
}

void PaltalkRoom::check_own_line(const std::string& line, const std::string& prev, ChatStyle style, double now) {
    std::string message;
    const std::string who = chat_line_parts(line, prev, style, message);
    const std::string said = box_words(message), whole = box_words(line);
    // The line came out right: it is in the chat word for word (bold letters as plain ones). Whoever it came under is the bot.
    for (size_t k = 0; k < checks_.size(); ++k) {
        const LineCheck& c = checks_[k];
        if (said != c.words && whole != c.words) continue;
        std::string by = said == c.words ? who : chat_line_sender(line, prev, ChatStyle::TwoLines);
        if (!by.empty()) own_sender_ = by;
        ++lines_confirmed_;
        if (!told_confirmed_) {
            told_confirmed_ = true;
            log_("Lines come out right in the room (checked: \"" + clip(c.words, 60) + "\"). A line that ever comes out "
                 "garbled - a row of one symbol - is sent once more in plain letters.", "info");
        }
        checks_.erase(checks_.begin() + (long)k);
        return;
    }
    // A row of one symbol, under the bot's own nickname, as long as a line the bot has just typed (one for each character as
    // Windows counts them): that line came out garbled. It is acted on a little later - only if the real line doesn't come after all.
    // (Not known yet - the very first line after connecting can be the garbled one, 2026-12-14: then a row as long as a line
    // just typed counts whoever it shows under; someone posting a row of one emoji exactly that long in those seconds is unlikely.)
    if (who.empty() || (!own_sender_.empty() && norm(who) != norm(own_sender_))) return;
    size_t count = 0;
    std::string symbol;
    if (!one_symbol_row(message, count, symbol)) return;
    for (LineCheck& c : checks_) {
        if (c.garbled_at >= 0 || c.at > now) continue;
        const size_t slack = 2 + c.u16 / 50;
        auto near = [&](size_t want) { return count + slack >= want && count <= want + slack; };
        if (!near(c.u16) && !near(c.chars)) continue;
        c.garbled_at = now;
        c.garbled_count = count;
        c.garbled_symbol = symbol;
        return;
    }
}

void PaltalkRoom::settle_checks(double now) {
    for (size_t k = 0; k < checks_.size();) {
        LineCheck& c = checks_[k];
        if (c.garbled_at < 0) {
            if (now - c.at <= CHECK_KEEP_SECONDS) { ++k; continue; }
            ++lines_unseen_;
            if (!told_unseen_ && !own_sender_.empty()) {
                told_unseen_ = true;
                log_("A line the bot typed didn't turn up in the chat where the bot reads it (\"" + clip(c.words, 60) +
                     "\") - nothing was sent again.", "info");
            }
            checks_.erase(checks_.begin() + (long)k);
            continue;
        }
        if (now - c.garbled_at < GARBLE_WAIT_SECONDS) { ++k; continue; }
        const LineCheck g = c;
        checks_.erase(checks_.begin() + (long)k);
        ++lines_garbled_;
        const std::string plain = collapse_ws(without_emoji(plain_letters(g.text)));
        const std::string seen = "a row of " + std::to_string(g.garbled_count) + " '" + g.garbled_symbol + "' instead of the words";
        // From now on, for a while, bold letters and emoji are left out: the line goes through the bot's own box, which can't do this.
        // (Already in such a spell - two lines garbled one after the other - it is one happening, not two.)
        const std::string method = lower_ascii(cfg_.send_method);
        const bool bot_box = method != "keyboard" && input_ && api_.is_window(input_);
        std::string after;
        if (bot_box && now >= plain_until_) {
            const bool again_soon = now - last_plain_end_ < RESEND_WINDOW_SECONDS;
            const double spell = again_soon ? PLAIN_LONG_SECONDS : PLAIN_SECONDS;
            plain_until_ = now + spell;
            last_plain_end_ = plain_until_;
            after = " Lines go out in plain letters for the next " + std::to_string((int)(spell / 60)) + " minutes.";
        }
        while (!resent_at_.empty() && now - resent_at_.front() > RESEND_WINDOW_SECONDS) resent_at_.erase(resent_at_.begin());
        std::string why_not;
        if (!bot_box) why_not = "the room's bot text box wasn't found";
        else if (now - g.at > RESEND_MAX_AGE_SECONDS) why_not = "it was too old by then";
        else if (resent_at_.size() >= RESEND_MAX) why_not = std::to_string(RESEND_MAX) + " lines were already sent again in the last 10 minutes";
        else if (plain.empty()) why_not = "it has no plain words";
        if (!why_not.empty()) {
            log_("A line the bot typed came out garbled in the room (" + seen + "): \"" + clip(plain, 90) + "\". It was not "
                 "sent again - " + why_not + "." + after, "warn");
            continue;
        }
        try {
            api_.set_text(input_, text_buffer(plain, cfg_.send_encoding));
        } catch (const std::exception& e) {
            log_("A line the bot typed came out garbled in the room (" + seen + ") and couldn't be sent again: " + e.what() + "." +
                 after, "warn");
            continue;
        }
        remember_sent(plain);
        resent_at_.push_back(now);
        ++lines_resent_;
        log_("A line the bot typed came out garbled in the room (" + seen + "), so it was sent once more in plain letters: \"" +
             clip(plain, 90) + "\"." + after, "warn");
    }
}

// Every chat line in the room's newer chat view is a small text box of its own (class QTextBrowser) whose words UI Automation can read.
// Lines that came since last time are looked through for Paltalk's dot lines. The first look only remembers where the chat is, so
// old lines are never acted on.
void PaltalkRoom::scan_chat_view() {
    const double now = clock();
    if (now - chat_view_at_ < 0.25) return;            // four times a second at most
    chat_view_at_ = now;
    if (!have_room_ || !room_.ui_hwnd || !api_.is_window(room_.ui_hwnd)) return;
    ElementPtr root;
    try { root = ui_.element_from_hwnd(room_.ui_hwnd); } catch (...) {}
    if (!root) return;
    std::vector<ViewLine> boxes;
    try {
        for (auto& e : root->find_class("QTextBrowser")) {
            std::string t;
            Rect r;
            try { t = e->read_text(); r = e->rect(); } catch (...) { continue; }
            t = trim(t);
            if (!t.empty()) boxes.push_back({r.top, r.bottom, t});
        }
    } catch (...) { return; }
    std::stable_sort(boxes.begin(), boxes.end(), [](const ViewLine& a, const ViewLine& b) { return a.top < b.top; });
    std::vector<std::string> lines;
    for (auto& b : boxes) lines.push_back(b.text);
    if (lines.empty()) return;
    const bool was_started = chat_view_started_;
    const std::vector<std::string> fresh =
        view_new_lines(lines, chat_view_seen_, chat_view_started_, [&] { return chat_at_bottom(root); });
    if (was_started && !fresh.empty() && own_command) whispered_orders(root, boxes, fresh.size());
    if (!was_started && chat_view_started_)
        log_("Reading the room's chat for commands (" + std::to_string(lines.size()) +
             " chat lines readable, read in " + std::to_string((int)((clock() - now) * 1000)) + " ms).", "info");
}

// The chat view holds a box for each message on the screen (and the one cut off at either edge). Scrolled all the way down,
// the lowest box ends right at the view's bottom edge; scrolled up, the lowest one shown runs on past it. A chat with fewer
// lines than fit ends above it. When the view can't be found it counts as scrolled up (no line is taken as new).
bool PaltalkRoom::chat_at_bottom(const ElementPtr& root) {
    try {
        for (auto& v : root->find_class("ui::chatlog::ChatlogView")) {
            ElementPtr port;
            for (auto& k : v->children())
                if (el_class(k) == "QWidget") { port = k; break; }
            if (!port) continue;
            const Rect pr = port->rect();
            if (pr.empty()) continue;
            bool any = false;
            long lowest = 0;
            for (auto& m : port->children()) {
                const Rect r = m->rect();
                if (r.empty()) continue;
                if (!any || r.bottom > lowest) lowest = r.bottom;
                any = true;
            }
            return !any || lowest <= pr.bottom + 2;
        }
    } catch (...) {}
    return false;
}

// A whisper in the chat view is a box of its own (class WhisperMessageWidget) with a heading - "Bob to Admins" (to all the
// room's admins), "Bob to You" (to the bot's own account), "You to Admins" (one the bot's own account sent) - and the words
// in a QTextBrowser like every other chat line. The whispers whose words are among the new lines, at the same place, are the
// new whispers; those that are orders are kept for poll_commands(), marked as whispered so they are answered by whisper.
// The bot's own whispers (its answers) are never orders; one typed from the bot's own account is, when it isn't a line the
// bot sent itself. (Whispers never show in the hidden chat box the rest of the chat is read from.)
void PaltalkRoom::whispered_orders(const ElementPtr& root, const std::vector<ViewLine>& boxes, size_t fresh) {
    struct Whisper { std::string head, text; long top = 0; };
    std::vector<Whisper> heard_w;
    try {
        for (auto& w : root->find_class("ui::chatlog::WhisperMessageWidget")) {
            Whisper x;
            try {
                for (auto& l : w->find_class("QLabel")) {
                    const std::string n = trim(l->name());
                    if (contains(n, " to ")) { x.head = n; break; }
                }
                for (auto& t : w->find_class("QTextBrowser")) {
                    x.text = trim(t->read_text());
                    x.top = t->rect().top;
                    break;
                }
            } catch (...) { continue; }
            if (!x.head.empty() && !x.text.empty()) heard_w.push_back(x);
        }
    } catch (...) { return; }
    if (heard_w.empty()) return;
    // The lines and the whispers are read one after the other, and Paltalk scrolls its chat smoothly when a line comes in: in
    // between, everything may have moved up by the same amount. That shift is the one most whispers agree on (each whisper's
    // words are found among the lines); the whispers are matched to the lines after taking it away.
    std::map<long, int> votes;
    for (auto& x : heard_w)
        for (auto& b : boxes)
            if (x.text == b.text) ++votes[x.top - b.top];
    long shift = 0;
    int best = 0;
    for (auto& v : votes)
        if (v.second > best || (v.second == best && std::labs(v.first) < std::labs(shift))) { best = v.second; shift = v.first; }
    for (size_t i = boxes.size() - std::min(fresh, boxes.size()); i < boxes.size(); ++i) {
        const ViewLine& b = boxes[i];
        const Whisper* w = nullptr;
        for (auto& x : heard_w)
            if (x.text == b.text && std::labs(x.top - shift - b.top) <= 3) { w = &x; break; }
        if (!w) {
            Command probe;
            if (own_command && own_command("?", b.text, probe)) {
                bool whisper_words = false;
                for (auto& x : heard_w) whisper_words = whisper_words || x.text == b.text;
                if (whisper_words)
                    log_("A new chat line \"" + clip(b.text, 40) + "\" has the words of a whisper on the screen but couldn't be matched "
                         "to it (shift " + std::to_string(shift) + " px) - not taken as a whispered command.", "warn");
            }
            continue;
        }
        const size_t to = w->head.rfind(" to ");
        std::string from = trim(w->head.substr(0, to));
        const bool self = from == "You";
        if (self) {
            bool sent = false;                       // (the bot's own answer, whispered: never an order)
            const std::string mine = clean_name(from_cp1252(to_cp1252(collapse_ws(b.text))));
            for (auto& s : sent_) if (!s.empty() && contains(mine, s)) { sent = true; break; }
            if (sent) continue;
            from = own_nick_.empty() ? "You" : own_nick_;
        }
        Command c;
        if (from.empty() || !own_command(from, b.text, c)) continue;
        c.whispered = true;
        c.self = self;
        if (whisper_cmds_.size() >= 20) whisper_cmds_.erase(whisper_cmds_.begin());
        whisper_cmds_.push_back(c);
        log_(from + " whispered !" + c.cmd + (c.target.empty() ? "" : " " + c.target) + " (" + w->head + ").", "info");
    }
}

// -------------------------------------------------------------------------- post
Result PaltalkRoom::post(const std::string& raw) {
    std::string text = collapse_ws(raw);
    remember_sent(text);
    const std::string method = lower_ascii(cfg_.send_method);
    auto bot_box = [&]() -> bool { return method != "keyboard" && input_ && api_.is_window(input_); };
    auto typed = [&](const std::string& t) {        // typed into the room's own box, and looked for in the chat afterwards
        Result r = post_keyboard(t);
        if (r.ok) expect_line(t);
        return r;
    };
    // Bold letters (Settings > Bold) are Unicode look-alike letters outside the Basic Multilingual Plane, and
    // the bot's own hidden text box can't carry them: Paltalk reads what is put there as plain Windows (ANSI) text and
    // sends it on the spot - UTF-8 comes out as gibberish, UTF-16 as its first letter only, and real character formatting
    // can't be put on it either (the line is already gone by the time a second message could reach the box). An emoji
    // is lost there the same way. So a line with those letters or an emoji is typed into the
    // room's own text box, the way a person would.
    if (has_styled_unicode(text) || has_emoji(text)) {
        if (clock() < plain_until_ && bot_box()) {
            // A line came out garbled a moment ago (see settle_checks): for a few minutes the bold letters and emoji are left out.
            const std::string plain = collapse_ws(without_emoji(plain_letters(text)));
            try {
                api_.set_text(input_, text_buffer(plain, cfg_.send_encoding));
            } catch (const std::exception& e) {
                return {false, e.what()};
            }
            remember_sent(plain);
            return {true, "sent in plain letters (a line came out garbled a moment ago)"};
        }
        Result r = typed(text);
        if (r.ok || !bot_box()) return r;
        // The room couldn't be typed into (it wouldn't come to the front, or somebody clicked another window right then):
        // the line still goes out through the bot's box, in ordinary letters and with no emoji - plain beats lost.
        const std::string plain = without_emoji(plain_letters(text));
        try {
            api_.set_text(input_, text_buffer(plain, cfg_.send_encoding));
        } catch (const std::exception& e) {
            return {false, r.detail + "; " + e.what()};
        }
        remember_sent(plain);
        log_("The bold letters or emoji couldn't be typed into the room (" + r.detail + "), so this line went out in plain "
             "letters.", "warn");
        return {true, "sent in plain letters"};
    }
    if (method == "auto" || method == "settext") {
        if (bot_box()) {
            try {
                api_.set_text(input_, text_buffer(text, cfg_.send_encoding));
                return {true, ""};
            } catch (const std::exception& e) {
                return {false, e.what()};
            }
        }
        if (method == "settext") return {false, "the room's bot text box wasn't found"};
    }
    return typed(text);
}

namespace {
// Puts the mouse pointer back where it was once a click of the bot's is done.
struct MouseKeeper {
    UiDriver& ui;
    bool saved = false;
    int x = 0, y = 0;
    MouseKeeper(UiDriver& u, bool on) : ui(u) { if (on) saved = ui.cursor(x, y); }
    ~MouseKeeper() { if (saved) ui.set_cursor(x, y); }
};
}  // namespace

// The words of a line as a text box gives them back, to tell whether a line is still sitting in the room's box: bold letters as
// plain ones, and nothing but ordinary characters (an emoji may come back as a picture's stand-in, or not at all).
static std::string box_words(const std::string& text) {
    std::string out;
    for (char c : plain_letters(without_emoji(text))) {
        const unsigned char u = (unsigned char)c;
        if (u >= 0x20 && u < 0x7F) out += c;
    }
    return collapse_ws(out);
}

Result PaltalkRoom::post_keyboard(const std::string& text) {
    for (auto& root : uia_roots()) {
        std::vector<ElementPtr> edits;
        try {
            for (auto& el : root->descendants()) {
                std::string ct = el_type(el), cls = el_class(el);
                if (contains(cls, "EmojiTextEdit") || (ct == "Edit" && !el->offscreen())) edits.push_back(el);
            }
        } catch (...) { continue; }
        if (edits.empty()) continue;
        std::vector<ElementPtr> emoji;
        for (auto& e : edits) if (contains(el_class(e), "EmojiTextEdit")) emoji.push_back(e);
        const auto& pool = emoji.empty() ? edits : emoji;
        ElementPtr edit = pool[0];
        for (auto& e : pool) if (e->rect().top > edit->rect().top) edit = e;     // the text box is at the bottom
        wait_for_hands_off(HANDS_OFF_MOST_POST);
        // Keys go to whatever window is in front, so nothing is typed until that is the room (Windows can refuse to bring it forward,
        // and somebody may click another program in the same moment).
        const Hwnd was_front = ui_.foreground();
        Hwnd win = 0;
        try { win = root->window(); } catch (...) {}
        bool front_ok = false;
        for (int tries = 0; tries < 4 && !front_ok; ++tries) {
            front(root);
            front_ok = ui_.in_front(win);
            if (!front_ok) sleep(120);
        }
        if (!front_ok) return {false, "the Paltalk room couldn't be brought to the front, so nothing was typed"};
        edit->focus();
        // Somebody's half-typed message in the room's box is kept and put back after this line has gone out - but never an
        // earlier line of the bot's own that didn't go (that is replaced, not sent again later).
        std::string draft;
        try { draft = edit->read_value(); } catch (...) {}
        if (!trim(draft).empty()) {
            const std::string as_sent = clean_name(from_cp1252(to_cp1252(collapse_ws(draft))));
            if (as_sent.empty() || std::find(sent_.begin(), sent_.end(), as_sent) != sent_.end()) draft.clear();
        } else {
            draft.clear();
        }
        // Bold letters and emoji are always pasted, never set straight into the box: Paltalk's box now takes a line set that way
        // and even shows it right, but sends it as a row of one emoji, one for each character (live 2026-12-14: a
        // "Loaded" line came out as a row of 😂; pasted, the same line's emoji turn into Paltalk's own emoji pictures and go out right).
        const bool fancy = std::any_of(text.begin(), text.end(), [](char c) { return (unsigned char)c >= 0x80; });
        if (fancy || !edit->set_value(text)) {
            if (!ui_.in_front(win)) return {false, "another window came to the front, so nothing was typed"};
            // Whatever is in the box is replaced, not added to: half a message somebody was typing, or an earlier post
            // that never went, must not end up in front of this one.
            ui_.press(Key::SelectAll);
            if (!ui_.paste_text(text)) {
                // A paste that may still land late (something was copied at the PC just then): the box is emptied, never sent.
                sleep(300);
                if (ui_.in_front(win)) { ui_.press(Key::SelectAll); ui_.press(Key::Backspace); }
                if (!draft.empty()) { try { edit->set_value(draft); } catch (...) {} }
                if (was_front && was_front != win) { try { ui_.bring_to_front(was_front); } catch (...) {} }
                return {false, "the line couldn't be pasted safely (something was copied at the PC just then)"};
            }
        }
        // Enter only goes on the bot's own line: anything else in the box (something copied or pasted at the PC in that same moment,
        // half a message somebody typed) is cleared out and the line is not sent this way.
        {
            sleep(60);
            std::string in_box;
            bool readable = true;
            try { in_box = edit->read_value(); } catch (...) { readable = false; }
            if (readable && !trim(in_box).empty() && box_words(in_box) != box_words(text)) {
                ui_.press(Key::SelectAll);
                ui_.press(Key::Backspace);
                if (!draft.empty()) { try { edit->set_value(draft); } catch (...) {} }
                return {false, "something else was in Paltalk's text box (copied or typed at the PC just then), so the line wasn't sent"};
            }
        }
        sleep(100);
        if (!ui_.in_front(win)) {                        // somebody clicked another window: Enter would land there
            front(root);
            edit->focus();
            sleep(60);
            if (!ui_.in_front(win)) {
                try { edit->set_value(""); } catch (...) {}
                return {false, "another window came to the front, so the message wasn't sent"};
            }
        }
        // Paltalk empties the box once it has taken the line. A line still sitting there a moment after Enter was NOT taken: the
        // keyboard was still somewhere else - the member search box the bot had just typed a nickname into to dot, undot or check
        // somebody - and the line would be lost without a word, as the next post replaces it ("Bob was dotted" and "your dot has
        // been removed" went missing that way while the lines after them came through). So the box is clicked, which surely gives
        // it the keyboard, and Enter pressed once more; a line that still stays is taken out again and reported.
        const std::string mine = box_words(text);
        auto still_mine = [&](const std::string& box) { return !trim(box).empty() && box_words(box) == mine; };
        auto wait_taken = [&]() -> int {          // 1 = taken (the box is empty, or holds something else), 0 = still there, -1 = can't tell
            for (int i = 0; i < 15; ++i) {
                sleep(60);
                std::string now;
                try { now = edit->read_value(); } catch (...) { return -1; }
                if (!still_mine(now)) return 1;
            }
            return 0;
        };
        auto back_to_front = [&]() {
            // Back to whatever window was in front before (this program, a browser...), so the next key somebody presses doesn't
            // land in the room by surprise.
            if (was_front && was_front != win) {
                try { ui_.bring_to_front(was_front); } catch (...) {}
            }
        };
        ui_.press(Key::Enter);
        int taken = wait_taken();
        if (taken == 0) {
            front(root);
            if (ui_.in_front(win)) {
                MouseKeeper keeper(ui_, cfg_.restore_mouse);
                edit->click(false);
                sleep(80);
                if (ui_.in_front(win)) {
                    ui_.press(Key::Enter);
                    taken = wait_taken();
                }
            }
        }
        if (taken == 0) {
            try { edit->set_value(draft); } catch (...) {}
            back_to_front();
            return {false, "Paltalk didn't take the line - it was still in the room's text box after Enter"};
        }
        if (!draft.empty()) {
            // Only once the box is empty does the half-typed message go back in (not over something typed since).
            std::string now;
            try { now = edit->read_value(); } catch (...) {}
            if (trim(now).empty()) {
                try { edit->set_value(draft); } catch (...) {}
            }
        }
        back_to_front();
        return {true, "typed into the room"};
    }
    if (have_room_ && !room_open()) return {false, "the room isn't open in Paltalk"};
    return {false, "couldn't find Paltalk's text box"};
}

// ------------------------------------------------- finding people in Paltalk's window
// Paltalk's new (Qt) window doesn't expose nicknames, so people are found by where they are: the single
// "Talking Now" entry, or the only row left after typing the nickname into the member-list search box.
std::vector<ElementPtr> PaltalkRoom::uia_roots() {
    std::vector<ElementPtr> roots;
    std::set<Hwnd> seen;
    const std::vector<Hwnd> tops = api_.top_windows();
    if (have_room_ && room_.ui_hwnd && api_.is_window(room_.ui_hwnd) && api_.is_visible(room_.ui_hwnd)) {
        try {
            if (auto el = ui_.element_from_hwnd(room_.ui_hwnd)) { roots.push_back(el); seen.insert(room_.ui_hwnd); }
        } catch (...) {}
    }
    std::set<unsigned> pids;
    if (pid_) pids.insert(pid_);
    if (pids.empty()) {        // not connected: look at every Paltalk process
        std::string want = lower_ascii(cfg_.process_name_contains);
        for (Hwnd h : tops) {
            try {
                unsigned p = api_.win_pid(h);
                if (is_paltalk(api_, p, want)) pids.insert(p);
            } catch (...) {}
        }
    }
    // Connected to a room: only that room's own window counts. When it isn't there (the room was closed, or hidden in the tray) the bot
    // does nothing at all - it must never type or click in another room, a private message or Paltalk's other windows instead.
    std::vector<std::pair<int, Hwnd>> wins;
    for (Hwnd h : tops) {
        try {
            if (!pids.count(api_.win_pid(h)) || !api_.is_visible(h)) continue;
            if (!have_room_) { wins.emplace_back(1, h); continue; }
            const std::string title = api_.win_title(h);
            if (title_of_this_room(title, tops)) wins.emplace_back(casefold(trim(title)) == casefold(trim(room_.name)) ? 0 : 1, h);
        } catch (...) {}
    }
    std::stable_sort(wins.begin(), wins.end(),
                     [](const std::pair<int, Hwnd>& a, const std::pair<int, Hwnd>& b) { return a.first < b.first; });
    for (auto& w : wins) {
        if (seen.count(w.second)) continue;
        seen.insert(w.second);
        try {
            if (auto el = ui_.element_from_hwnd(w.second)) roots.push_back(el);
        } catch (...) {}
    }
    return roots;
}

std::vector<ElementPtr> PaltalkRoom::find_class(const ElementPtr& root, const std::string& cls, bool visible) {
    std::vector<ElementPtr> out;
    try { out = root->find_class(cls); } catch (...) { out.clear(); }
    if (visible) {
        std::vector<ElementPtr> keep;
        for (auto& e : out) if (visible_el(e)) keep.push_back(e);
        out = keep;
    }
    return out;
}

PaltalkRoom::View PaltalkRoom::view_rect(const ElementPtr& root) {
    Rect rr = root->rect();
    View v{rr.left, rr.top, rr.right, rr.bottom};
    auto lists = find_class(root, CLS_MEMBER_LIST, false);
    if (!lists.empty()) {
        Rect r = lists[0]->rect();
        v = View{std::max(v.left, r.left), std::max(v.top, r.top), std::min(v.right, r.right),
                 std::min(v.bottom, r.bottom)};
    }
    return v;
}

// True if the middle of el is inside v. Paltalk reports positions for things that are scrolled out of
// sight, and clicking those would land on some other window.
bool PaltalkRoom::inside(const ElementPtr& el, const View& v) {
    Rect r;
    try { r = el->rect(); } catch (...) { return false; }
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    return v.left <= cx && cx <= v.right && v.top <= cy && cy <= v.bottom;
}

std::vector<ElementPtr> PaltalkRoom::rows(const ElementPtr& root) {
    View view = view_rect(root);
    std::vector<ElementPtr> out;
    // Each row's place is read once, then sorted: read again while sorting, a list that moves meanwhile could give two different
    // answers for the same row (which a sort must never get), and every read asks Paltalk again.
    std::vector<std::pair<int, ElementPtr>> at;
    for (auto& r : find_class(root, CLS_MEMBER_ROW))
        if (inside(r, view)) {
            int top = 0;
            try { top = r->rect().top; } catch (...) {}
            at.emplace_back(top, r);
        }
    std::stable_sort(at.begin(), at.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& p : at) out.push_back(p.second);
    return out;
}

ElementPtr PaltalkRoom::click_target(const ElementPtr& row) {
    try {
        auto names = find_class(row, CLS_USERNAME);
        if (!names.empty()) return names[0];
    } catch (...) {}
    return row;
}

ElementPtr PaltalkRoom::search_edit(const ElementPtr& root) {
    auto boxes = find_class(root, CLS_SEARCH);
    if (boxes.empty()) return nullptr;
    try {
        for (auto& e : boxes[0]->descendants("Edit")) if (!e->offscreen() && !e->rect().empty()) return e;
    } catch (...) {}
    return nullptr;
}

// The magnifier next to "Mic Queue", but only if it is really on screen.
ElementPtr PaltalkRoom::search_button(const ElementPtr& root) {
    auto titles = find_class(root, CLS_QUEUE_TITLE);
    if (titles.empty()) return nullptr;
    View view = view_rect(root);
    ElementPtr best;
    try {
        for (auto& b : titles[0]->descendants("Button")) {
            if (contains(casefold(el_name(b)), "join queue") || !inside(b, view)) continue;
            if (!best || b->rect().left > best->rect().left) best = b;
        }
    } catch (...) {}
    return best;
}

// Paltalk sometimes puts up its own "Oops! Something went wrong" box over the room (seen live, 2026-12-09, after quick dots and
// undots). While it is up nothing in the room can be clicked - the member search never opens. Clicks its Ok so the room is usable
// again. Returns true when a box was found and closed.
bool PaltalkRoom::dismiss_error_box(const ElementPtr& root) {
    bool closed = false;
    try {
        for (auto& box : find_class(root, "ui::vog::ConfirmationMessageBox")) {
            const std::string title = el_name(box);
            for (auto& b : box->descendants("Button")) {
                if (casefold(trim(el_name(b))) != "ok") continue;
                b->click(false);
                closed = true;
                log_("Paltalk showed \"" + title + "\" over the room - clicked its Ok.", "warn");
                sleep(300);
                break;
            }
        }
    } catch (...) {}
    return closed;
}

// Opens the member-list search box and puts the cursor in it. Returns error text or "".
std::string PaltalkRoom::open_search(const ElementPtr& root) {
    dismiss_error_box(root);
    ElementPtr edit = search_edit(root);
    if (!edit) {
        ElementPtr btn = search_button(root);
        if (!btn) {
            // In a full room the list is often scrolled down, hiding the Mic Queue header and its search
            // button. Roll the list back to the top first.
            View view = view_rect(root);
            int x = (view.left + view.right) / 2, y = (view.top + view.bottom) / 2;
            for (int i = 0; i < 3; ++i) {
                ui_.scroll_at(x, y, 40);
                sleep(200);
                btn = search_button(root);
                if (btn) break;
            }
        }
        if (!btn) return "couldn't find the member search button (is the room's member list showing?)";
        btn->click(false);
        double end = clock() + 3;
        bool reclicked = false;
        while (!edit && clock() < end) {
            sleep(50);
            edit = search_edit(root);
            // Right after the member list has just changed (someone joined the queue, for example), the very first
            // click can land before the window has really taken focus and get lost. One extra click partway through
            // the wait catches that, instead of giving up and waiting for the next pass several seconds later.
            if (!edit && !reclicked && clock() > end - 1.5) {
                reclicked = true;
                if (ElementPtr btn2 = search_button(root)) btn2->click(false);
            }
        }
    }
    if (!edit) return "the member search box didn't open";
    Rect rr = root->rect();
    if (!inside(edit, View{rr.left, rr.top, rr.right, rr.bottom})) return "the member search box is not visible";
    // Emptied straight through UI Automation (no keys). Keys only when that doesn't work, and only while the search box itself has
    // the keyboard - otherwise Select All + Backspace would wipe whatever is being typed in the room's message box.
    if (edit->set_value("") && edit->read_value().empty()) return "";
    edit->click(false);
    sleep(50);
    if (!search_has_keyboard(edit)) return "the member search box didn't take the keyboard";
    ui_.press(Key::SelectAll);
    ui_.press(Key::Backspace);
    return "";
}

// True while the keyboard is in the member search box itself (not the room's message box, which is an Edit too).
bool PaltalkRoom::search_has_keyboard(const ElementPtr& edit) {
    const std::string f = ui_.focused();
    if (!starts_with(f, "Edit")) return false;
    const std::string cls = edit->class_name();
    return cls.empty() || contains(f, "'" + cls + "'");
}

// Puts the nickname in the member search box. Straight into the box through UI Automation when it takes it - no keys, so the
// name can never end up in the room's message box when something else has the keyboard at that moment (seen live 2026-12-08:
// two bots dotted at the same time, the name was left typed in the message box and both dots failed).
// Typed only when the box doesn't take it that way, and only while the box itself has the keyboard.
bool PaltalkRoom::fill_search(const ElementPtr& root, const std::string& text) {
    ElementPtr edit = search_edit(root);
    if (!edit) { ui_.type_text(text); return true; }          // (can't be found to check: typed, as it always was)
    if (edit->set_value(text) && norm(edit->read_value()) == norm(text)) return true;
    if (!search_has_keyboard(edit)) {
        edit->click(false);
        sleep(50);
        if (!search_has_keyboard(edit)) return false;
    }
    log_("The member search box didn't take the name directly - typed it into the box instead.", "info");
    ui_.type_text(text);
    return true;
}

// Closes the member search with its X button so the full list comes back. Found live: after an undot the search stayed open -
// somebody clicked another window just then, and the bot's real mouse clicks on the X landed on that window. So the X is
// pressed through UI Automation first (no mouse); a real click only if that doesn't work, with the room brought to the front,
// watching for the search to really go before clicking again - the magnifier that opens it again sits right where the X was.
void PaltalkRoom::close_search(const ElementPtr& root) {
    try {
        auto open = [&]() { return !find_class(root, CLS_SEARCH).empty(); };   // (a closed search isn't in the window at all)
        if (!open()) return;
        Rect rr = root->rect();
        View win{rr.left, rr.top, rr.right, rr.bottom};
        auto x_button = [&]() -> ElementPtr {
            auto boxes = find_class(root, CLS_SEARCH);
            if (boxes.empty()) return nullptr;
            ElementPtr best;
            for (auto& b : boxes[0]->descendants("Button"))
                if (!b->offscreen() && !b->rect().empty() && inside(b, win))
                    if (!best || b->rect().left > best->rect().left) best = b;
            return best;
        };
        auto gone = [&]() {
            const double end = clock() + SEARCH_CLOSE_WAIT;
            while (open() && clock() < end) sleep(60);
            return !open();
        };
        if (ElementPtr x = x_button())
            if (x->invoke() && gone()) return;
        for (int i = 0; i < SEARCH_CLOSE_CLICKS && open(); ++i) {
            ElementPtr x = x_button();
            if (!x) break;
            wait_for_hands_off(HANDS_OFF_MOST_DOT);
            front(root);
            x->click(false);
            gone();
        }
        if (!open()) return;
        // Still open: empty it at least, so the whole list shows again - through UI Automation, with no keys, which could
        // land in the room's box instead, where somebody may be typing a line.
        ElementPtr edit = search_edit(root);
        if (!edit) return;
        if (!edit->read_value().empty()) edit->set_value("");
        if (!edit->read_value().empty()) {
            edit->click(false);
            sleep(50);
            const std::string f = ui_.focused();
            if (starts_with(f, "Edit") && !edit->class_name().empty() && contains(f, "'" + edit->class_name() + "'")) {
                ui_.press(Key::SelectAll);      // the keys go to the search box itself, nowhere else
                ui_.press(Key::Backspace);
                ui_.press(Key::Escape);
            }
        }
        const std::string left = edit->read_value();
        if (!left.empty())
            log_("The room's member search couldn't be closed - its list shows only '" + left +
                 "'. Click the X next to the search box in Paltalk to see everybody again.", "warn");
    } catch (...) {}
}

// Somebody at this computer is typing or clicking right now - into the room's box, say. The bot's own clicks and keys would
// land in the middle of theirs: their Enter in the bot's right-click menu (and their line never goes), a key of theirs in
// the member search. So the bot waits until they have stopped for a moment - but never long: a dot or a line is late by
// `most` seconds at worst. Says how long it waited.
double PaltalkRoom::wait_for_hands_off(double most) {
    const double began = clock();
    for (int i = 0; i < 200; ++i) {
        const double age = ui_.user_input_age();
        const double waited = clock() - began;
        if (age >= HANDS_OFF_SECONDS || waited >= most) break;
        sleep(std::max(20, (int)std::ceil(std::min(HANDS_OFF_SECONDS - age, most - waited) * 1000.0)));
    }
    return clock() - began;
}

void PaltalkRoom::front(const ElementPtr& el) {
    try {
        ui_.bring_to_front(el->window());
        sleep(50);
    } catch (...) {}
}

// ----------------------------------------------------------------- dot / undot

void PaltalkRoom::lap(const char* label) {
    const double now = clock();
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s %.1f", label, now - lap_t_);
    laps_.push_back(buf);
    lap_t_ = now;
}

Result PaltalkRoom::member_action(const std::string& name, const std::string& want, bool probe) {
    const double began = clock();
    laps_.clear();
    lap_t_ = began;
    // How long the whole thing took, and where the time went, goes after the result in the Activity tab, so a slow dot
    // can be seen for what it is: "[1.4s: window 0.1, find 0.6, menu 0.3, read 0.1, click 0.3]".
    auto took = [&](const std::string& detail) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.1fs", clock() - began);
        return detail + " [" + buf + (laps_.empty() ? "" : ": " + join(laps_, ", ")) + "]";
    };
    // The room is read again for a dot only if the bot's own look at it (a moment ago) is not there to be used, and what
    // was seen is never used for a second action.
    struct Forget {
        PaltalkRoom* self;
        ~Forget() { self->last_snap_at_ = -1e9; }
    } forget{this};
    auto roots = uia_roots();
    if (roots.empty()) return {false, "the Paltalk room window isn't open"};
    ElementPtr root = roots[0];
    if (wait_for_hands_off(HANDS_OFF_MOST_DOT) > 0.05) lap("typing");
    MouseKeeper keeper(ui_, cfg_.restore_mouse);
    std::vector<std::string> notes;
    front(root);
    lap("window");

    // What a menu said, as the answer: a probe only reports whether the person is dotted; a real action says what it did, and when
    // nothing needed clicking ("already dotted") says so, so the bot does not think a dot that was not its own is its own.
    auto answer = [&](const MenuOutcome& o, const std::string& how) -> Result {
        if (probe) {
            if (o.state.empty()) return {false, "couldn't tell whether " + name + " is dotted" + how};
            return {true, o.state};
        }
        Result r{true, took(o.detail + how)};
        r.already = o.action == "already";
        return r;
    };

    // 1) Dotting the only person on the mic: right-click them under "Talking Now".
    if (want == "dot") {
        Snapshot snap;
        if (last_snap_.ok && clock() - last_snap_at_ <= 0.5) snap = last_snap_;
        else { snap = read(); lap("room"); }
        std::vector<std::string> on_mic;
        if (snap.ok) for (auto& m : snap.members) if (m.on_mic) on_mic.push_back(m.name);
        auto talkers = find_class(root, CLS_TALKER);
        lap("find");
        if (talkers.size() == 1 && on_mic.size() == 1 && norm(on_mic[0]) == norm(name)) {
            MenuOutcome o = menu_click(click_target(talkers[0]), want, probe);
            if (o.ok) return answer(o, "");
            notes.push_back("Talking Now: " + o.detail);
        } else {
            std::string who;
            for (size_t i = 0; i < on_mic.size(); ++i) who += (i ? ", " : "") + quote(on_mic[i]);
            notes.push_back("Talking Now shows " + std::to_string(talkers.size()) + " people, hook says on mic: [" +
                            who + "]");
        }
    }

    // 2) Anyone: type the nickname in the member search, right-click the one row left.
    {
    std::string err = open_search(root);
    struct Closer {
        PaltalkRoom* self; ElementPtr root;
        ~Closer() { self->close_search(root); }
    } closer{this, root};
    if (!err.empty()) {
        notes.push_back("search: " + err);
    } else {
        size_t before_rows = rows(root).size();
        if (!fill_search(root, trim(name))) {
            notes.push_back("the member search box didn't take " + name + "'s name");
            return {false, join(notes, "; ")};
        }
        std::vector<ElementPtr> found;
        long last = -1;
        int steady = 0;
        double end = clock() + 1.5;                          // wait until the filtered list settles
        while (clock() < end) {
            sleep(80);
            found = rows(root);
            steady = ((long)found.size() == last) ? steady + 1 : 0;
            last = (long)found.size();
            // An empty list may only mean Paltalk hasn't filtered yet (live 2026-12-15: "nobody called 'Bob'", three
            // times in a row): that waits out the 1.5 seconds before "nobody called".
            if (steady >= 2 && !found.empty() && (found.size() == 1 || found.size() != before_rows)) break;
        }
        lap("search");
        if (found.empty()) {
            notes.push_back("nobody called '" + name + "' is in the room");
            return {false, join(notes, "; ")};
        }
        // The search finds every nickname that CONTAINS the typed one ("Ann" also finds "AnnMarie"). Only the row that really is
        // this person is clicked: the one whose nickname is exactly it. Never a guess - a wrong click dots or undots a stranger.
        std::vector<std::string> labels;
        for (auto& f : found) {
            std::string label;
            try { label = el_name(click_target(f)); } catch (...) {}
            if (trim(label).empty()) label = el_name(f);
            labels.push_back(label);
        }
        const RowChoice pick = choose_person_row(labels, trim(name));
        if (pick.index < 0) {
            notes.push_back(pick.problem);
            return {false, join(notes, "; ")};
        }
        MenuOutcome o = menu_click(click_target(found[(size_t)pick.index]), want, probe);
        if (o.ok) return answer(o, found.size() > 1 ? ", found by search among " + std::to_string(found.size()) : ", found by search");
        notes.push_back("search row: " + o.detail);
    }
    }                                                       // search box closed here
    {
        bool have = false;
        for (auto& n : notes) if (contains(n, "dot_debug")) have = true;
        if (!have) notes.push_back(debug_dump(root, want + " " + name + " failed"));
    }
    std::vector<std::string> shown;
    for (auto& n : notes) if (!n.empty()) shown.push_back(n);
    return {false, join(shown, "; ")};
}

std::set<Hwnd> PaltalkRoom::top_handles() {
    std::set<Hwnd> out;
    for (Hwnd h : api_.top_windows()) {
        try {
            if (api_.win_pid(h) == pid_ && api_.is_visible(h)) out.insert(h);
        } catch (...) {}
    }
    return out;
}

// Waits for a pop-up menu after a right-click. entries are the elements in the pop-up that have readable
// text. With settle > 0 it also returns (with no entries) once a pop-up has been open that long: Paltalk
// hides most entries of its menus from other programs, and some menus show none.
void PaltalkRoom::wait_menu(const std::set<Hwnd>& before, double timeout, double settle,
                            std::vector<ElementPtr>& entries, std::vector<Hwnd>& popups) {
    double end = clock() + timeout, seen = -1;
    popups.clear();
    entries.clear();
    while (clock() < end) {
        popups.clear();
        for (Hwnd h : top_handles()) if (!before.count(h)) popups.push_back(h);
        entries.clear();
        for (Hwnd h : popups) {
            try {
                for (auto& el : ui_.popup_entries(h)) if (!trim(el_name(el)).empty()) entries.push_back(el);
            } catch (...) {}
        }
        if (!entries.empty()) return;
        if (!popups.empty() && seen < 0) seen = clock();
        if (settle > 0 && seen >= 0 && clock() - seen >= settle) return;
        sleep(80);
    }
    entries.clear();
}

bool PaltalkRoom::popup_box(const std::vector<Hwnd>& popups, Rect& box) {
    long best_area = 0;
    bool found = false;
    for (Hwnd h : popups) {
        Rect r;
        if (api_.window_rect(h, r)) {
            long a = (long)r.width() * (long)r.height();
            if (a > best_area) { best_area = a; box = r; found = true; }
        }
    }
    return found;
}

std::string PaltalkRoom::save_menu_picture(const Image& shot, const std::string& prefix) {
    if (shot.w <= 0) return "";
    ensure_dir(logs_dir_);
    std::string name = now_stamp((prefix + "_%Y%m%d_%H%M%S.png").c_str());
    if (!save_png(shot, path_join(logs_dir_, name))) return "";
    return " (picture saved: logs\\" + name + ")";
}

// Dots / undots using the FIRST entry of the open menu, which is Restrict (or Remove Restrictions when the
// person is already dotted). Paltalk doesn't expose that entry's text, so what it says is read from a
// picture of the menu.
MenuOutcome PaltalkRoom::click_first_entry(const Rect& box, const std::string& want, bool probe,
                                           const std::string& seen) {
    Image shot;
    MenuLine line;
    bool have = false;
    try {
        if (ui_.capture(box, shot) && shot.w > 0) { have = true; line = first_menu_line(shot); }
    } catch (...) {}
    std::string state = classify_menu_line(line);
    lap("read");
    if (state.empty()) {
        MenuOutcome o;
        std::string saved = have ? save_menu_picture(shot, "menu_first_entry") : "";
        ui_.press(Key::Escape);
        std::string extra = seen.empty() ? "" : " (readable entries: " + seen + ")";
        o.ok = false;
        o.detail = "the first entry of their right-click menu isn't Restrict or Remove Restrictions - are you an "
                   "admin who can restrict this person?" + extra + saved;
        o.action = "unreadable";
        return o;
    }
    return use_first_entry(box, line, state, want, probe);
}

MenuOutcome PaltalkRoom::use_first_entry(const Rect& box, const MenuLine& line, const std::string& state, const std::string& want,
                                         bool probe) {
    MenuOutcome o;
    o.state = state;
    if (probe) {
        ui_.press(Key::Escape);
        o.ok = true;
        o.action = ((want == "undot") == (state == "dotted")) ? "click" : "already";
        return o;
    }
    if ((want == "dot" && state == "dotted") || (want == "undot" && state == "clear")) {
        ui_.press(Key::Escape);
        o.ok = true;
        o.detail = std::string("already ") + (want == "dot" ? "dotted" : "undotted");
        o.action = "already";
        return o;
    }
    int x = (box.left + box.right) / 2;
    int y = box.top + (line.top + line.bottom) / 2;
    ui_.click_at(x, y);
    sleep(100);
    lap("click");
    o.ok = true;
    o.detail = std::string("clicked ") + (state == "dotted" ? "Remove Restrictions" : "Restrict");
    o.action = "click";
    return o;
}

// Right-clicks el and uses the menu that opens.
MenuOutcome PaltalkRoom::menu_click(const ElementPtr& el, const std::string& want, bool probe) {
    MenuOutcome o;
    try {
        Rect top;
        if (api_.window_rect(el->window(), top) && !inside(el, View{top.left, top.top, top.right, top.bottom})) {
            o.detail = "that person's name is not visible in the Paltalk window";
            o.action = "hidden";
            return o;
        }
    } catch (...) {}
    std::set<Hwnd> before = top_handles();
    el->click(true);
    lap("right-click");
    std::vector<ElementPtr> items;
    std::vector<Hwnd> popups;
    // When the last menu had nothing readable in it (Paltalk hides most entries from other programs), waiting the full
    // settle time for entries was wasted, so the next one waits only a moment.
    wait_menu(before, cfg_.menu_timeout_seconds,
              menu_blind_ ? std::min(cfg_.menu_settle_seconds, 0.1) : cfg_.menu_settle_seconds, items, popups);
    if (!popups.empty()) menu_blind_ = items.empty();
    if (popups.empty()) {
        o.detail = "the right-click menu didn't show up";
        o.action = "nomenu";
        return o;
    }
    Rect box;
    bool have_box = popup_box(popups, box);
    // Let the menu finish drawing before it is looked at: its first line is read until it says the same thing twice running
    // (a half-drawn menu can't be taken for the wrong one), at most 300 ms - usually well under the 120 ms that used to be waited.
    // The last picture taken is used below (no second picture of the same menu). A menu whose first line can't be read at all is
    // given the old fixed wait.
    Image polled;
    bool have_polled = false;
    if (have_box) {
        std::string last;
        const double until = clock() + 0.3;
        sleep(30);
        for (int look = 0;; ++look) {
            Image pic;
            std::string now;
            try {
                if (ui_.capture(box, pic) && pic.w > 0) { now = classify_menu_line(first_menu_line(pic)); polled = pic; have_polled = true; }
            } catch (...) {}
            if (now.empty() && look == 0) { sleep(90); break; }
            if (!now.empty() && now == last) break;
            last = now;
            if (clock() >= until) break;
            sleep(25);
        }
    } else {
        sleep(120);
    }
    lap("menu");

    std::vector<std::string> names, labels, uniq;
    std::vector<int> toggles;
    for (auto& i : items) {
        names.push_back(el_name(i));
        labels.push_back(menu_label(names.back()));
        int t = -1;
        try { t = i->toggle_state(); } catch (...) {}
        toggles.push_back(t);
        if (!in_vec(uniq, names.back())) uniq.push_back(names.back());
    }
    std::string shown;
    for (size_t k = 0; k < uniq.size(); ++k) shown += (k ? ", " : "") + quote(uniq[k]);

    MenuPick pick = pick_menu_item(labels, toggles, want, cfg_.restrict_menu_text, cfg_.unrestrict_menu_text);
    if (probe && !pick.state.empty()) {                // only looking: close the menu again, click nothing
        ui_.press(Key::Escape);
        o.ok = true;
        o.state = pick.state;
        o.action = "probe";
        return o;
    }
    if (pick.action == "click") {
        items[(size_t)pick.index]->click(false);
        sleep(100);
        lap("click");
        o.ok = true;
        o.state = pick.state;
        o.detail = "chose '" + names[(size_t)pick.index] + "'";
        o.action = "click";
        return o;
    }
    if (pick.action == "already") {
        ui_.press(Key::Escape);
        o.ok = true;
        o.state = pick.state;
        o.detail = std::string("already ") + (want == "dot" ? "dotted" : "undotted");
        o.action = "already";
        return o;
    }

    // Paltalk hides the Restrict / Remove Restrictions entry from other programs. Normally it is the entry
    // directly above "Bounce"; menus of people who can't be bounced (other admins) have no Bounce, so then
    // the first entry of the menu is used.
    std::string anchor_word = menu_label(cfg_.menu_anchor_text);
    int anchor = -1;
    for (size_t i = 0; i < labels.size(); ++i) if (labels[i] == anchor_word) { anchor = (int)i; break; }
    if (anchor < 0) {
        if (!have_box) {
            ui_.press(Key::Escape);
            o.detail = "couldn't find where the right-click menu is on the screen";
            o.action = "unreadable";
            return o;
        }
        return click_first_entry(box, want, probe, shown);
    }
    // The first entry of the menu is always Restrict / Remove Restrictions. Read from a picture of the whole menu, its own shape says
    // which - one short word or two long ones, measured against the height of its letters. That does not depend on what lies between it
    // and Bounce ("Mic Queue >" for somebody with a hand up, a separator line, another entry), so it is used whenever it is clear; the
    // row above Bounce is only read when it is not. (Reading the wrong row took somebody with a hand up for undotted while their dot
    // was still on - and the bot then said their dot had been removed.)
    if (have_box) {
        Image whole_menu;
        MenuLine first;
        try {
            if (have_polled) whole_menu = polled;
            else if (!ui_.capture(box, whole_menu)) whole_menu = Image();
            if (whole_menu.w > 0) first = first_menu_line(whole_menu);
        } catch (...) {}
        const std::string first_state = classify_menu_line(first);
        if (!first_state.empty()) {
            lap("read");
            return use_first_entry(box, first, first_state, want, probe);
        }
    }
    Rect r = items[(size_t)anchor]->rect();
    Rect row{r.left, r.top - r.height(), r.right, r.top};
    int top_limit = have_box ? box.top : row.top;
    // Somebody in the Mic Queue has a "Mic Queue >" entry between Restrict and Bounce. Its text is wider than "Restrict", so read as
    // the Restrict entry it looked like "Remove Restrictions" - and everybody who raised a hand was taken for restricted. An entry
    // with a sub-menu arrow is never Restrict / Remove Restrictions, so it is stepped over to the entry above.
    std::string state;
    try {
        const int x0 = r.left + (int)(r.width() * 0.15);
        const int x1 = r.left + (int)(r.width() * 0.86);    // the text, without the little arrow at the right
        const int xa = r.left + (int)(r.width() * 0.88);    // where the arrow is drawn
        const int x2 = r.left + (int)(r.width() * 0.98);
        for (int step = 0; step < 3; ++step) {
            if (row.top < top_limit) {                      // nothing (more) above Bounce: look at the picture instead
                if (!have_box) {
                    ui_.press(Key::Escape);
                    o.detail = "there is no entry above 'Bounce' in the menu";
                    o.action = "missing";
                    return o;
                }
                return click_first_entry(box, want, probe, shown);
            }
            Image whole;
            if (!ui_.capture(Rect{x0, row.top + 2, x2, row.bottom - 2}, whole) || whole.w <= 0) break;
            const double span = (double)std::max(1, x2 - x0);
            const int text_end = (int)(whole.w * (x1 - x0) / span);
            const int arrow_from = (int)(whole.w * (xa - x0) / span);
            if (has_ink(whole.crop(arrow_from, 0, whole.w, whole.h))) {   // "Mic Queue >": not the entry wanted
                row = Rect{row.left, row.top - r.height(), row.right, row.top};
                continue;
            }
            Image anchor_img;
            if (ui_.capture(Rect{x0, r.top + 2, x1, r.bottom - 2}, anchor_img))
                state = restrict_row_state(whole.crop(0, 0, text_end, whole.h), anchor_img, cfg_.restrict_width_ratio);
            break;
        }
    } catch (...) {
        state.clear();
    }
    o.state = state;
    if (state.empty()) {
        // Couldn't tell whether they're already restricted or not: clicking blind would be a coin flip between doing the
        // right thing and doing the exact opposite (toggling an already-correct state the wrong way). Safer to say so and
        // let the caller try again shortly than to risk silently undoing a dot while trying to make one, or the reverse.
        ui_.press(Key::Escape);
        o.detail = "couldn't tell whether they're already restricted - the entry above Bounce wasn't readable";
        o.action = "unreadable";
        return o;
    }
    if (probe) {
        ui_.press(Key::Escape);
        o.ok = true;
        o.action = ((want == "undot") == (state == "dotted")) ? "click" : "already";
        return o;
    }
    if ((want == "dot" && state == "dotted") || (want == "undot" && state == "clear")) {
        ui_.press(Key::Escape);
        o.ok = true;
        o.detail = std::string("already ") + (want == "dot" ? "dotted" : "undotted");
        o.action = "already";
        return o;
    }
    ui_.click_at((row.left + row.right) / 2, (row.top + row.bottom) / 2);
    sleep(100);
    lap("click");
    o.ok = true;
    o.detail = std::string("clicked ") + (state == "dotted" ? "Remove Restrictions" : "Restrict");
    o.action = "click";
    return o;
}

// ------------------------------------------------------------------ reports
void PaltalkRoom::dump_tree(const ElementPtr& el, int depth, int max_depth, int& budget,
                            std::vector<std::string>& lines, bool with_detail) {
    if (budget <= 0 || depth > max_depth) return;
    --budget;
    std::string pad((size_t)depth, ' ');
    try {
        std::string extra = with_detail ? el->detail() : "";
        lines.push_back(pad + el_type(el) + " " + quote(el_class(el)) + " " + quote(clip(el_name(el), 60)) + " " +
                        rect_text(el->rect()) + (extra.empty() ? "" : " " + extra));
    } catch (...) {
        lines.push_back(pad + "<unreadable>");
    }
    try {
        for (auto& ch : el->children()) dump_tree(ch, depth + 1, max_depth, budget, lines, with_detail);
    } catch (...) {}
}

// Saves what Paltalk's window looks like right now, so a failure can be diagnosed.
std::string PaltalkRoom::debug_dump(const ElementPtr& root, const std::string& note) {
    std::vector<std::string> lines{stamp() + "  " + note, ""};
    int budget = 900;
    try {
        lines.push_back("focused: " + ui_.focused());
        dump_tree(root, 0, 22, budget, lines, false);
        lines.push_back("");
        lines.push_back("-- Paltalk top-level windows --");
        for (Hwnd h : api_.top_windows()) {
            if (api_.win_pid(h) != pid_ || !api_.is_visible(h)) continue;
            auto el = ui_.element_from_hwnd(h);
            if (!el) continue;
            lines.push_back(el_type(el) + " " + quote(el_class(el)) + " " + quote(el_name(el)));
            try {
                for (auto& i : el->descendants("MenuItem"))
                    lines.push_back("    MenuItem " + quote(el_name(i)) + " checked=" + std::to_string(i->toggle_state()));
            } catch (...) {}
        }
    } catch (const std::exception& e) {
        lines.push_back(std::string("error: ") + e.what());
    }
    ensure_dir(logs_dir_);
    std::string name = now_stamp("dot_debug_%Y%m%d_%H%M%S.txt");
    if (!write_file(path_join(logs_dir_, name), join(lines, "\n"))) return "";
    return "details saved to logs\\" + name;
}

}  // namespace pal
