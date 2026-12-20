// platform.h - the small set of Windows operations the DJ Bot's Paltalk link needs, behind interfaces.
//
// paltalk.cpp only talks to these interfaces. winapi_win.cpp / ui_win.cpp implement them with the real Win32 and UI
// Automation calls.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "menupic.h"

namespace pal {

using Hwnd = uintptr_t;

struct Rect {
    int left = 0, top = 0, right = 0, bottom = 0;
    int width() const { return right - left; }
    int height() const { return bottom - top; }
    bool empty() const { return width() <= 0 || height() <= 0; }
};

// Paltalk's hidden user list (a ListView living inside Paltalk's own process).
class ListSource {
public:
    virtual ~ListSource() = default;
    virtual int count() = 0;                         // throws std::runtime_error when Paltalk doesn't answer
    virtual bool image(int index, int& icon) = 0;    // false when the item can't be read
    virtual std::string text(int index) = 0;         // UTF-8, "" when unreadable
    virtual bool is_32bit() const = 0;
};

class WinApi {
public:
    virtual ~WinApi() = default;
    virtual std::vector<Hwnd> top_windows() = 0;
    virtual std::vector<Hwnd> child_windows(Hwnd parent) = 0;
    virtual std::string win_class(Hwnd) = 0;
    virtual std::string win_title(Hwnd) = 0;         // UTF-8
    virtual unsigned win_pid(Hwnd) = 0;
    virtual bool is_window(Hwnd) = 0;
    virtual bool is_visible(Hwnd) = 0;
    virtual bool window_rect(Hwnd, Rect&) = 0;
    virtual std::string process_name(unsigned pid) = 0;
    virtual unsigned self_pid() = 0;
    virtual long list_count(Hwnd list) = 0;          // LVM_GETITEMCOUNT; throws on failure
    virtual std::unique_ptr<ListSource> open_list(Hwnd list, unsigned pid) = 0;     // throws on failure
    virtual std::string read_text(Hwnd box) = 0;     // WM_GETTEXT, UTF-8; throws on failure
    // WM_GETTEXTLENGTH: cheap, and changes when a chat line is added. -1 = not known (then the text is always read).
    virtual long text_length(Hwnd) { return -1; }
    virtual void set_text(Hwnd box, const std::vector<char>& buffer) = 0;           // WM_SETTEXT; throws on failure
};

class UiElement;
using ElementPtr = std::shared_ptr<UiElement>;

// One thing in Paltalk's window, as seen through UI Automation.
class UiElement {
public:
    virtual ~UiElement() = default;
    virtual std::string name() = 0;
    virtual std::string class_name() = 0;
    virtual std::string control_type() = 0;          // "Edit", "Button", "MenuItem", "Group", ...
    virtual Rect rect() = 0;
    virtual bool offscreen() = 0;
    virtual std::vector<ElementPtr> find_class(const std::string& cls) = 0;         // all descendants with that class
    virtual std::vector<ElementPtr> descendants(const std::string& control_type = "") = 0;
    virtual std::vector<ElementPtr> children() = 0;
    virtual void click(bool right) = 0;              // a real mouse click in the middle of it
    // Pressed through UI Automation (its Invoke), with no mouse - so it works whatever window is in front. False when it
    // can't be pressed that way.
    virtual bool invoke() { return false; }
    virtual void focus() = 0;
    virtual int toggle_state() = 0;                  // -1 unknown, 0 off, 1 on
    virtual bool set_value(const std::string& utf8) = 0;
    virtual std::string read_value() { return ""; } // what is in it now (a text box's words), "" when it can't be read
    virtual std::string read_text() { return ""; }  // all the words shown in it (UI Automation's text pattern), "" when it has none
    virtual Hwnd window() = 0;                       // the top-level window it lives in
    virtual std::string detail() { return ""; }      // extra facts for the inspection report
};

enum class Key { Escape, Enter, Backspace, SelectAll, Ctrl };

class UiDriver {
public:
    virtual ~UiDriver() = default;
    virtual ElementPtr element_from_hwnd(Hwnd) = 0;                  // null when it can't be read
    virtual std::vector<ElementPtr> popup_entries(Hwnd popup) = 0;   // elements with text inside a pop-up window
    virtual void type_text(const std::string& utf8) = 0;
    virtual void press(Key) = 0;
    virtual void click_at(int x, int y) = 0;                         // left click
    virtual void scroll_at(int x, int y, int notches) = 0;           // positive = up
    virtual bool capture(const Rect&, Image& out) = 0;               // a picture of part of the screen
    virtual bool cursor(int& x, int& y) = 0;
    virtual void set_cursor(int x, int y) = 0;
    virtual void bring_to_front(Hwnd) = 0;                           // un-minimises it first when needed
    virtual bool in_front(Hwnd) { return true; }                     // is this window the one keys go to right now?
    virtual Hwnd foreground() { return 0; }                          // the window keys go to right now (0 = not known)
    virtual bool paste_text(const std::string& utf8) = 0;            // clipboard + Ctrl+V (only if still ours), clipboard restored after
    virtual std::string focused() = 0;                               // "Edit, 'ClassName'" for reports
    // Seconds since somebody at this computer last typed or used the mouse - the bot's own keys and clicks don't count.
    // Very large when nobody has, or it can't be told.
    virtual double user_input_age() { return 1e9; }
};

// Both halves together, so one object can hand the worker everything Windows-specific.
class Platform {
public:
    virtual ~Platform() = default;
    virtual WinApi& api() = 0;
    virtual UiDriver& ui() = 0;
};

}  // namespace pal
