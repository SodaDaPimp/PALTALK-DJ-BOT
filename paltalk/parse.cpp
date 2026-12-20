#include "parse.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>
#include <vector>

#include "util.h"

namespace pal {

bool valid_utf8(const std::string& s) {
    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        int extra;
        if (c < 0x80) extra = 0;
        else if (c >= 0xC2 && c <= 0xDF) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if (c >= 0xF0 && c <= 0xF4) extra = 3;
        else return false;
        for (int k = 1; k <= extra; ++k)
            if (i + (size_t)k >= n || ((unsigned char)s[i + (size_t)k] & 0xC0) != 0x80) return false;
        i += (size_t)extra + 1;
    }
    return true;
}

std::string utf16le_to_utf8(const std::string& raw) {
    std::u32string u;
    size_t n = raw.size() / 2;
    for (size_t i = 0; i < n; ++i) {
        char32_t c = (unsigned char)raw[2 * i] | ((unsigned char)raw[2 * i + 1] << 8);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
            char32_t lo = (unsigned char)raw[2 * i + 2] | ((unsigned char)raw[2 * i + 3] << 8);
            if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); ++i; }
        }
        u.push_back(c);
    }
    return to_utf8(u);
}

std::string decode_wide(const std::string& raw) {
    size_t end = raw.size() - raw.size() % 2;
    for (size_t i = 0; i + 1 < end + 1 && i < end; i += 2)
        if (raw[i] == 0 && raw[i + 1] == 0) { end = i; break; }
    return trim(utf16le_to_utf8(raw.substr(0, end)));
}

std::string decode_ansi(const std::string& raw_in) {
    std::string raw = raw_in.substr(0, raw_in.find('\0'));
    if (valid_utf8(raw)) return trim(raw);
    return trim(from_ansi(raw));
}

// Every surrogate in its right place (a high one always followed by a low one, never a low one alone).
static bool valid_utf16le(const std::string& b) {
    if (b.size() % 2) return false;
    for (size_t i = 0; i + 1 < b.size(); i += 2) {
        const unsigned u = (unsigned char)b[i] | ((unsigned)(unsigned char)b[i + 1] << 8);
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 3 >= b.size()) return false;
            const unsigned v = (unsigned char)b[i + 2] | ((unsigned)(unsigned char)b[i + 3] << 8);
            if (v < 0xDC00 || v > 0xDFFF) return false;
            i += 2;
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            return false;
        }
    }
    return true;
}

std::string decode_text(const std::string& raw) {
    size_t end = raw.size() - raw.size() % 2;
    for (size_t i = 0; i + 1 < end + 1 && i < end; i += 2)
        if (raw[i] == 0 && raw[i + 1] == 0) { end = i; break; }
    std::string body = raw.substr(0, end);
    if (body.empty()) return "";
    std::string sample = body.substr(0, 400);
    size_t odd = 0, zeros = 0;
    for (size_t i = 1; i < sample.size(); i += 2) { ++odd; if (sample[i] == 0) ++zeros; }
    double odd_zero = (double)zeros / (double)std::max<size_t>(1, odd);
    // Hardly any "wide" zero bytes -> it's byte text. But byte text has no zero byte at all before its end: one inside it,
    // in a buffer that is good UTF-16, means wide text whose first few hundred bytes happen to be mostly Unicode look-alike
    // letters (surrogate pairs, no zero bytes) - the bot's own bold posts at the top of a chat box.
    const size_t first_zero = body.find('\0');
    const bool zero_inside = first_zero != std::string::npos && first_zero + 1 < body.size();
    if (odd_zero < 0.3 && !(zero_inside && valid_utf16le(body))) {
        std::string bytes = raw.substr(0, raw.find('\0'));
        // replace invalid UTF-8 with U+FFFD like Python's errors="replace"
        if (valid_utf8(bytes)) return bytes;
        std::string out;
        for (char32_t c : to_u32(bytes)) out += to_utf8(c);
        return out;
    }
    return utf16le_to_utf8(body);
}

std::vector<char> text_buffer(const std::string& utf8, const std::string& encoding) {
    std::string enc = lower_ascii(encoding);
    for (auto& c : enc) if (c == '_') c = '-';
    std::vector<char> out;
    if (enc == "utf-16" || enc == "utf16" || enc == "wide") {
        for (char32_t c : to_u32(utf8)) {
            if (c >= 0x10000) {
                c -= 0x10000;
                char16_t hi = (char16_t)(0xD800 + (c >> 10)), lo = (char16_t)(0xDC00 + (c & 0x3FF));
                for (char16_t u : {hi, lo}) { out.push_back((char)(u & 0xFF)); out.push_back((char)(u >> 8)); }
            } else {
                out.push_back((char)(c & 0xFF)); out.push_back((char)(c >> 8));
            }
        }
        out.push_back(0); out.push_back(0); out.push_back(0); out.push_back(0);
        return out;
    }
    std::string bytes;
    if (enc == "utf-8" || enc == "utf8") bytes = collapse_ws(utf8);
    else bytes = to_ansi(collapse_ws(from_ansi(to_ansi(utf8))));   // drop what ANSI can't show, tidy the gaps
    bytes.erase(std::remove(bytes.begin(), bytes.end(), '\0'), bytes.end());
    out.assign(bytes.begin(), bytes.end());
    size_t pad = 4 + out.size() % 2;
    out.insert(out.end(), pad, '\0');
    return out;
}

std::string clean_name(const std::string& text) {
    std::u32string keep;
    for (char32_t c : to_u32(text)) {
        if (c == 0xFFFC || c == 0xFFFD || c == 0xFEFF) continue;
        if (c < 0x20 || (c >= 0x7F && c <= 0x9F)) continue;                    // Cc
        if (c == 0xAD || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) ||
            (c >= 0x2060 && c <= 0x2064) || (c >= 0x2066 && c <= 0x206F) || c == 0x061C || c == 0x180E ||
            (c >= 0xE0000 && c <= 0xE007F) || (c >= 0xFFF9 && c <= 0xFFFB))    // Cf
            continue;
        if ((c >= 0xE000 && c <= 0xF8FF) || c >= 0xF0000) continue;           // Co
        if ((c >= 0xFDD0 && c <= 0xFDEF) || (c & 0xFFFE) == 0xFFFE) continue; // Cn (non-characters)
        keep.push_back(c);
    }
    return collapse_ws(to_utf8(keep));
}

static constexpr size_t MAX_NICK = 40;

// Takes a clock time off the front of a chat line ("[08:32 PM] Nick: hi", "(20:32) Nick: hi", "8:32 PM Nick: hi"): the colon
// inside the time must not be mistaken for the one after the nickname.
static std::string strip_clock(const std::string& line) {
    size_t i = 0;
    const size_t n = line.size();
    auto digit = [&](size_t k) { return k < n && std::isdigit((unsigned char)line[k]); };
    char close = 0;
    if (n && (line[0] == '[' || line[0] == '(')) { close = line[0] == '[' ? ']' : ')'; ++i; }
    while (close && i < n && line[i] == ' ') ++i;
    if (!digit(i)) return line;
    ++i;
    if (digit(i)) ++i;
    if (i >= n || line[i] != ':' || !digit(i + 1) || !digit(i + 2)) return line;
    i += 3;
    if (i < n && line[i] == ':' && digit(i + 1) && digit(i + 2)) i += 3;
    size_t j = i;
    while (j < n && line[j] == ' ') ++j;
    if (j + 1 < n && (line[j] == 'a' || line[j] == 'A' || line[j] == 'p' || line[j] == 'P') && (line[j + 1] == 'm' || line[j + 1] == 'M') &&
        (j + 2 >= n || !std::isalnum((unsigned char)line[j + 2])))
        i = j + 2;
    while (i < n && close && line[i] == ' ') ++i;
    if (close) {
        if (i >= n || line[i] != close) return line;
        ++i;
    } else if (i < n && line[i] != ' ') {
        return line;            // "8:32x" is not a time
    }
    return trim(line.substr(i));
}

// A line that holds nothing but a nickname and its colon ("SodaDaPimp:"): the nickname, else "".
static std::string bare_nickname(const std::string& raw_line) {
    std::string line = strip_clock(clean_name(raw_line));
    if (line.size() < 2 || line.back() != ':') return "";
    if (line.find(':') != line.size() - 1) return "";
    line.pop_back();
    while (!line.empty() && (line.back() == '>' || line.back() == ' ')) line.pop_back();
    line = clean_name(line);
    return char_count(line) > MAX_NICK ? "" : line;
}

// Who said a chat line: "Nick:message" on one line, or the nickname on the line above with the message on its own
// line. "" when no sender can be told (so a caller never mistakes nobody for an empty-string nickname).
static std::string line_sender(const std::string& raw_line, const std::string& prev_line, ChatStyle style, std::string* message_out) {
    std::string line = strip_clock(clean_name(raw_line));
    std::string sender, message;
    const std::string above = style == ChatStyle::OneLine ? "" : bare_nickname(prev_line);
    const size_t colon = line.find(':');
    // In a chat that puts every nickname on a line of its own, whatever stands under a nickname was typed by that person - also
    // "Boss: !dot-Bob", which somebody may type to look like Boss. While that isn't known, a message that begins with "!" and
    // stands under a nickname belongs to it even if it has a colon in it ("!topic Is 3:1 fair?").
    const bool under = !above.empty() && (style == ChatStyle::TwoLines || colon == std::string::npos || (!line.empty() && line[0] == '!'));
    if (under) {
        sender = above;
        message = line;
    } else if (colon != std::string::npos && (style != ChatStyle::TwoLines || colon + 1 == line.size())) {
        sender = line.substr(0, colon);
        message = line.substr(colon + 1);
    } else {
        message = line;
    }
    if (message_out) *message_out = message;
    while (!sender.empty() && (sender.back() == ':' || sender.back() == '>' || sender.back() == ' ' || sender.back() == '\t'))
        sender.pop_back();
    sender = clean_name(sender);
    if (sender.empty() || char_count(sender) > MAX_NICK) return "";
    return sender;
}

ChatStyle chat_style(const std::vector<std::string>& lines) {
    size_t bare = 0, inline_lines = 0, looked = 0;
    for (size_t i = lines.size(); i > 0 && looked < 80; --i, ++looked) {
        const std::string line = strip_clock(clean_name(lines[i - 1]));
        const size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0 || line[0] == '!') continue;
        if (char_count(line.substr(0, colon)) > MAX_NICK) continue;
        if (colon + 1 == line.size()) ++bare; else ++inline_lines;
    }
    if (bare + inline_lines < 8) return ChatStyle::Unknown;
    if (bare > inline_lines) return ChatStyle::TwoLines;
    if (inline_lines > 2 * bare) return ChatStyle::OneLine;
    return ChatStyle::Unknown;
}

std::string chat_line_sender(const std::string& raw_line, const std::string& prev_line, ChatStyle style) {
    return line_sender(raw_line, prev_line, style, nullptr);
}

std::string chat_line_parts(const std::string& raw_line, const std::string& prev_line, ChatStyle style, std::string& message) {
    return line_sender(raw_line, prev_line, style, &message);
}

std::vector<std::string> new_lines(const std::vector<std::string>& lines, const std::vector<std::string>& tail, bool* found) {
    if (found) *found = false;
    if (tail.empty()) return {};
    std::vector<size_t> sizes = {tail.size(), std::min<size_t>(tail.size(), 8), std::min<size_t>(tail.size(), 3), 1};
    std::sort(sizes.begin(), sizes.end(), std::greater<size_t>());
    sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
    for (size_t k : sizes) {
        for (size_t end = lines.size(); end >= k && end > 0; --end) {     // latest place the old tail appears
            bool same = true;
            for (size_t j = 0; j < k; ++j)
                if (lines[end - k + j] != tail[tail.size() - k + j]) { same = false; break; }
            if (same) {
                if (found) *found = true;
                return std::vector<std::string>(lines.begin() + (long)end, lines.end());
            }
        }
    }
    return {};
}

bool repeats_earlier_chat(const std::vector<std::string>& block, const std::vector<std::string>& earlier) {
    constexpr size_t RUN = 4;
    if (block.size() < RUN || earlier.size() < RUN) return false;
    auto who = [](const std::string& line) {
        const size_t colon = line.find(':');
        return colon == std::string::npos ? line : line.substr(0, colon);
    };
    for (size_t i = 0; i + RUN <= block.size(); ++i) {
        bool two_people = false;
        for (size_t k = 1; k < RUN && !two_people; ++k) two_people = who(block[i + k]) != who(block[i]);
        if (!two_people) continue;
        for (size_t j = 0; j + RUN <= earlier.size(); ++j) {
            size_t k = 0;
            while (k < RUN && block[i + k] == earlier[j + k]) ++k;
            if (k == RUN) return true;
        }
    }
    return false;
}

}  // namespace pal
