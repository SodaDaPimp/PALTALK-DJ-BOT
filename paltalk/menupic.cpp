#include "menupic.h"

#include <algorithm>
#include <cstdlib>
#include <map>

namespace pal {

Image Image::crop(int x0, int y0, int x1, int y1) const {
    x0 = std::max(0, x0); y0 = std::max(0, y0); x1 = std::min(w, x1); y1 = std::min(h, y1);
    if (x1 <= x0 || y1 <= y0) return Image();
    Image out(x1 - x0, y1 - y0);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const uint8_t* s = px(x, y);
            uint8_t* d = out.px(x - x0, y - y0);
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
    return out;
}

namespace {
struct Counter {
    // the most common colour; the first one seen wins a tie (like Python's dict order)
    std::map<uint32_t, std::pair<int, int>> m;
    int order = 0;
    void add(uint32_t key) {
        auto it = m.find(key);
        if (it == m.end()) m[key] = {1, order++};
        else it->second.first++;
    }
    uint32_t best() const {
        uint32_t bk = 0; int bc = -1, bo = 0;
        for (auto& kv : m)
            if (kv.second.first > bc || (kv.second.first == bc && kv.second.second < bo)) {
                bk = kv.first; bc = kv.second.first; bo = kv.second.second;
            }
        return bk;
    }
};
inline uint32_t pack(const uint8_t* p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }
inline int dist(const uint8_t* p, uint32_t bg) {
    return std::abs((int)p[0] - (int)((bg >> 16) & 255)) + std::abs((int)p[1] - (int)((bg >> 8) & 255)) +
           std::abs((int)p[2] - (int)(bg & 255));
}
}  // namespace

MenuLine first_menu_line(const Image& img) {
    MenuLine none;
    int w = img.w, h = img.h;
    if (w < 60 || h < 40) return none;
    int xa = (int)(w * 0.19), xb = (int)(w * 0.88);          // text column (the icons sit left of it)
    int end = std::min(h, 170) - 1;                          // the first entry is always near the top
    Counter c;
    for (int y = 0; y <= end; ++y)
        for (int x = xa; x < xb; x += 2) c.add(pack(img.px(x, y)));
    uint32_t bg = c.best();

    auto dark = [&](int x, int y) { return dist(img.px(x, y), bg) > 120; };
    auto ink = [&](int y) {
        for (int x = xa; x < xb; ++x) if (dark(x, y)) return true;
        return false;
    };

    int y = 0;
    while (y <= end && ink(y)) ++y;                          // whatever shows through the shadow at the top
    while (y <= end && !ink(y)) ++y;
    if (y > end) return none;
    int top = y, last = y, clean = 0;
    while (y <= end && clean < 2) {                          // a line ends after two rows with nothing in them
        if (ink(y)) { last = y; clean = 0; } else { ++clean; }
        ++y;
    }
    int height = last - top + 1;
    std::vector<int> cols;
    for (int x = xa; x < xb; ++x)
        for (int yy = top; yy <= last; ++yy) if (dark(x, yy)) { cols.push_back(x); break; }
    if (cols.empty() || height < 5) return none;
    double word_gap = std::max(4.0, 0.3 * height);
    int words = 1;
    for (size_t i = 1; i < cols.size(); ++i) if (cols[i] - cols[i - 1] - 1 > word_gap) ++words;
    bool arrow = false;
    for (int x = xb; x < (int)(w * 0.97) && !arrow; ++x)
        for (int yy = top; yy <= last; ++yy) if (dark(x, yy)) { arrow = true; break; }
    MenuLine l;
    l.found = true; l.top = top; l.bottom = last; l.left = cols.front(); l.right = cols.back();
    l.words = words; l.arrow = arrow; l.width = w; l.height = height;
    return l;
}

const char* classify_menu_line(const MenuLine& line) {
    if (!line.found || line.arrow) return "";
    if (!(0.18 * line.width <= line.left && line.left <= 0.32 * line.width)) return "";   // text column
    int span = line.right - line.left + 1;
    double ratio = (double)span / std::max(1, line.height);
    if (line.words == 1 && ratio >= 3.6 && ratio <= 5.8) return "clear";
    if (line.words == 2 && ratio >= 10.0 && ratio <= 15.5) return "dotted";
    return "";
}

int text_extent(const Image& img) {
    if (img.w <= 0 || img.h <= 0) return 0;
    Counter c;
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const uint8_t* p = img.px(x, y);
            c.add(((uint32_t)(p[0] >> 4) << 8) | ((uint32_t)(p[1] >> 4) << 4) | (uint32_t)(p[2] >> 4));
        }
    uint32_t k = c.best();
    uint32_t bg = ((((k >> 8) & 15) * 16 + 8) << 16) | ((((k >> 4) & 15) * 16 + 8) << 8) | ((k & 15) * 16 + 8);
    int first = -1, last = -1;
    for (int x = 0; x < img.w; ++x) {
        for (int y = 0; y < img.h; ++y)
            if (dist(img.px(x, y), bg) > 90) { if (first < 0) first = x; last = x; break; }
    }
    return first < 0 ? 0 : last - first + 1;
}

bool has_ink(const Image& img) {
    if (img.w <= 0 || img.h <= 0) return false;
    Counter c;
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) c.add(pack(img.px(x, y)));
    const uint32_t bg = c.best();
    int n = 0;
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x)
            if (dist(img.px(x, y), bg) > 120 && ++n >= 3) return true;
    return false;
}

const char* restrict_row_state(const Image& row, const Image& anchor, double ratio) {
    int top = text_extent(row), ref = text_extent(anchor);
    if (top <= 0 || ref <= 0) return "";
    return ((double)top / ref > ratio) ? "dotted" : "clear";
}

}  // namespace pal
