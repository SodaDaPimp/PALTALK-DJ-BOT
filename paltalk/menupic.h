// menupic.h - reading the Restrict / Remove Restrictions entry from a picture of Paltalk's right-click menu.
//
// Paltalk hides that entry from other programs, and the menu of someone who can't be bounced (another
// admin) has no "Bounce" entry to find it from. But it is always the FIRST entry, so it is read from
// the picture instead. Sizes are compared with the height of the letters, so it works at any scaling.
#pragma once
#include <cstdint>
#include <vector>

namespace pal {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;       // w*h*3, row by row
    Image() = default;
    Image(int width, int height) : w(width), h(height), rgb((size_t)width * (size_t)height * 3, 255) {}
    const uint8_t* px(int x, int y) const { return &rgb[((size_t)y * (size_t)w + (size_t)x) * 3]; }
    uint8_t* px(int x, int y) { return &rgb[((size_t)y * (size_t)w + (size_t)x) * 3]; }
    Image crop(int x0, int y0, int x1, int y1) const;
};

struct MenuLine {
    bool found = false;
    int top = 0, bottom = 0, left = 0, right = 0;   // pixels in the picture
    int words = 0;
    bool arrow = false;                             // a sub-menu arrow at the right of the row
    int width = 0;                                  // width of the whole picture
    int height = 0;                                 // height of the letters
};

MenuLine first_menu_line(const Image& img);
// "clear" = it reads Restrict, "dotted" = it reads Remove Restrictions, "" = something else.
const char* classify_menu_line(const MenuLine& line);

// Width in pixels of the text drawn in a small picture (0 if blank).
int text_extent(const Image& img);
// True if anything is drawn in a small picture (a sub-menu arrow, say), not just its background.
bool has_ink(const Image& img);
// Compares the entry's text width with the 'Bounce' entry under it. "clear", "dotted" or "".
const char* restrict_row_state(const Image& row, const Image& anchor, double ratio = 1.3);

}  // namespace pal
