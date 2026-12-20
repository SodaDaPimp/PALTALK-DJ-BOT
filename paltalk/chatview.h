// chatview.h - which lines in the room's chat view are new, when only the part of the chat on the screen can be read.
#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace pal {

// Paltalk's chat view only shows (and UI Automation only reads) the lines on the screen. Scrolling up shows older lines and
// scrolling back down shows the newest ones again - none of that is new. So `history` keeps the lines seen so far (oldest
// first), and a line counts as new only when it comes after the end of it, with the chat scrolled all the way down
// (at_bottom: asked only when needed). Before the first look at the bottom nothing is taken in. With the chat at the
// bottom and nothing in common with what was seen (the chat was emptied or filled again, or more came than the screen
// holds), what is shown is taken as the starting point - nothing in it is new.
inline std::vector<std::string> view_new_lines(const std::vector<std::string>& view, std::vector<std::string>& history, bool& started,
                                               const std::function<bool()>& at_bottom, size_t keep = 400) {
    if (view.empty()) return {};
    if (!started) {
        if (!at_bottom()) return {};
        history = view;
        started = true;
        return {};
    }
    const size_t n = view.size(), h = history.size();
    if (n <= h)                                         // all of it was seen before (scrolled up, or nothing new)
        for (size_t s = h - n + 1; s-- > 0;)
            if (std::equal(view.begin(), view.end(), history.begin() + (long)s)) return {};
    if (!at_bottom()) return {};                        // scrolled up: what is shown isn't the newest
    for (size_t p = std::min(n - 1, h); p >= 1; --p) {  // its top is the end of what was seen: the rest is new
        if (!std::equal(view.begin(), view.begin() + (long)p, history.end() - (long)p)) continue;
        std::vector<std::string> fresh(view.begin() + (long)p, view.end());
        history.insert(history.end(), fresh.begin(), fresh.end());
        if (history.size() > keep) history.erase(history.begin(), history.end() - (long)keep);
        return fresh;
    }
    history = view;
    return {};
}

}  // namespace pal
