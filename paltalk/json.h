// json.h - a small JSON reader/writer, enough for djbot_config.json.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace pal {

class Json {
public:
    enum Type { Null, Bool, Int, Real, String, Array, Object };

    Json() = default;
    static Json null() { return Json(); }
    static Json boolean(bool v) { Json j; j.type_ = Bool; j.b_ = v; return j; }
    static Json integer(long long v) { Json j; j.type_ = Int; j.i_ = v; j.n_ = (double)v; return j; }
    static Json real(double v) { Json j; j.type_ = Real; j.n_ = v; return j; }
    static Json string(std::string v) { Json j; j.type_ = String; j.s_ = std::move(v); return j; }
    static Json array() { Json j; j.type_ = Array; return j; }
    static Json object() { Json j; j.type_ = Object; return j; }

    Type type() const { return type_; }
    bool is_object() const { return type_ == Object; }
    bool is_array() const { return type_ == Array; }
    bool is_string() const { return type_ == String; }
    bool is_bool() const { return type_ == Bool; }
    bool is_number() const { return type_ == Int || type_ == Real; }

    bool as_bool() const { return type_ == Bool ? b_ : (is_number() ? n_ != 0 : false); }
    double as_double() const { return n_; }
    // A fraction is cut off; a number too big for a whole number (1e300) becomes the biggest there is.
    long long as_int() const {
        if (type_ == Int) return i_;
        if (!(n_ == n_)) return 0;
        if (n_ >= 9.2e18) return 9200000000000000000LL;
        if (n_ <= -9.2e18) return -9200000000000000000LL;
        return (long long)n_;
    }
    const std::string& as_string() const { return s_; }
    const std::vector<Json>& items() const { return a_; }
    const std::vector<std::pair<std::string, Json>>& members() const { return o_; }

    void push(Json v) { a_.push_back(std::move(v)); }
    void set(const std::string& key, Json v);
    const Json* get(const std::string& key) const;
    void erase(const std::string& key);

    static Json parse(const std::string& text);        // throws std::runtime_error
    std::string dump(int indent = 2) const;

private:
    void write(std::string& out, int indent, int depth) const;
    Type type_ = Null;
    bool b_ = false;
    long long i_ = 0;
    double n_ = 0;
    std::string s_;
    std::vector<Json> a_;
    std::vector<std::pair<std::string, Json>> o_;
};

}  // namespace pal
