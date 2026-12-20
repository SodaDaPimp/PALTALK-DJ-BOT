#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#include "util.h"

namespace pal {

void Json::set(const std::string& key, Json v) {
    type_ = Object;
    for (auto& m : o_) if (m.first == key) { m.second = std::move(v); return; }
    o_.emplace_back(key, std::move(v));
}

const Json* Json::get(const std::string& key) const {
    if (type_ != Object) return nullptr;
    for (auto& m : o_) if (m.first == key) return &m.second;
    return nullptr;
}

void Json::erase(const std::string& key) {
    for (size_t i = 0; i < o_.size(); ++i)
        if (o_[i].first == key) { o_.erase(o_.begin() + (long)i); return; }
}

// ------------------------------------------------------------------ parser
namespace {
struct Parser {
    const std::string& s;
    size_t i = 0;
    explicit Parser(const std::string& t) : s(t) {}

    [[noreturn]] void fail(const std::string& why) {
        int line = 1;
        for (size_t k = 0; k < i && k < s.size(); ++k) if (s[k] == '\n') ++line;
        throw std::runtime_error(why + " (line " + std::to_string(line) + ")");
    }
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; }
    bool eat(char c) { ws(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }

    Json value(int depth) {
        if (depth > 64) fail("too deeply nested");
        ws();
        if (i >= s.size()) fail("unexpected end of the file");
        char c = s[i];
        if (c == '{') return object(depth);
        if (c == '[') return array(depth);
        if (c == '"') return Json::string(str());
        if (s.compare(i, 4, "true") == 0) { i += 4; return Json::boolean(true); }
        if (s.compare(i, 5, "false") == 0) { i += 5; return Json::boolean(false); }
        if (s.compare(i, 4, "null") == 0) { i += 4; return Json::null(); }
        return number();
    }
    Json object(int depth) {
        Json o = Json::object();
        ++i;
        if (eat('}')) return o;
        while (true) {
            ws();
            if (i >= s.size() || s[i] != '"') fail("expected a name in quotes");
            std::string k = str();
            if (!eat(':')) fail("expected ':'");
            o.set(k, value(depth + 1));
            if (eat(',')) continue;
            if (eat('}')) return o;
            fail("expected ',' or '}'");
        }
    }
    Json array(int depth) {
        Json a = Json::array();
        ++i;
        if (eat(']')) return a;
        while (true) {
            a.push(value(depth + 1));
            if (eat(',')) continue;
            if (eat(']')) return a;
            fail("expected ',' or ']'");
        }
    }
    unsigned hex4() {
        if (i + 4 > s.size()) fail("bad \\u escape");
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else fail("bad \\u escape");
        }
        return v;
    }
    std::string str() {
        ++i;  // opening quote
        std::string out;
        while (true) {
            if (i >= s.size()) fail("a text isn't closed");
            char c = s[i++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) fail("a text isn't closed");
            char e = s[i++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned u = hex4();
                    if (u >= 0xD800 && u < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        unsigned lo = hex4();
                        u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    out += to_utf8((char32_t)u);
                    break;
                }
                default: fail("bad escape in a text");
            }
        }
    }
    Json number() {
        size_t start = i;
        bool real = false;
        if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
        while (i < s.size()) {
            char c = s[i];
            if (c >= '0' && c <= '9') ++i;
            else if (c == '.' || c == 'e' || c == 'E' || c == '-' || c == '+') { real = true; ++i; }
            else break;
        }
        if (i == start) fail("unexpected character");
        std::string t = s.substr(start, i - start);
        if (real) return Json::real(std::strtod(t.c_str(), nullptr));
        return Json::integer(std::strtoll(t.c_str(), nullptr, 10));
    }
};
}  // namespace

Json Json::parse(const std::string& text) {
    std::string t = text;
    if (t.size() >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF)
        t.erase(0, 3);                                   // a byte-order mark, e.g. from Notepad
    Parser p(t);
    Json v = p.value(0);
    p.ws();
    if (p.i != t.size()) p.fail("extra text after the end");
    return v;
}

// ------------------------------------------------------------------ writer
static void write_string(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
                else out += (char)c;
        }
    }
    out += '"';
}

static std::string number_text(double v) {
    if (!std::isfinite(v)) return "0";
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.15g", v);
    if (std::strtod(buf, nullptr) != v) std::snprintf(buf, sizeof buf, "%.17g", v);
    std::string t = buf;
    if (t.find_first_of(".eEn") == std::string::npos) t += ".0";
    return t;
}

void Json::write(std::string& out, int indent, int depth) const {
    auto nl = [&](int d) { out += '\n'; out.append((size_t)(indent * d), ' '); };
    switch (type_) {
        case Null: out += "null"; break;
        case Bool: out += b_ ? "true" : "false"; break;
        case Int: out += std::to_string(i_); break;
        case Real: out += number_text(n_); break;
        case String: write_string(out, s_); break;
        case Array:
            if (a_.empty()) { out += "[]"; break; }
            out += '[';
            for (size_t k = 0; k < a_.size(); ++k) {
                if (k) out += ',';
                nl(depth + 1);
                a_[k].write(out, indent, depth + 1);
            }
            nl(depth);
            out += ']';
            break;
        case Object:
            if (o_.empty()) { out += "{}"; break; }
            out += '{';
            for (size_t k = 0; k < o_.size(); ++k) {
                if (k) out += ',';
                nl(depth + 1);
                write_string(out, o_[k].first);
                out += ": ";
                o_[k].second.write(out, indent, depth + 1);
            }
            nl(depth);
            out += '}';
            break;
    }
}

std::string Json::dump(int indent) const {
    std::string out;
    write(out, indent, 0);
    return out;
}

}  // namespace pal
