// util.h - small text and file helpers (no Windows code in here).
#pragma once
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pal {

// A call that can fail with an explanation: (ok, detail).
struct Result {
    bool ok = false;
    std::string detail;
    bool already = false;      // a dot / undot that was asked for was already in that state, so nothing was clicked
};


std::u32string to_u32(const std::string& utf8);
std::string to_utf8(const std::u32string& s);
std::string to_utf8(char32_t cp);
bool is_space32(char32_t c);

// Turns A-Z, a-z and 0-9 into their Unicode "Mathematical Bold" look-alikes (U+1D400 and around), leaving spaces,
// punctuation and anything already non-ASCII untouched. This is a look, not real formatting - plain text has no
// such thing - so it only changes which letters are sent, nothing about size. Any reader whose font or app can't
// show that Unicode block will see the ordinary letters instead (never boxes or question marks: a sender who
// can't carry these bytes falls back to the plain word, by design - see text_buffer/to_ansi).
std::string to_bold_unicode(const std::string& utf8);
// True if `utf8` contains any of the above look-alike characters - they only exist outside the Basic Multilingual
// Plane, so a connection sending plain single-byte ANSI can never carry them: the text must go out as UTF-16 instead
// for the styled look to actually show (see PaltalkRoom::post), whatever the connection's usual send encoding is.
bool has_styled_unicode(const std::string& utf8);
// Every one of those look-alike letters back to its ordinary letter or digit; everything else unchanged.
std::string plain_letters(const std::string& utf8);
// True if `utf8` has an emoji in it (the bot's own, or any other). The bot's hidden text box can't carry one either - it
// takes plain ANSI text only - so such a line is typed into the room's own text box too (see PaltalkRoom::post).
bool has_emoji(const std::string& utf8);
// `utf8` with every emoji taken out (and the spaces squeezed): the line as it can go out through the bot's box.
std::string without_emoji(const std::string& utf8);

// Python's  " ".join(s.split())  - trims and squeezes every kind of whitespace to one space.
std::string collapse_ws(const std::string& s);
// Python's  s.strip()
std::string trim(const std::string& s);
// Lower-cases (Unicode aware on Windows, ASCII + what the C library knows elsewhere).
std::string casefold(const std::string& s);
// The key used to compare nicknames: whitespace squeezed, case ignored.
std::string norm(const std::string& s);
size_t char_count(const std::string& utf8);
std::string lower_ascii(std::string s);
bool starts_with(const std::string& s, const std::string& prefix);
std::vector<std::string> split_lines(const std::string& text);   // non-empty, trimmed lines
std::string join(const std::vector<std::string>& v, const std::string& sep);

// Replaces {key} with the value; unknown {keys} stay as typed.
std::string render(const std::string& tpl, const std::map<std::string, std::string>& values);

// Windows-1252 (the Western "ANSI" code page). Characters it can't hold are dropped.
std::string to_cp1252(const std::string& utf8);
std::string from_cp1252(const std::string& bytes);
// The PC's own ANSI code page (same as cp1252 except on non-Western Windows). Used to talk to Paltalk.
std::string to_ansi(const std::string& utf8);
std::string from_ansi(const std::string& bytes);

// Files (UTF-8 paths, also on Windows).
std::string app_dir();                                      // the folder the program lives in
std::string path_join(const std::string& a, const std::string& b);
bool read_file(const std::string& path, std::string& out);
bool write_file(const std::string& path, const std::string& data);
bool write_file_atomic(const std::string& path, const std::string& data);   // via a temp file
bool append_file(const std::string& path, const std::string& data);        // creates the file if needed
bool ensure_dir(const std::string& path);
bool file_exists(const std::string& path);
std::string now_stamp(const char* format);                   // strftime, local time
void sleep_ms(int ms);
double monotonic();                                          // seconds, steady clock

// A map that keeps its keys in the order they were first added.
template <class V>
class OMap {
public:
    using Item = std::pair<std::string, V>;
    V* find(const std::string& k) {
        for (auto& it : items_) if (it.first == k) return &it.second;
        return nullptr;
    }
    const V* find(const std::string& k) const {
        for (auto& it : items_) if (it.first == k) return &it.second;
        return nullptr;
    }
    bool contains(const std::string& k) const { return find(k) != nullptr; }
    V& at(const std::string& k) { return *find(k); }
    V& operator[](const std::string& k) {
        if (V* v = find(k)) return *v;
        items_.emplace_back(k, V());
        return items_.back().second;
    }
    bool erase(const std::string& k) {
        for (size_t i = 0; i < items_.size(); ++i)
            if (items_[i].first == k) { items_.erase(items_.begin() + (long)i); return true; }
        return false;
    }
    void clear() { items_.clear(); }
    size_t size() const { return items_.size(); }
    bool empty() const { return items_.empty(); }
    std::vector<Item>& items() { return items_; }
    const std::vector<Item>& items() const { return items_; }
private:
    std::vector<Item> items_;
};

}  // namespace pal
