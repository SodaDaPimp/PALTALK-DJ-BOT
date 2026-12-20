#include "dj_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <set>
#include <sstream>

namespace dj {

namespace {
const char* const CREATOR = "SodaDaPimp";       // the program's creator: an admin in every copy

// A part of a line in bold letters (only when bold is on - see Bot::say). The markers never reach the room.
const char BOLD_ON = '\x01', BOLD_OFF = '\x02';
std::string b(const std::string& s) { return s.empty() ? s : std::string(1, BOLD_ON) + s + BOLD_OFF; }
std::string unmark(std::string s) {
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == BOLD_ON || c == BOLD_OFF; }), s.end());
    return s;
}

// A line made from a template (the song line, the VIP greeting) with its label marked for bold: the template's words before
// the first {...}, up to and with the first ':' or '!' - "Now playing:", "VIP IN THE BUILDING!". Nothing when the template
// starts with a {...}.
std::string mark_front(const std::string& tpl, const std::string& line) {
    std::string head = tpl.substr(0, std::min(tpl.size(), tpl.find('{')));
    const size_t stop = head.find_first_of(":!");
    if (stop != std::string::npos) head.resize(stop + 1);
    head = pal::trim(head);
    const bool words = std::any_of(head.begin(), head.end(), [](char c) { return std::isalnum((unsigned char)c) != 0; });
    if (!words || line.compare(0, head.size(), head) != 0) return line;
    return b(head) + line.substr(head.size());
}

std::string strip_at(std::string s) {
    s = pal::trim(s);
    while (!s.empty() && s[0] == '@') s = pal::trim(s.substr(1));
    return s;
}

// The text between <name> and </name> in one of VirtualDJ's #EXTVDJ lines ("" when it isn't there).
std::string tag(const std::string& line, const std::string& name) {
    const std::string open = "<" + name + ">", close = "</" + name + ">";
    const size_t a = line.find(open);
    if (a == std::string::npos) return "";
    const size_t from = a + open.size();
    const size_t b = line.find(close, from);
    if (b == std::string::npos) return "";
    return pal::trim(xml_text(line.substr(from, b - from)));
}

std::vector<std::string> raw_lines(std::string text) {
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        text.erase(0, 3);
    std::vector<std::string> out;
    std::string line;
    std::istringstream in(text);
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    return out;
}

bool is_clock(const std::string& s) {           // "08:37" / "8:37" / "08:37:12"
    if (s.size() < 4 || s.size() > 8) return false;
    int colons = 0;
    for (char c : s) {
        if (c == ':') ++colons;
        else if (c < '0' || c > '9') return false;
    }
    return colons >= 1 && colons <= 2 && s[0] != ':' && s.back() != ':';
}

// Only the letters and digits, small: "E - 40 My Shit Bang" and "E-40 My Shit Bang" both give "e40myshitbang".
std::string letters_only(const std::string& s) {
    std::string out;
    for (char c : pal::casefold(s)) if ((unsigned char)c >= 0x80 || std::isalnum((unsigned char)c)) out += c;
    return out;
}

// A nickname squeezed for look-alikes: small letters and digits, with 0 = o, 1 / l / | / ! = i, 3 = e, 4 / @ = a, 5 / $ = s,
// 7 = t ("B0b_x" and "bob x" both give "bobx"). Fancy letters count as the plain ones.
std::string loose(const std::string& s) {
    std::string out;
    for (char c : pal::lower_ascii(pal::plain_letters(s))) {
        switch (c) {
            case '0': out += 'o'; break;
            case '1': case 'l': case '|': case '!': out += 'i'; break;
            case '3': out += 'e'; break;
            case '4': case '@': out += 'a'; break;
            case '5': case '$': out += 's'; break;
            case '7': out += 't'; break;
            default:
                if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out += c;
        }
    }
    return out;
}

// A sentence's end: a full stop, unless it has one already ("Still D.R.E.").
std::string dot(const std::string& s) {
    return !s.empty() && (s.back() == '.' || s.back() == '!' || s.back() == '?') ? s : s + ".";
}

std::string ago_text(double secs) {
    const int m = (int)std::lround(secs / 60.0);
    if (m < 1) return "less than a minute ago";
    return std::to_string(m) + (m == 1 ? " minute ago" : " minutes ago");
}
}  // namespace

// ------------------------------------------------------------------ reading VirtualDJ's history
std::string xml_text(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        const size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 10) { out += s[i]; continue; }
        const std::string ent = s.substr(i + 1, semi - i - 1);
        std::string rep;
        if (ent == "amp") rep = "&";
        else if (ent == "lt") rep = "<";
        else if (ent == "gt") rep = ">";
        else if (ent == "quot") rep = "\"";
        else if (ent == "apos") rep = "'";
        else if (ent.size() > 1 && ent[0] == '#') {
            const bool hex = ent[1] == 'x' || ent[1] == 'X';
            char* end = nullptr;
            const long cp = std::strtol(ent.c_str() + (hex ? 2 : 1), &end, hex ? 16 : 10);
            if (end && *end == '\0' && cp > 0 && cp < 0x110000) rep = pal::to_utf8((char32_t)cp);
        }
        if (rep.empty()) { out += s[i]; continue; }
        out += rep;
        i = semi;
    }
    return out;
}

std::string file_stem(const std::string& path) {
    size_t slash = path.find_last_of("\\/");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0 && name.size() - dot <= 6) name.resize(dot);
    for (char& c : name) if (c == '_') c = ' ';
    return pal::collapse_ws(name);
}

std::string length_text(double seconds) {
    if (!(seconds > 0)) return "";
    const long s = std::lround(seconds);
    char buf[32];
    if (s >= 3600) std::snprintf(buf, sizeof buf, "%ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
    else std::snprintf(buf, sizeof buf, "%ld:%02ld", s / 60, s % 60);
    return buf;
}

std::string cut_utf8(const std::string& s, size_t bytes) {
    if (s.size() <= bytes) return s;
    size_t n = bytes;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

std::string Track::song() const {
    std::string s;
    // A file without tags: VirtualDJ makes up an artist and a title by cutting its name in two ("E-40 My Shit Bang.mp3" gives
    // "E" and "40 My Shit Bang"). When the two are only the name again, the name itself is posted.
    const bool made_up = !path.empty() && !title.empty() && letters_only(artist + title) == letters_only(file_stem(path));
    if (!title.empty() && !made_up) {
        s = artist.empty() ? title : artist + " - " + title;
        if (!remix.empty() && pal::casefold(title).find(pal::casefold(remix)) == std::string::npos) s += " (" + remix + ")";
    } else if (!path.empty()) {
        s = file_stem(path);
    }
    if (pal::trim(s).empty()) s = list_line;
    return pal::collapse_ws(s);
}

std::string Track::key() const {
    if (!path.empty()) return pal::casefold(path) + "|" + std::to_string(played_at);
    return pal::casefold(list_line) + "|" + clock;
}

std::string Track::same_song() const { return path.empty() ? pal::norm(song()) : pal::casefold(path); }

std::vector<Track> parse_m3u(const std::string& text) {
    std::vector<Track> out;
    Track next;
    bool have_info = false;
    for (std::string line : raw_lines(text)) {
        line = pal::trim(line);
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (pal::starts_with(line, "#EXTVDJ:")) {
                next = Track{};
                next.clock = tag(line, "time");
                next.played_at = std::atoll(tag(line, "lastplaytime").c_str());
                next.artist = tag(line, "artist");
                next.title = tag(line, "title");
                next.remix = tag(line, "remix");
                next.length = std::atof(tag(line, "songlength").c_str());
                have_info = true;
            }
            continue;                                   // #EXTM3U, #EXTINF and the like
        }
        Track t = have_info ? next : Track{};
        t.path = line;
        out.push_back(t);
        next = Track{};
        have_info = false;
    }
    return out;
}

std::vector<Track> parse_tracklist(const std::string& text) {
    std::vector<Track> out;
    for (std::string line : raw_lines(text)) {
        line = pal::trim(line);
        if (line.empty() || pal::starts_with(line, "VirtualDJ History") || line.find_first_not_of("-=_ ") == std::string::npos) continue;
        Track t;
        const size_t sep = line.find(" : ");
        if (sep != std::string::npos && is_clock(pal::trim(line.substr(0, sep)))) {
            t.clock = pal::trim(line.substr(0, sep));
            t.list_line = pal::trim(line.substr(sep + 3));
        } else {
            t.list_line = line;
        }
        // No artist: VirtualDJ writes " - Party Intro" (seen 2026-12-19). No title: "Artist - ".
        while (pal::starts_with(t.list_line, "- ") || t.list_line == "-") t.list_line = pal::trim(t.list_line.substr(1));
        while (t.list_line.size() >= 2 && t.list_line.compare(t.list_line.size() - 2, 2, " -") == 0)
            t.list_line = pal::trim(t.list_line.substr(0, t.list_line.size() - 2));
        if (!t.list_line.empty()) out.push_back(t);
    }
    return out;
}

// ------------------------------------------------------------------ requests
std::vector<std::string> song_words(const std::string& s) {
    static const std::set<std::string> filler = {"the", "a", "an", "feat", "ft", "featuring", "and", "x", "vs", "by", "official",
                                                 "video", "audio", "lyrics", "lyric", "hd", "mp3", "explicit", "clean", "music"};
    std::vector<std::string> out;
    std::string w;
    auto flush = [&]() {
        if (!w.empty() && !filler.count(w) && std::find(out.begin(), out.end(), w) == out.end()) out.push_back(w);
        w.clear();
    };
    for (char c : pal::casefold(s)) {
        if (c == '\'') continue;                          // (don't = dont)
        if ((unsigned char)c >= 0x80 || std::isalnum((unsigned char)c)) w += c;
        else flush();
    }
    flush();
    return out;
}

bool same_request(const std::string& a, const std::string& b) {
    std::vector<std::string> wa = song_words(a), wb = song_words(b);
    if (wa.empty() || wb.empty()) return false;
    if (wa.size() > wb.size()) std::swap(wa, wb);
    bool all = true;
    for (const auto& w : wa) all = all && std::find(wb.begin(), wb.end(), w) != wb.end();
    if (all && (wa.size() >= 2 || wb.size() == 1)) return true;
    std::string la, lb;                                   // "e40 my shit bang" in "E-40 My Shit Bang"
    for (const auto& w : wa) la += w;
    for (const auto& w : wb) lb += w;
    if (la.size() > lb.size()) std::swap(la, lb);
    return la.size() >= 8 && lb.find(la) != std::string::npos;
}

// ------------------------------------------------------------------ the decks (the DJ Bot's VirtualDJ plugin)
std::string local_clock(long long unix_seconds) {
    std::time_t t = (std::time_t)unix_seconds;
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof buf, "%H:%M", &tm);
    return buf;
}

DeckLook parse_decks(const std::string& text) {
    DeckLook L;
    std::map<std::string, std::string> kv;
    bool first = true;
    for (const std::string& line : raw_lines(text)) {
        if (first) {
            if (!pal::starts_with(line, "djbot_nowplaying")) return L;
            first = false;
            continue;
        }
        if (pal::starts_with(line, "r=")) {               // an answer to an order: r=<number>|<status>|<details>
            const size_t a = line.find('|', 2);
            if (a == std::string::npos) continue;
            const size_t b = line.find('|', a + 1);
            OrderAnswer ans;
            ans.id = std::atoll(line.c_str() + 2);
            ans.status = line.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
            ans.detail = b == std::string::npos ? "" : line.substr(b + 1);
            if (ans.id > 0) L.answers.push_back(ans);
            continue;
        }
        const size_t eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    if (first || !kv.count("end")) { L.answers.clear(); return L; }   // (not the plugin's file, or only half of it)
    auto get = [&](const std::string& k) { auto it = kv.find(k); return it == kv.end() ? std::string() : it->second; };
    L.ok = true;
    L.written_at = std::atoll(get("written").c_str());
    L.closed = get("closed") == "1";
    L.plugin = get("plugin");
    L.orders = get("orders") == "1";
    std::vector<std::string> seen;                       // (what each deck answered, to spot echoes)
    for (int d = 1; d <= 8; ++d) {
        const std::string k = "d" + std::to_string(d) + ".";
        auto has = [&](const char* n) { return kv.count(k + n) > 0; };
        auto num = [&](const char* n, double none) { return has(n) ? std::atof(get(k + n).c_str()) : none; };
        if (!has("loaded") && !has("loaded_hr") && !has("title") && !has("path")) continue;
        // A deck VirtualDJ's layout doesn't have (deck 3 and 4 with two decks on screen) answers for the deck the plugin
        // sits on: the same song at the very same spot. Such an echo of an earlier deck is left out.
        const std::string answers = get(k + "loaded") + "|" + get(k + "audible") + "|" + get(k + "pos") + "|" + get(k + "len") +
                                    "|" + get(k + "title") + "|" + get(k + "path");
        if (num("loaded", 0) >= 0.5 && std::find(seen.begin(), seen.end(), answers) != seen.end()) continue;
        seen.push_back(answers);
        Deck dk;
        dk.number = d;
        dk.track.path = pal::trim(get(k + "path"));
        dk.track.title = pal::trim(get(k + "title"));
        dk.track.artist = pal::trim(get(k + "artist"));
        dk.track.remix = pal::trim(get(k + "remix"));
        dk.track.length = num("len", 0);
        dk.track.deck = d;
        const double pos = num("pos", -1);                // (VirtualDJ gives how far into the song, 0 to 1)
        dk.position = pos >= 0 && dk.track.length > 0 ? pos * dk.track.length : -1;
        dk.loaded = has("loaded") ? num("loaded", 0) >= 0.5 : (!dk.track.path.empty() || !dk.track.title.empty());
        dk.audible = num("audible", 0) >= 0.5;
        L.decks.push_back(dk);
    }
    return L;
}

Track OnAir::as_played(const Seen& s) const {
    Track t = s.track;
    t.played_at = s.started;
    t.clock = local_clock(s.started);
    return t;
}

bool OnAir::decks(const DeckLook& look) {
    const double now = clock_();
    const long long wall = wall_();
    const bool first = !live_;
    if (!live_) { live_ = true; live_since_ = wall; }
    std::set<int> heard;
    for (const Deck& d : look.decks) {
        if (!d.loaded || !d.audible) continue;
        const std::string song = d.track.same_song();
        if (song.empty() || pal::trim(d.track.song()).empty()) continue;
        heard.insert(d.number);
        Seen& s = seen_[d.number];
        if (s.song == song) continue;
        s.song = song;
        s.track = d.track;
        s.track.deck = d.number;
        // A song already heard when the decks are first read has been on air as long as it has played.
        const double into = first && d.position > 0 ? d.position : 0;
        s.since = now - std::min(into, ON_AIR_SECONDS);
        s.started = wall - (long long)into;
    }
    for (auto it = seen_.begin(); it != seen_.end();) it = heard.count(it->first) ? std::next(it) : seen_.erase(it);
    const double need = seen_.size() == 1 ? ALONE_SECONDS : ON_AIR_SECONDS;      // (by itself: a start, a cut, a mix ended)
    const Seen* best = nullptr;
    for (const auto& kv : seen_)
        if (now - kv.second.since >= need - 1e-6 && (!best || kv.second.since > best->since)) best = &kv.second;
    if (!best) return false;
    if (!live_tracks_.empty() && live_tracks_.back().same_song() == best->song) return false;     // (still the same song)
    for (const Track& l : live_tracks_)              // (back to a song that never stopped - a tease pulled back: no new play)
        if (l.same_song() == best->song && l.played_at == best->started) return false;
    live_tracks_.push_back(as_played(*best));
    if (live_tracks_.size() > 300) live_tracks_.erase(live_tracks_.begin());
    rebuild();
    return true;
}

void OnAir::decks_gone() {
    if (!live_) return;
    live_ = false;
    seen_.clear();
    rebuild();
}

bool OnAir::on_air(const Track& t) const {
    if (!live_) return false;
    const std::string song = t.same_song();
    for (const auto& kv : seen_) if (kv.second.song == song) return true;
    return false;
}

bool OnAir::heard_now(Track& out) const {
    const Seen* best = nullptr;
    for (const auto& kv : seen_) if (!best || kv.second.since > best->since) best = &kv.second;
    if (!live_ || !best) return false;
    out = as_played(*best);
    return true;
}

void OnAir::adopt(const Track& t) {
    if (!live_tracks_.empty() && live_tracks_.back().same_song() == t.same_song()) return;
    live_tracks_.push_back(t);
    rebuild();
}

void OnAir::rebuild() {
    songs_.clear();
    for (const Track& h : hist_) {
        if (live_ && h.played_at > 0 && h.played_at >= live_since_ - 30) continue;   // (the decks had it first)
        bool twice = false;                                                          // (the decks showed this same play)
        for (const Track& l : live_tracks_)
            if (h.played_at > 0 && l.same_song() == h.same_song() && std::llabs(h.played_at - l.played_at) < 900) { twice = true; break; }
        if (!twice) songs_.push_back(h);
    }
    songs_.insert(songs_.end(), live_tracks_.begin(), live_tracks_.end());
    std::stable_sort(songs_.begin(), songs_.end(), [](const Track& a, const Track& b) { return a.played_at < b.played_at; });
    ++version_;
}

// ------------------------------------------------------------------ the bot
Bot::Bot(pal::Room& room, std::function<double()> clock, std::function<long long()> wall, LogFn log)
    : room_(room), clock_(std::move(clock)), wall_(std::move(wall)), log_(std::move(log)) {
    if (!log_) log_ = [](const std::string&, const std::string&) {};
}

bool Bot::is_admin(const std::string& nickname) const {
    const std::string k = pal::norm(strip_at(nickname));
    if (k.empty()) return false;
    if (k == pal::norm(CREATOR)) return true;
    for (const std::string& a : cfg.admins) if (pal::norm(strip_at(a)) == k) return true;
    return false;
}

bool Bot::is_vip(const std::string& nickname) const {
    const std::string k = pal::norm(strip_at(nickname));
    if (k.empty()) return false;
    for (const std::string& a : cfg.vips) if (pal::norm(strip_at(a)) == k) return true;
    return false;
}

bool Bot::own_command(const std::string& sender, const std::string& message, pal::Command& out) {
    const std::string m = pal::trim(message);
    if (m.size() < 2 || m[0] != '!' || pal::trim(sender).empty()) return false;
    size_t end = 1;
    while (end < m.size() && m[end] != ' ' && m[end] != '\t') ++end;
    const std::string verb = pal::lower_ascii(m.substr(1, end - 1));
    static const std::set<std::string> mine = {
        "song", "np", "nowplaying", "last", "lastsongs", "played", "djhelp", "djcommands", "dj",
        "request", "req", "requests", "queue", "myreq", "myrequests", "cancelreq",
        "airhorn", "hype", "djhype", "rewind", "shoutout",
        "autoload", "mixnow", "skipreq", "clearreq", "announce", "dot", "undot"};
    if (!mine.count(verb)) return false;
    const std::string args = pal::trim(m.substr(end));
    const size_t most = verb == "request" || verb == "req" ? 200 : verb == "shoutout" || verb == "dot" || verb == "undot" ? 40 : 30;
    if (pal::char_count(args) > most) return false;
    out = pal::Command{pal::trim(sender), verb, args};
    return true;
}

std::string Bot::line_for(const Track& t, bool marked) const {
    const std::string song = t.song();
    std::map<std::string, std::string> v;
    v["song"] = song;
    v["artist"] = t.artist.empty() ? song : t.artist;
    v["title"] = t.title.empty() ? song : t.title;
    v["length"] = length_text(t.length);
    v["time"] = t.clock;
    std::string tpl = pal::trim(cfg.line).empty() ? Config{}.line : cfg.line;
    for (const char* alias : {"%TRACK%", "%track%", "%SONG%", "%song%"}) {          // (the other DJ bots' way of writing it)
        size_t at;
        while ((at = tpl.find(alias)) != std::string::npos) tpl.replace(at, std::string(alias).size(), "{song}");
    }
    std::string s = pal::render(tpl, v);
    for (const char* empty : {"[]", "()", "[ ]", "( )"}) {
        size_t at;
        while ((at = s.find(empty)) != std::string::npos) s.erase(at, std::string(empty).size());
    }
    s = pal::collapse_ws(s);
    return marked ? mark_front(tpl, s) : s;
}

bool Bot::still_playing(const Track& t) const {
    if (onair && onair->live()) return onair->on_air(t);
    if (t.played_at <= 0) return true;                  // (when isn't known: take it as playing)
    const double age = (double)(wall_() - t.played_at);
    const double most = t.length > 0 ? t.length + 30 : 360;
    return age > -120 && age < most;
}

std::vector<Track> Bot::recent(size_t n) const {
    std::vector<Track> out;
    for (size_t i = tracks_.size(); i > 0 && out.size() < n; --i) out.push_back(tracks_[i - 1]);
    return out;
}

void Bot::history(const std::vector<Track>& tracks, bool ok, const std::string& why) {
    if (!ok) {
        if (why != source_problem_) log_("Can't read VirtualDJ's history: " + why, "warn");
        source_problem_ = why;
        return;
    }
    if (!source_problem_.empty()) { log_("VirtualDJ's history can be read again.", "info"); source_problem_.clear(); }
    if (tracks.empty()) { first_look_ = false; return; }          // (a new, still empty history keeps the last song shown)
    const Track newest = tracks.back();
    tracks_ = tracks;
    if (first_look_) {
        first_look_ = false;
        last_key_ = newest.key();
        log_("VirtualDJ has played " + std::to_string(tracks.size()) + (tracks.size() == 1 ? " song" : " songs") +
             " so far, the newest " + newest.song() + (newest.clock.empty() ? "" : " (" + newest.clock + ")") + ".", "info");
        if (!cfg.auto_post || !cfg.post_on_connect) return;
        if (still_playing(newest)) queue(newest, "still playing");
        else log_("Not posted: " + newest.song() + " was played " + (newest.clock.empty() ? "a while ago" : "at " + newest.clock) +
                  " and has most likely finished. The next song will be posted.", "info");
        return;
    }
    if (newest.key() == last_key_) return;
    last_key_ = newest.key();
    if (!still_playing(newest)) return;                // (an older song VirtualDJ logged late)
    log_("VirtualDJ is playing: " + newest.song() + (newest.length > 0 ? " [" + length_text(newest.length) + "]" : "") +
         (newest.deck > 0 ? " - on deck " + std::to_string(newest.deck) : ""), "info");
    // A request it brings on: taken off the queue, and the post says who asked for it.
    const std::string stem = newest.path.empty() ? "" : file_stem(newest.path);
    auto is_it = [&](const std::string& s) { return same_request(s, newest.song()) || (!stem.empty() && same_request(s, stem)); };
    std::string asked;
    for (auto it = loaded_.begin(); it != loaded_.end() && asked.empty(); ++it)
        if (is_it(it->first)) { asked = it->second; loaded_.erase(it); break; }
    for (size_t i = 0; i < requests_.size() && asked.empty(); ++i) {
        if (!is_it(requests_[i].song)) continue;
        asked = requests_[i].who;
        log_(asked + "'s request (" + requests_[i].song + ") is playing - taken off the queue.", "info");
        requests_.erase(requests_.begin() + (long)i);
        changed_queue();
    }
    if (!asked.empty()) {
        if (requested_by_.size() > 50) requested_by_.clear();
        requested_by_[newest.same_song()] = asked;
    }
    if (paused_) { log_("(The DJ Bot is paused - not posted.)", "info"); return; }
    if (!cfg.auto_post) { log_("(Posting every new song is off - not posted.)", "info"); return; }
    queue(newest, "");
}

void Bot::queue(const Track& t, const std::string& why) {
    const double now = clock_();
    auto it = posted_at_.find(t.same_song());
    if (cfg.repeat_minutes > 0 && it != posted_at_.end() && now - it->second < cfg.repeat_minutes * 60.0) {
        log_("Not posted again: " + t.song() + " was posted " + ago_text(now - it->second) + ".", "info");
        return;
    }
    if (pending_) log_("Skipped " + waiting_.song() + " - a newer song came before it was posted.", "info");
    waiting_ = t;
    pending_ = true;
    tick();
    if (pending_) {
        const int left = (int)std::ceil(cfg.gap_seconds - (now - last_post_at_));
        log_("Posting " + t.song() + " in " + std::to_string(std::max(1, left)) + " s (the gap between song posts)" +
             (why.empty() ? "." : " - " + why + "."), "info");
    }
}

void Bot::tick() {
    check_orders();
    if (!pending_) return;
    if (!cfg.auto_post || paused_) { pending_ = false; return; }
    if (clock_() - last_post_at_ < cfg.gap_seconds) return;
    pending_ = false;
    post_track(waiting_);
}

bool Bot::post_now() {
    Track t;
    if (onair && onair->heard_now(t)) {               // the song heard right now, even if it came on a moment ago
        onair->adopt(t);
        tracks_ = onair->songs();
        last_key_ = tracks_.back().key();
    } else if (!tracks_.empty()) {
        t = tracks_.back();
        if (!still_playing(t)) {                         // nothing on air: said the way !np says it, not as "Now playing"
            say(b("Last played:") + " " + t.song() + (t.clock.empty() ? "" : " (at " + t.clock + ")") + ".");
            last_post_at_ = clock_();
            return true;
        }
    } else {
        return false;
    }
    pending_ = false;
    post_track(t);
    return true;
}

void Bot::post_track(const Track& t) {
    const double now = clock_();
    auto by = requested_by_.find(t.same_song());
    say(line_for(t, true) + (by == requested_by_.end() ? "" : " - requested by " + by->second));
    last_post_at_ = now;
    posted_at_[t.same_song()] = now;
    ++posted_;
    last_posted_ = t.song();
}

void Bot::set_paused(bool p, const std::string& by) {
    if (paused_ == p) return;
    paused_ = p;
    if (p) pending_ = false;
    log_(std::string(p ? "The DJ Bot is paused" : "The DJ Bot is running again") + (by.empty() ? "." : " (" + by + ")."), "info");
}

void Bot::handle(const pal::Command& c) {
    const std::string v = pal::lower_ascii(c.cmd);
    const std::string who = c.sender;
    const std::string arg = pal::trim(c.target);
    const std::string me = pal::norm(strip_at(who));
    const bool admin = is_admin(who);
    // !hype can be another bot's too (a room reaction, for everybody): the DJ Bot's - the soundboard - is only for VIPs and admins.
    if (v == "hype" && !admin && !is_vip(who)) { log_("(!hype from " + who + " is left to the room's other bots: not a VIP or an admin.)", "info"); return; }
    if (v == "dot" || v == "undot") {
        if (!cfg.dot_commands) { log_("(!" + v + " is switched off in the DJ Bot - left to the room's other bots.)", "info"); return; }
        if (!admin) { tell(who, "only the room's admins can use !" + v + ".", "dotadmin:" + me); return; }
        dot_command(who, v == "dot", arg);
        return;
    }
    if (v == "dj") {
        const std::string a = pal::lower_ascii(arg);
        if (a.empty() || a == "status") {
            tell(who, std::string("posting every new song is ") + (cfg.auto_post ? "ON" : "OFF") + ", the bot is " +
                      (paused_ ? "PAUSED" : "running") + ", " + std::to_string(requests_.size()) +
                      (requests_.size() == 1 ? " request" : " requests") + " in the queue.", "dj");
            return;
        }
        if (a == "on" || a == "off" || a == "pause" || a == "resume") {
            if (!admin) { tell(who, "only the room's admins can use !dj " + a + ".", "djadmin:" + me); return; }
            if (a == "pause" || a == "resume") {
                const bool p = a == "pause";
                if (paused_ == p) { tell(who, std::string("the DJ Bot is already ") + (p ? "paused." : "running.")); return; }
                set_paused(p, who);
                tell(who, p ? "the DJ Bot is paused - nothing is posted by itself and only admins are answered. !dj resume starts it again."
                            : "the DJ Bot is running again.");
                return;
            }
            const bool on = a == "on";
            if (cfg.auto_post == on) { tell(who, std::string("posting every new song is already ") + (on ? "ON." : "OFF.")); return; }
            cfg.auto_post = on;
            if (!on) pending_ = false;
            log_(who + (on ? " turned posting every new song ON." : " turned posting every new song OFF."), "info");
            if (settings_changed) settings_changed();
            tell(who, on ? "posting every new song is ON." : "posting every new song is OFF (!np still works).");
            return;
        }
        tell(who, "use !dj on / off (posting every song) or !dj pause / resume (admins), or !dj to see how it is.", "dj");
        return;
    }
    if (paused_ && !admin) { tell(who, "the DJ Bot is paused right now.", "paused:" + me); return; }
    const bool help = v == "djhelp" || v == "djcommands";
    if (help) {
        tell(who, "DJ Bot: !np = the song now, !last = the one before, !lastsongs, !request Artist - Title, !requests = the queue, "
                  "!myreq, !cancelreq [all]. VIPs: !airhorn !hype !rewind !shoutout name. Admins: !autoload !mixnow !skipreq "
                  "!clearreq !announce, !dj on/off/pause/resume" + std::string(cfg.dot_commands ? ", !dot @name, !undot @name." : "."), "help");
        return;
    }
    static const std::set<std::string> admin_only = {"autoload", "mixnow", "skipreq", "clearreq", "announce"};
    if (admin_only.count(v)) {
        if (!admin) { tell(who, "only the room's admins can use !" + v + ".", "admin:" + me); return; }
        if (v == "autoload") { autoload(who); return; }
        if (v == "mixnow") { mix_now(who); return; }
        if (v == "announce") {
            if (!post_now()) tell(who, "nothing has played in VirtualDJ yet.", "announce");
            return;
        }
        if (requests_.empty()) { tell(who, "the request queue is empty.", "q:" + me); return; }
        if (v == "skipreq") {
            const Request r = requests_.front();
            requests_.erase(requests_.begin());
            changed_queue();
            log_(who + " skipped " + r.song + " (" + r.who + "'s request).", "info");
            tell(who, "skipped " + r.song + " (" + r.who + "'s request)." +
                      (requests_.empty() ? " The queue is empty now." : " Next up: " + requests_.front().song + "."));
            return;
        }
        const size_t n = requests_.size();
        requests_.clear();
        changed_queue();
        log_(who + " cleared the request queue (" + std::to_string(n) + (n == 1 ? " request)." : " requests)."), "info");
        tell(who, "cleared the request queue (" + std::to_string(n) + (n == 1 ? " request)." : " requests)."));
        return;
    }
    if (v == "airhorn" || v == "hype" || v == "djhype" || v == "rewind" || v == "shoutout") { soundboard(who, v, arg); return; }
    if (!cfg.commands && !admin) { tell(who, "the DJ Bot's room commands are switched off in this room.", "off"); return; }
    if (v == "song" || v == "np" || v == "nowplaying") {
        if (tracks_.empty()) { tell(who, "nothing has played in VirtualDJ yet.", "song"); return; }
        const Track t = tracks_.back();
        if (still_playing(t)) tell(who, line_for(t, true), "song");
        else tell(who, "the last song played was " + t.song() + (t.clock.empty() ? "" : " (at " + t.clock + ")") + ".", "song");
        return;
    }
    if (v == "last") {
        if (tracks_.empty()) { tell(who, "nothing has played in VirtualDJ yet.", "lastone"); return; }
        const bool playing = still_playing(tracks_.back());
        if (playing && tracks_.size() < 2) { tell(who, "there's no song before this one yet.", "lastone"); return; }
        const Track& t = playing ? tracks_[tracks_.size() - 2] : tracks_.back();
        tell(who, std::string(playing ? "the song before this one was " : "the last song played was ") + t.song() +
                  (t.clock.empty() ? "" : " (at " + t.clock + ")") + ".", "lastone");
        return;
    }
    if (v == "lastsongs" || v == "played") {
        if (tracks_.empty()) { tell(who, "nothing has played in VirtualDJ yet.", "last"); return; }
        std::vector<Track> r = recent(5);
        std::string text;
        while (!r.empty()) {
            text = r.size() == 1 ? "the last song: " : "the last " + std::to_string(r.size()) + " songs: ";
            for (size_t i = 0; i < r.size(); ++i) text += (i ? ", " : "") + std::to_string(i + 1) + ". " + r[i].song();
            if (text.size() + who.size() + 2 <= MAX_LINE_BYTES) break;
            r.pop_back();
        }
        tell(who, cut_utf8(text, MAX_LINE_BYTES - std::min(MAX_LINE_BYTES / 2, who.size() + 2)), "last");
        return;
    }
    if (v == "request" || v == "req") { request(who, arg); return; }
    if (v == "requests" || v == "queue") {
        if (requests_.empty()) { tell(who, "the request queue is empty - !request Artist - Title asks for a song.", "queue"); return; }
        tell(who, request_list(0, 4), "queue");
        return;
    }
    if (v == "myreq" || v == "myrequests") {
        std::string text;
        int n = 0;
        for (size_t i = 0; i < requests_.size(); ++i)
            if (pal::norm(strip_at(requests_[i].who)) == me) text += std::string(n++ ? ", " : "") + "#" + std::to_string(i + 1) + " " + requests_[i].song;
        if (!n) tell(who, "you have no requests in the queue - !request Artist - Title asks for a song.", "my:" + me);
        else tell(who, dot(cut_utf8("your " + std::string(n == 1 ? "request: " : "requests: ") + text, MAX_LINE_BYTES - 40)), "my:" + me);
        return;
    }
    if (v == "cancelreq") {
        std::vector<size_t> mine;
        for (size_t i = 0; i < requests_.size(); ++i) if (pal::norm(strip_at(requests_[i].who)) == me) mine.push_back(i);
        if (mine.empty()) { tell(who, "you have no requests in the queue to take back.", "cancel:" + me); return; }
        if (pal::lower_ascii(arg) == "all") {
            for (size_t k = mine.size(); k > 0; --k) requests_.erase(requests_.begin() + (long)mine[k - 1]);
            changed_queue();
            log_(who + " took back all their requests (" + std::to_string(mine.size()) + ").", "info");
            tell(who, mine.size() == 1 ? "took back your request." : "took back your " + std::to_string(mine.size()) + " requests.", "cancel:" + me);
            return;
        }
        const Request r = requests_[mine.back()];
        requests_.erase(requests_.begin() + (long)mine.back());
        changed_queue();
        log_(who + " took back their request: " + r.song + ".", "info");
        tell(who, "took back " + dot(r.song) + (mine.size() > 1 ? " (!cancelreq all takes back the rest.)" : ""), "cancel:" + me);
        return;
    }
}

// ------------------------------------------------------------------ requests
void Bot::request(const std::string& who, const std::string& raw) {
    const bool admin = is_admin(who);
    const std::string me = pal::norm(strip_at(who));
    const std::string key = "req:" + me;
    if (!cfg.requests) { tell(who, "requests are switched off right now.", key); return; }
    std::string song = pal::collapse_ws(raw);
    while (!song.empty() && (song.front() == '"' || song.front() == '\'')) song.erase(0, 1);
    while (!song.empty() && (song.back() == '"' || song.back() == '\'')) song.pop_back();
    song = pal::trim(song);
    if (song_words(song).empty()) { tell(who, "say which song: !request Artist - Title", key); return; }
    if (pal::char_count(song) > MAX_REQUEST_CHARS) {
        const std::u32string u = pal::to_u32(song);
        song = pal::trim(pal::to_utf8(u.substr(0, MAX_REQUEST_CHARS)));
    }
    for (size_t i = 0; i < requests_.size(); ++i)
        if (same_request(requests_[i].song, song)) {
            tell(who, requests_[i].song + " is already in the queue (#" + std::to_string(i + 1) + ", " +
                      (pal::norm(strip_at(requests_[i].who)) == me ? "your request" : requests_[i].who + " asked for it") + ").", key);
            return;
        }
    if (!admin && cfg.replay_minutes > 0) {
        const long long now = wall_();
        for (size_t i = tracks_.size(); i > 0; --i) {
            const Track& t = tracks_[i - 1];
            const bool newest = i == tracks_.size();
            if (t.played_at <= 0 && !newest) continue;
            const long long age = t.played_at > 0 ? now - t.played_at : 0;
            if (age > cfg.replay_minutes * 60LL) continue;
            const std::string stem = t.path.empty() ? "" : file_stem(t.path);
            if (!same_request(t.song(), song) && (stem.empty() || !same_request(stem, song))) continue;
            if (newest && still_playing(t)) { tell(who, t.song() + " is playing right now!", key); return; }
            const int ago = std::max(1, (int)(age / 60)), wait = std::max(1, cfg.replay_minutes - (int)(age / 60));
            tell(who, t.song() + " was played " + std::to_string(ago) + (ago == 1 ? " minute" : " minutes") + " ago - ask for it again in " +
                      std::to_string(wait) + (wait == 1 ? " minute." : " minutes."), key);
            return;
        }
    }
    if (!admin && cfg.max_requests > 0) {
        int mine = 0;
        for (const Request& r : requests_) if (pal::norm(strip_at(r.who)) == me) ++mine;
        if (mine >= cfg.max_requests) {
            tell(who, "you have " + std::to_string(mine) + (mine == 1 ? " request" : " requests") + " in the queue already (" +
                      std::to_string(cfg.max_requests) + " each). !cancelreq takes one back.", key);
            return;
        }
    }
    if (requests_.size() >= MAX_QUEUE) { tell(who, "the request queue is full - ask again in a while.", key); return; }
    Request r;
    r.who = pal::trim(strip_at(who));
    r.song = song;
    r.at = wall_();
    requests_.push_back(r);
    changed_queue();
    const std::string place = std::to_string(requests_.size());
    log_(r.who + " asked for " + song + " (#" + place + " in the queue).", "info");
    const std::string reply = "got it - " + song + " is #" + place + " in the queue";
    if (cfg.auto_search) {
        std::string why;
        const long long id = order("search", song, why);
        if (id) {                                          // (answered once VirtualDJ has looked: whether the DJ has it)
            Pending p;
            p.action = "search";
            p.who = who;
            p.req = r;
            p.reply = reply;
            p.at = clock_();
            orders_[id] = p;
            return;
        }
    }
    tell(who, reply + ".", key);
}

std::string Bot::request_list(size_t from, size_t n) const {
    const size_t total = requests_.size();
    std::string head = "the request queue (" + std::to_string(total) + "): ";
    std::string text;
    size_t shown = 0;
    for (size_t i = from; i < total && shown < n; ++i, ++shown) {
        std::string one = std::to_string(i + 1) + ". " + cut_utf8(requests_[i].song, 70) + " (" + requests_[i].who + ")";
        if (head.size() + text.size() + one.size() + 30 > MAX_LINE_BYTES - 40) break;
        text += (shown ? ", " : "") + one;
    }
    const size_t more = total - from - shown;
    return head + text + (more ? ", and " + std::to_string(more) + " more." : ".");
}

int Bot::find_request(const Request& r) const {
    for (size_t i = 0; i < requests_.size(); ++i)
        if (requests_[i].at == r.at && requests_[i].song == r.song && requests_[i].who == r.who) return (int)i;
    return -1;
}

void Bot::changed_queue() {
    if (requests_changed) requests_changed();
}

bool Bot::remove_request(size_t index) {
    if (index >= requests_.size()) return false;
    const Request r = requests_[index];
    requests_.erase(requests_.begin() + (long)index);
    log_("Taken off the queue: " + r.song + " (" + r.who + "'s request).", "info");
    changed_queue();
    return true;
}

void Bot::clear_requests() {
    if (requests_.empty()) return;
    log_("Cleared the request queue (" + std::to_string(requests_.size()) + (requests_.size() == 1 ? " request)." : " requests)."), "info");
    requests_.clear();
    changed_queue();
}

std::string Bot::requests_text() const {
    std::string s = "djbot_requests 1\n";
    for (const Request& r : requests_) {
        auto clean = [](std::string x) { for (char& c : x) if (c == '\t' || c == '\r' || c == '\n') c = ' '; return x; };
        s += clean(r.who) + "\t" + std::to_string(r.at) + "\t" + std::to_string(r.found) + "\t" + clean(r.song) + "\n";
    }
    return s;
}

void Bot::load_requests(const std::string& text) {
    requests_.clear();
    std::istringstream in(text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? text.substr(3) : text);   // (a BOM)
    std::string line;
    bool first = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (first) { first = false; if (!pal::starts_with(line, "djbot_requests")) return; continue; }
        std::vector<std::string> part;
        size_t from = 0;
        for (int k = 0; k < 3; ++k) {
            const size_t tab = line.find('\t', from);
            if (tab == std::string::npos) break;
            part.push_back(line.substr(from, tab - from));
            from = tab + 1;
        }
        if (part.size() != 3) continue;
        Request r;
        r.who = pal::trim(part[0]);
        r.at = std::atoll(part[1].c_str());
        r.found = std::atoi(part[2].c_str());
        r.song = pal::trim(line.substr(from));
        if (!r.who.empty() && !r.song.empty() && requests_.size() < MAX_QUEUE) requests_.push_back(r);
    }
}

// ------------------------------------------------------------------ VirtualDJ (through the plugin)
long long Bot::order(const std::string& action, const std::string& words, std::string& why) {
    if (!send_order) { why = "VirtualDJ's DJ Bot plugin isn't reachable"; return 0; }
    const long long id = send_order(action, words, why);
    if (id) log_("Asked VirtualDJ: " + action + (words.empty() ? "" : " " + words), "info");
    else log_("Couldn't ask VirtualDJ to " + action + (words.empty() ? "" : " " + words) + ": " + why, "warn");
    return id;
}

bool Bot::busy_loading() const {
    for (const auto& kv : orders_) if (kv.second.action == "load") return true;
    return false;
}

void Bot::autoload(const std::string& who) {
    if (requests_.empty()) { answer(who, "the request queue is empty."); return; }
    if (busy_loading()) { answer(who, "a request is being loaded already - one moment."); return; }
    const Request r = requests_.front();
    std::string why;
    const long long id = order("load", r.song, why);
    if (!id) { answer(who, "can't reach VirtualDJ right now (" + why + ")."); return; }
    Pending p;
    p.action = "load";
    p.who = who;
    p.req = r;
    p.at = clock_();
    orders_[id] = p;
}

void Bot::mix_now(const std::string& who) {
    for (const auto& kv : orders_) if (kv.second.action == "mix") { answer(who, "a mix is starting already."); return; }
    std::string why;
    const long long id = order("mix", "", why);
    if (!id) { answer(who, "can't reach VirtualDJ right now (" + why + ")."); return; }
    Pending p;
    p.action = "mix";
    p.who = who;
    p.at = clock_();
    orders_[id] = p;
}

void Bot::search(const std::string& song) {
    std::string why;
    const long long id = order("search", song, why);
    if (!id) return;
    Pending p;
    p.action = "find";
    p.req.song = song;
    p.at = clock_();
    orders_[id] = p;
}

void Bot::soundboard(const std::string& who, const std::string& v, const std::string& arg) {
    const bool admin = is_admin(who);
    const std::string me = pal::norm(strip_at(who));
    if (!admin && !is_vip(who)) {
        tell(who, "only VIPs and admins can use the soundboard (!airhorn, !hype, !rewind, !shoutout).", "vip:" + me);
        return;
    }
    const double now = clock_();
    if (!admin && cfg.sound_gap > 0 && now - sound_at_ < cfg.sound_gap) {
        const int left = std::max(1, (int)std::ceil(cfg.sound_gap - (now - sound_at_)));
        tell(who, "the soundboard is cooling down - " + std::to_string(left) + (left == 1 ? " more second." : " more seconds."), "cool:" + me);
        return;
    }
    const int pad = v == "rewind" ? PAD_REWIND : v == "hype" || v == "djhype" ? PAD_HYPE : PAD_AIRHORN;
    std::string why;
    const long long id = order("pad", std::to_string(pad), why);
    const std::string name = pal::trim(strip_at(who));
    if (v == "shoutout") {                                 // (the line goes out even when VirtualDJ can't play the pad)
        const std::string to = arg.empty() ? name : cut_utf8(strip_at(arg), 60);
        say(pal::norm(to) == me ? b("SHOUTOUT") + " to @" + to + " from the DJ booth!"
                               : b(name + " sends a SHOUTOUT") + " to @" + to + " from the DJ booth!");
    } else if (!id) {
        tell(who, "the soundboard can't reach VirtualDJ right now (" + why + ").", "pad:" + me);
        return;
    } else {
        say(v == "airhorn" ? b(name + " hits the AIRHORN!") + " BWAAP BWAAP BWAAAAP!"
            : v == "rewind" ? b("REWIND!") + " " + name + " says pull it up, selecta - run it back!"
                            : b(name + " brings the HYPE!") + " Make some noise in here!");
    }
    if (!id) return;
    if (!admin) sound_at_ = now;
    Pending p;
    p.action = "pad";
    p.req.song = std::to_string(pad);
    p.at = now;
    orders_[id] = p;
}

NameMatch match_name(const std::string& typed_raw, const std::vector<std::string>& people, std::vector<std::string>& found) {
    found.clear();
    const std::string typed = strip_at(typed_raw);
    if (typed.empty()) return NameMatch::None;
    const std::string k = pal::norm(typed), lk = loose(typed);
    for (const std::string& p : people)
        if (pal::norm(p) == k) { found.push_back(pal::trim(p)); return NameMatch::Found; }
    for (int step = 0; step < 3 && found.empty(); ++step) {         // the same squeezed, a name it starts, a name it's part of
        if (lk.empty() || (step > 0 && lk.size() < 3)) break;       // (two letters could be anybody)
        for (const std::string& p : people) {
            const std::string lp = loose(p);
            if (lp.empty()) continue;
            const bool fits = step == 0 ? lp == lk : step == 1 ? lp.compare(0, lk.size(), lk) == 0 : lp.find(lk) != std::string::npos;
            if (!fits) continue;
            bool twice = false;
            for (const std::string& f : found) if (pal::norm(f) == pal::norm(p)) twice = true;
            if (!twice) found.push_back(pal::trim(p));
        }
    }
    if (found.empty()) return NameMatch::None;
    if (found.size() == 1) return NameMatch::Found;
    std::sort(found.begin(), found.end(), [](const std::string& x, const std::string& y) { return pal::norm(x) < pal::norm(y); });
    return NameMatch::Several;
}

// !dot @name / !undot @name, from an admin. The name is looked up in the room's user list (a part of it will do, when only one
// person fits); Paltalk's own menu entry is clicked (the bot's account has to be a room admin), and the room is told.
void Bot::dot_command(const std::string& who, bool dot, const std::string& arg) {
    const std::string verb = dot ? "dot" : "undot";
    const std::string by = pal::trim(strip_at(who));
    std::string name = cut_utf8(strip_at(arg), 60);
    if (name.empty()) { tell(who, "!" + verb + " needs a name - for example !" + verb + " @name.", "dotname:" + verb + ":" + pal::norm(by)); return; }
    std::vector<std::string> people;
    try { people = room_.everyone(); } catch (...) { people.clear(); }
    if (!people.empty()) {                     // (the list can't be read: the name as typed, and Paltalk says whether it's there)
        std::vector<std::string> found;
        const NameMatch m = match_name(name, people, found);
        if (m == NameMatch::None) { tell(who, name + " isn't in the room."); return; }
        if (m == NameMatch::Several) {
            std::string list;
            const size_t show = std::min<size_t>(found.size(), 5);
            for (size_t i = 0; i < show; ++i) list += (i == 0 ? "" : i + 1 == show && found.size() <= 5 ? " or " : ", ") + found[i];
            if (found.size() > 5) list += " or somebody else";
            tell(who, "\"" + name + "\" fits more than one person: " + list + ". Type more of the name.");
            return;
        }
        if (pal::norm(found[0]) != pal::norm(name)) log_(by + " typed \"" + name + "\" - that's " + found[0] + ".", "info");
        name = found[0];
    }
    if (dot && pal::norm(name) == pal::norm(CREATOR)) { tell(who, "SodaDaPimp made the DJ Bot - it won't dot them."); return; }
    if (dot && cfg.protect_admins && is_admin(name)) { tell(who, name + " is an admin - the DJ Bot won't dot an admin."); return; }
    log_(by + " asked to " + verb + " " + name + ".", "info");
    const pal::Result r = dot_checked(name, dot);
    if (!r.ok) {
        log_("Couldn't " + verb + " " + name + ": " + r.detail, "warn");
        tell(who, name + " couldn't be " + (dot ? "dotted" : "undotted") + " right now - try again in a few seconds. (The DJ Bot's "
                  "Paltalk account has to be an admin in this room.)");
        return;
    }
    if (r.already) { tell(who, dot ? name + " was already dotted." : name + " wasn't dotted."); return; }
    log_(dot ? name + " was dotted (" + by + " asked)." : name + "'s dot was taken off (" + by + " asked).", "info");
    say(dot ? b(name) + " was dotted by " + by + "." : b(name) + "'s dot was taken off by " + by + ".");
}

// Paltalk's menu is clicked like by hand, so something else using Paltalk's window at that moment (another bot, somebody at
// the PC) can make the click say it failed even though it went through - or really fail. A failure is looked into first.
pal::Result Bot::dot_checked(const std::string& name, bool dot) {
    auto act = [&]() -> pal::Result {
        try { return dot ? room_.dot(name) : room_.undot(name); }
        catch (const std::exception& e) { return pal::Result{false, e.what()}; }
        catch (...) { return pal::Result{false, "something went wrong"}; }
    };
    pal::Result r = act();
    if (r.ok) return r;
    const std::string goal = dot ? "dotted" : "clear";
    log_("The " + std::string(dot ? "dot" : "undot") + " of " + name + " said it failed (" + r.detail + ") - looking whether it went through.", "info");
    if (room_.can_check_dot_state()) {
        pal::Result st;
        try { st = room_.dot_state(name); } catch (...) { st = pal::Result{false, "couldn't look"}; }
        if (st.ok && st.detail == goal) {
            log_(name + " is " + (dot ? "dotted" : "undotted") + " after all - it went through.", "info");
            return pal::Result{true, "checked: " + goal};
        }
    }
    return act();
}

void Bot::heard(const std::string& sender) {
    if (!cfg.vip_greet || paused_ || !is_vip(sender)) return;
    const std::string name = pal::trim(strip_at(sender));
    if (!greeted_.insert(pal::norm(name)).second) return;
    std::string tpl = pal::trim(cfg.vip_line).empty() ? Config{}.vip_line : cfg.vip_line;
    for (const char* alias : {"%USER%", "%user%"}) {
        size_t at;
        while ((at = tpl.find(alias)) != std::string::npos) tpl.replace(at, std::string(alias).size(), "{user}");
    }
    log_("VIP " + name + " is here - greeting them.", "info");
    say(mark_front(tpl, pal::render(tpl, {{"user", name}})));
    std::string why;
    const long long id = order("pad", std::to_string(PAD_AIRHORN), why);
    if (!id) return;
    Pending p;
    p.action = "pad";
    p.req.song = std::to_string(PAD_AIRHORN);
    p.at = clock_();
    orders_[id] = p;
}

void Bot::order_answer(long long id, const std::string& status, const std::string& detail) {
    auto it = orders_.find(id);
    if (it == orders_.end()) return;
    const Pending p = it->second;
    orders_.erase(it);
    finish(p, status, detail);
}

void Bot::check_orders() {
    const double now = clock_();
    std::vector<long long> late;
    for (const auto& kv : orders_) {
        const double wait = kv.second.action == "search" ? 8 : ORDER_WAIT_SECONDS;     // (somebody waits for that answer)
        if (now - kv.second.at > wait) late.push_back(kv.first);
    }
    for (long long id : late) {
        const Pending p = orders_[id];
        orders_.erase(id);
        finish(p, "timeout", "");
    }
}

void Bot::finish(const Pending& p, const std::string& status, const std::string& detail) {
    std::string deck = detail, song;
    const size_t bar = detail.find('|');
    if (bar != std::string::npos) {
        deck = detail.substr(0, bar);
        song = detail.substr(bar + 1);
        const size_t bar2 = song.find('|');
        if (bar2 != std::string::npos) song.resize(bar2);
    }
    if (status == "loaded" || status == "mixing") {
        const auto named = deck_songs.find(std::atoi(deck.c_str()));
        if (named != deck_songs.end() && !pal::trim(named->second).empty()) song = named->second;
    }
    if (song.empty()) song = "the song";
    const std::string no_answer = "VirtualDJ didn't answer - is DJ Bot Now Playing still in one of the decks' effect slots?";
    if (p.action == "search" || p.action == "find") {
        const int i = find_request(p.req);
        std::string note;
        if (status == "found" || status == "notfound") {
            const int n = status == "found" ? std::max(1, std::atoi(detail.c_str())) : 0;
            note = n ? " (the DJ has it)" : " (it isn't in the DJ's library - the DJ may not have it)";
            if (i >= 0 && requests_[i].found != n) { requests_[i].found = n; changed_queue(); }
            log_("VirtualDJ looked for " + p.req.song + ": " + (n ? std::to_string(n) + (n == 1 ? " song found." : " songs found.") : "nothing found."), "info");
        } else if (status == "timeout") {
            log_("VirtualDJ didn't answer the search for " + p.req.song + ".", "warn");
        } else if (status != "searched") {
            log_("VirtualDJ's search for " + p.req.song + ": " + status + (detail.empty() ? "" : " - " + detail), "warn");
        }
        if (p.action == "search") tell(p.who, p.reply + note + ".");
        return;
    }
    if (p.action == "pad") {
        if (status == "refused")                     // (what VirtualDJ says for a pad with no sound on it)
            log_("VirtualDJ didn't play sampler pad " + p.req.song + " - is there a sound on it? Put your sounds on VirtualDJ's sampler "
                 "pads: 1 = airhorn, 2 = hype, 3 = rewind.", "warn");
        else if (status != "played")
            log_("VirtualDJ's sampler pad " + p.req.song + ": " + (status == "timeout" ? "no answer" : status + (detail.empty() ? "" : " - " + detail)), "warn");
        return;
    }
    if (p.action == "load") {
        const int i = find_request(p.req);
        if (status == "loaded") {
            if (i >= 0) { requests_.erase(requests_.begin() + i); changed_queue(); }
            if (loaded_.size() >= 6) loaded_.erase(loaded_.begin());
            loaded_.push_back({song, p.req.who});
            log_("Auto-load: " + song + " is on deck " + deck + " for " + p.req.who + "'s request (" + p.req.song + ").", "info");
            answer(p.who, "loaded " + song + " onto deck " + deck + " - " + p.req.who + "'s request is up next.");
        } else if (status == "notfound") {
            if (i >= 0) { requests_.erase(requests_.begin() + i); changed_queue(); }
            answer(p.who, p.req.song + " (" + p.req.who + "'s request) isn't in VirtualDJ - taken off the queue.");
        } else if (status == "busy") {
            answer(p.who, "both decks are playing - load " + p.req.song + " once one of them stops.");
        } else if (status == "notloaded") {
            answer(p.who, "VirtualDJ found " + p.req.song + " but didn't load it onto deck " + deck + ".");
        } else if (status == "timeout") {
            answer(p.who, no_answer);
        } else {
            answer(p.who, "VirtualDJ didn't load " + p.req.song + " (" + status + (detail.empty() ? "" : ": " + detail) + ").");
        }
        return;
    }
    if (p.action == "mix") {
        if (status == "mixing") answer(p.who, "mixing into " + song + " now (deck " + deck + ").");
        else if (status == "nothing") answer(p.who, "nothing is playing to mix from.");
        else if (status == "both") answer(p.who, "both decks are playing already.");
        else if (status == "empty") answer(p.who, "deck " + deck + " is empty - load a song first (!autoload loads the top request).");
        else if (status == "failed") answer(p.who, "VirtualDJ didn't start deck " + deck + ".");
        else if (status == "timeout") answer(p.who, no_answer);
        else answer(p.who, "VirtualDJ didn't mix (" + status + (detail.empty() ? "" : ": " + detail) + ").");
    }
}

void Bot::answer(const std::string& who, const std::string& text) {
    if (who.empty()) {
        std::string t = text;
        if (!t.empty() && t[0] >= 'a' && t[0] <= 'z') t[0] = (char)(t[0] - 'a' + 'A');
        log_(t, "info");
    } else {
        tell(who, text);
    }
}

std::string Bot::previous_song() const {
    return tracks_.size() < 2 ? "" : tracks_[tracks_.size() - 2].song();
}
void Bot::tell(const std::string& who, const std::string& text, const std::string& reply_key) {
    const double now = clock_();
    if (!reply_key.empty()) {
        auto it = replied_.find(reply_key);
        if (it != replied_.end() && now - it->second < REPLY_GAP_SECONDS) {
            log_("(Not answered again so soon) " + who + ": " + unmark(text), "info");
            return;
        }
        replied_[reply_key] = now;
    }
    say(pal::trim(who).empty() ? text : b(pal::trim(who) + ":") + " " + text);
}

void Bot::say(const std::string& marked) {
    std::string plain, mixed, part;
    bool in = false;
    auto flush = [&]() {
        plain += part;
        mixed += in ? pal::to_bold_unicode(part) : part;
        part.clear();
    };
    for (char c : marked) {
        if (c == BOLD_ON || c == BOLD_OFF) { flush(); in = c == BOLD_ON; }
        else part += c;
    }
    flush();
    plain = pal::collapse_ws(plain);
    std::string text = plain;
    if (cfg.bold == Config::BOLD_ALL) {                    // everything bold - a line too long for that: its label
        const std::string all = pal::to_bold_unicode(plain);
        if (pal::char_count(plain) <= MAX_ALL_BOLD_CHARS && all.size() <= MAX_LINE_BYTES) text = all;
        else if (mixed.size() <= MAX_LINE_BYTES) text = pal::collapse_ws(mixed);
    } else if (cfg.bold == Config::BOLD_LABELS) {         // the label at the front bold, the rest plain
        if (mixed.size() <= MAX_LINE_BYTES) text = pal::collapse_ws(mixed);
    }
    text = cut_utf8(text, MAX_LINE_BYTES);
    pal::Result r = room_.post(text);
    if (r.ok && pal::starts_with(r.detail, "watch only")) log_("Watch only - would post: " + plain, "info");
    else if (r.ok) log_("Posted: " + plain + (r.detail.empty() ? "" : "  (" + r.detail + ")"), "info");
    else log_("Couldn't post \"" + plain + "\": " + r.detail, "warn");
}

}  // namespace dj
