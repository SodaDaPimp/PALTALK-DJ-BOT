// ui_win.cpp - the Windows UI Automation side: finding things in Paltalk's window, real mouse clicks and
// key presses, and pictures of the screen. Everything here must be used from ONE thread (the worker's).
#include "win_util.h"                // first: it sets up <windows.h> the way this program needs

#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

#include "util.h"
#include "win_factory.h"

namespace pal {
namespace {

// GUIDs written out so nothing needs to be linked for them
const GUID kClsidUIAutomation = {0xff48dba4, 0x60ef, 0x4201, {0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e}};
const GUID kIidUIAutomation = {0x30cbe57d, 0xd9d0, 0x452a, {0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee}};
const GUID kIidTogglePattern = {0x94cf8058, 0x9b8d, 0x4ab9, {0x8b, 0xfd, 0x4c, 0xd0, 0xa3, 0x3c, 0x8c, 0x70}};
const GUID kIidValuePattern = {0xa94cd8b1, 0x0844, 0x4cd6, {0x9d, 0x2d, 0x64, 0x05, 0x37, 0xab, 0x39, 0xe9}};
const GUID kIidInvokePattern = {0xfb377fbe, 0x8ea6, 0x46d5, {0x9c, 0x73, 0x64, 0x99, 0x64, 0x2d, 0x30, 0x59}};
const GUID kIidTextPattern = {0x32eba289, 0x3583, 0x42c9, {0x9c, 0x59, 0x3b, 0x6d, 0x9a, 0x1e, 0x9b, 0x6a}};
const GUID kIidLegacyPattern = {0x828055ad, 0x355b, 0x4435, {0x86, 0xd5, 0x3b, 0x51, 0xc1, 0x4a, 0x9b, 0x1b}};

constexpr int kPropControlType = 30003;
constexpr int kPropClassName = 30012;
constexpr int kPatternInvoke = 10000;
constexpr int kPatternValue = 10002;
constexpr int kPatternToggle = 10015;
constexpr int kPatternLegacy = 10018;
constexpr int kPatternText = 10014;
constexpr int kScopeChildren = 2;
constexpr int kScopeDescendants = 4;

// A tiny owner for COM pointers.
template <class T>
class Com {
public:
    Com() = default;
    explicit Com(T* p) : p_(p) {}
    Com(const Com& o) : p_(o.p_) { if (p_) p_->AddRef(); }
    Com& operator=(const Com& o) {
        if (this != &o) { reset(); p_ = o.p_; if (p_) p_->AddRef(); }
        return *this;
    }
    ~Com() { reset(); }
    void reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    T** out() { reset(); return &p_; }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
private:
    T* p_ = nullptr;
};

std::string bstr_to_utf8(BSTR b) {
    if (!b) return "";
    std::string s = w2u(b, (int)SysStringLen(b));
    SysFreeString(b);
    return s;
}

struct ControlType { int id; const char* name; };
const ControlType kTypes[] = {
    {50000, "Button"}, {50001, "Calendar"}, {50002, "CheckBox"}, {50003, "ComboBox"}, {50004, "Edit"},
    {50005, "Hyperlink"}, {50006, "Image"}, {50007, "ListItem"}, {50008, "List"}, {50009, "Menu"},
    {50010, "MenuBar"}, {50011, "MenuItem"}, {50012, "ProgressBar"}, {50013, "RadioButton"},
    {50014, "ScrollBar"}, {50015, "Slider"}, {50016, "Spinner"}, {50017, "StatusBar"}, {50018, "Tab"},
    {50019, "TabItem"}, {50020, "Text"}, {50021, "ToolBar"}, {50022, "ToolTip"}, {50023, "Tree"},
    {50024, "TreeItem"}, {50025, "Custom"}, {50026, "Group"}, {50027, "Thumb"}, {50028, "DataGrid"},
    {50029, "DataItem"}, {50030, "Document"}, {50031, "SplitButton"}, {50032, "Window"}, {50033, "Pane"},
    {50034, "Header"}, {50035, "HeaderItem"}, {50036, "Table"}, {50037, "TitleBar"}, {50038, "Separator"},
};

std::string type_name(int id) {
    for (auto& t : kTypes) if (t.id == id) return t.name;
    return "Type" + std::to_string(id);
}
int type_id(const std::string& name) {
    for (auto& t : kTypes) if (name == t.name) return t.id;
    return 0;
}

// ------------------------------------------------------------------ mouse / keyboard
// When the bot last sent a key, a click or a mouse move of its own (GetTickCount), so its own input is never taken for
// somebody at the computer typing (see user_input_age).
std::atomic<DWORD> g_own_input_tick{0};
void mark_own_input() { g_own_input_tick.store(GetTickCount()); }

void mouse_event_at(int x, int y, bool right, bool down, bool up) {
    SetCursorPos(x, y);
    mark_own_input();
    INPUT in[2];
    std::memset(in, 0, sizeof in);
    int n = 0;
    if (down) {
        in[n].type = INPUT_MOUSE;
        in[n].mi.dwFlags = right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
        ++n;
    }
    if (up) {
        in[n].type = INPUT_MOUSE;
        in[n].mi.dwFlags = right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
        ++n;
    }
    if (n) SendInput((UINT)n, in, sizeof(INPUT));
    mark_own_input();
}

void real_click(int x, int y, bool right) {
    SetCursorPos(x, y);
    mark_own_input();
    Sleep(40);                      // let Paltalk (Qt) see the pointer arrive before the button goes down
    mouse_event_at(x, y, right, true, false);
    Sleep(30);
    mouse_event_at(x, y, right, false, true);
    Sleep(40);
}

void key_event(WORD vk, bool up) {
    INPUT in;
    std::memset(&in, 0, sizeof in);
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyW(vk, 0);
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    SendInput(1, &in, sizeof(INPUT));
    mark_own_input();
}

void tap(WORD vk) {
    key_event(vk, false);
    key_event(vk, true);
    Sleep(10);
}

void type_unit(wchar_t unit) {
    INPUT in[2];
    std::memset(in, 0, sizeof in);
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wScan = unit;
    in[0].ki.dwFlags = KEYEVENTF_UNICODE;
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
    mark_own_input();
    Sleep(5);
}

// ------------------------------------------------------------------ the elements
struct Ctx {
    Com<IUIAutomation> uia;
};

class UiaElement : public UiElement {
public:
    UiaElement(std::shared_ptr<Ctx> ctx, Com<IUIAutomationElement> el, Hwnd top)
        : ctx_(std::move(ctx)), el_(std::move(el)), top_(top) {}

    std::string name() override {
        BSTR b = nullptr;
        if (FAILED(el_->get_CurrentName(&b))) return "";
        return bstr_to_utf8(b);
    }
    std::string class_name() override {
        BSTR b = nullptr;
        if (FAILED(el_->get_CurrentClassName(&b))) return "";
        return bstr_to_utf8(b);
    }
    std::string control_type() override {
        CONTROLTYPEID id = 0;
        if (FAILED(el_->get_CurrentControlType(&id))) return "";
        return type_name((int)id);
    }
    Rect rect() override {
        RECT r{0, 0, 0, 0};
        if (FAILED(el_->get_CurrentBoundingRectangle(&r))) return Rect();
        return Rect{(int)r.left, (int)r.top, (int)r.right, (int)r.bottom};
    }
    bool offscreen() override {
        BOOL off = FALSE;
        if (FAILED(el_->get_CurrentIsOffscreen(&off))) return true;
        return off != FALSE || rect().empty();
    }
    std::vector<ElementPtr> find_class(const std::string& cls) override {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_BSTR;
        std::wstring w = u2w(cls);
        v.bstrVal = SysAllocStringLen(w.c_str(), (UINT)w.size());
        Com<IUIAutomationCondition> cond;
        HRESULT hr = ctx_->uia->CreatePropertyCondition(kPropClassName, v, cond.out());
        VariantClear(&v);
        if (FAILED(hr)) return {};
        return find_all(kScopeDescendants, cond);
    }
    std::vector<ElementPtr> descendants(const std::string& type) override {
        Com<IUIAutomationCondition> cond;
        if (type.empty()) {
            if (FAILED(ctx_->uia->CreateTrueCondition(cond.out()))) return {};
        } else {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_I4;
            v.lVal = type_id(type);
            if (FAILED(ctx_->uia->CreatePropertyCondition(kPropControlType, v, cond.out()))) return {};
        }
        return find_all(kScopeDescendants, cond);
    }
    std::vector<ElementPtr> children() override {
        Com<IUIAutomationCondition> cond;
        if (FAILED(ctx_->uia->CreateTrueCondition(cond.out()))) return {};
        return find_all(kScopeChildren, cond);
    }
    void click(bool right) override {
        Rect r = rect();
        real_click((r.left + r.right) / 2, (r.top + r.bottom) / 2, right);
    }
    bool invoke() override {
        Com<IUnknown> unk;
        if (FAILED(el_->GetCurrentPattern(kPatternInvoke, unk.out())) || !unk) return false;
        Com<IUIAutomationInvokePattern> p;
        if (FAILED(unk->QueryInterface(kIidInvokePattern, reinterpret_cast<void**>(p.out()))) || !p) return false;
        return SUCCEEDED(p->Invoke());
    }
    void focus() override { el_->SetFocus(); }
    int toggle_state() override {
        Com<IUnknown> unk;
        if (SUCCEEDED(el_->GetCurrentPattern(kPatternToggle, unk.out())) && unk) {
            Com<IUIAutomationTogglePattern> p;
            if (SUCCEEDED(unk->QueryInterface(kIidTogglePattern, reinterpret_cast<void**>(p.out()))) && p) {
                ToggleState st = ToggleState_Off;
                if (SUCCEEDED(p->get_CurrentToggleState(&st))) return st == ToggleState_On ? 1 : 0;
            }
        }
        Com<IUnknown> leg;
        if (SUCCEEDED(el_->GetCurrentPattern(kPatternLegacy, leg.out())) && leg) {
            Com<IUIAutomationLegacyIAccessiblePattern> p;
            if (SUCCEEDED(leg->QueryInterface(kIidLegacyPattern, reinterpret_cast<void**>(p.out()))) && p) {
                DWORD state = 0;
                if (SUCCEEDED(p->get_CurrentState(&state))) return (state & 0x10) ? 1 : 0;     // STATE_SYSTEM_CHECKED
            }
        }
        return -1;
    }
    bool set_value(const std::string& utf8) override {
        Com<IUnknown> unk;
        if (FAILED(el_->GetCurrentPattern(kPatternValue, unk.out())) || !unk) return false;
        Com<IUIAutomationValuePattern> p;
        if (FAILED(unk->QueryInterface(kIidValuePattern, reinterpret_cast<void**>(p.out()))) || !p) return false;
        std::wstring w = u2w(utf8);
        BSTR b = SysAllocStringLen(w.c_str(), (UINT)w.size());
        HRESULT hr = p->SetValue(b);
        SysFreeString(b);
        return SUCCEEDED(hr);
    }
    std::string read_value() override {
        Com<IUnknown> unk;
        if (FAILED(el_->GetCurrentPattern(kPatternValue, unk.out())) || !unk) return "";
        Com<IUIAutomationValuePattern> p;
        if (FAILED(unk->QueryInterface(kIidValuePattern, reinterpret_cast<void**>(p.out()))) || !p) return "";
        BSTR v = nullptr;
        if (FAILED(p->get_CurrentValue(&v))) return "";
        return bstr_to_utf8(v);
    }
    std::string read_text() override {
        Com<IUnknown> unk;
        if (FAILED(el_->GetCurrentPattern(kPatternText, unk.out())) || !unk) return "";
        Com<IUIAutomationTextPattern> p;
        if (FAILED(unk->QueryInterface(kIidTextPattern, reinterpret_cast<void**>(p.out()))) || !p) return "";
        Com<IUIAutomationTextRange> range;
        if (FAILED(p->get_DocumentRange(range.out())) || !range) return "";
        BSTR t = nullptr;
        if (FAILED(range->GetText(2000, &t))) return "";
        return bstr_to_utf8(t);
    }
    Hwnd window() override { return top_; }
    std::string detail() override {
        Com<IUnknown> leg;
        if (FAILED(el_->GetCurrentPattern(kPatternLegacy, leg.out())) || !leg) return "";
        Com<IUIAutomationLegacyIAccessiblePattern> p;
        if (FAILED(leg->QueryInterface(kIidLegacyPattern, reinterpret_cast<void**>(p.out()))) || !p) return "";
        BSTR n = nullptr, v = nullptr;
        DWORD role = 0;
        p->get_CurrentName(&n);
        p->get_CurrentValue(&v);
        p->get_CurrentRole(&role);
        return "legacy=('" + bstr_to_utf8(n) + "', '" + bstr_to_utf8(v) + "', role=" + std::to_string((unsigned)role) + ")";
    }

private:
    std::vector<ElementPtr> find_all(int scope, const Com<IUIAutomationCondition>& cond) {
        std::vector<ElementPtr> out;
        Com<IUIAutomationElementArray> arr;
        if (FAILED(el_->FindAll((TreeScope)scope, cond.get(), arr.out())) || !arr) return out;
        int n = 0;
        arr->get_Length(&n);
        for (int i = 0; i < n; ++i) {
            Com<IUIAutomationElement> e;
            if (SUCCEEDED(arr->GetElement(i, e.out())) && e)
                out.push_back(std::make_shared<UiaElement>(ctx_, e, top_));
        }
        return out;
    }

    std::shared_ptr<Ctx> ctx_;
    Com<IUIAutomationElement> el_;
    Hwnd top_;
};

// ------------------------------------------------------------------ the driver
class RealUi : public UiDriver {
public:
    RealUi() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        com_started_ = SUCCEEDED(hr);          // S_FALSE (already started) also counts; the other error means a different mode
        ctx_ = std::make_shared<Ctx>();
        HRESULT c = CoCreateInstance(kClsidUIAutomation, nullptr, CLSCTX_INPROC_SERVER, kIidUIAutomation,
                                     reinterpret_cast<void**>(ctx_->uia.out()));
        if (FAILED(c) || !ctx_->uia) {
            throw std::runtime_error("Windows UI Automation isn't available (error 0x" + hex(c) + ")");
        }
    }
    ~RealUi() override {
        ctx_.reset();
        if (com_started_) CoUninitialize();
    }

    ElementPtr element_from_hwnd(Hwnd h) override {
        Com<IUIAutomationElement> el;
        if (FAILED(ctx_->uia->ElementFromHandle(reinterpret_cast<UIA_HWND>(h), el.out())) || !el) return nullptr;
        return std::make_shared<UiaElement>(ctx_, el, h);
    }
    std::vector<ElementPtr> popup_entries(Hwnd popup) override {
        std::vector<ElementPtr> out;
        ElementPtr root = element_from_hwnd(popup);
        if (!root) return out;
        for (auto& e : root->descendants("")) if (!trim(e->name()).empty()) out.push_back(e);
        return out;
    }
    void type_text(const std::string& utf8) override {
        std::wstring w = u2w(utf8);
        for (wchar_t c : w) type_unit(c);
    }
    void press(Key k) override {
        switch (k) {
            case Key::Escape: tap(VK_ESCAPE); break;
            case Key::Enter: tap(VK_RETURN); break;
            case Key::Backspace: tap(VK_BACK); break;
            case Key::Ctrl: tap(VK_CONTROL); break;
            case Key::SelectAll:
                key_event(VK_CONTROL, false);
                tap('A');
                key_event(VK_CONTROL, true);
                Sleep(10);
                break;
        }
    }
    void click_at(int x, int y) override { real_click(x, y, false); }
    void scroll_at(int x, int y, int notches) override {
        SetCursorPos(x, y);
        INPUT in;
        std::memset(&in, 0, sizeof in);
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = (DWORD)(notches * WHEEL_DELTA);
        SendInput(1, &in, sizeof(INPUT));
        mark_own_input();
    }
    bool capture(const Rect& r, Image& out) override {
        int w = r.width(), h = r.height();
        if (w <= 0 || h <= 0) return false;
        HDC screen = GetDC(nullptr);
        if (!screen) return false;
        HDC mem = CreateCompatibleDC(screen);
        BITMAPINFO bi;
        std::memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;                 // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        bool ok = false;
        if (bmp && bits) {
            HGDIOBJ old = SelectObject(mem, bmp);
            if (BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY)) {
                Image img(w, h);
                const uint8_t* src = static_cast<const uint8_t*>(bits);
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        const uint8_t* p = src + ((size_t)y * (size_t)w + (size_t)x) * 4;   // B G R x
                        uint8_t* d = img.px(x, y);
                        d[0] = p[2]; d[1] = p[1]; d[2] = p[0];
                    }
                out = std::move(img);
                ok = true;
            }
            SelectObject(mem, old);
        }
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return ok;
    }
    bool cursor(int& x, int& y) override {
        POINT p;
        if (!GetCursorPos(&p)) return false;
        x = (int)p.x; y = (int)p.y;
        return true;
    }
    void set_cursor(int x, int y) override { SetCursorPos(x, y); mark_own_input(); }
    double user_input_age() override {
        LASTINPUTINFO li;
        li.cbSize = sizeof li;
        li.dwTime = 0;
        if (!GetLastInputInfo(&li)) return 1e9;
        // Windows only says when the latest input of all was. If that is the bot's own (it lands a moment after it was
        // sent), somebody else's last input is the one seen before.
        const DWORD own = g_own_input_tick.load();
        if (own == 0 || (LONG)(li.dwTime - own) > 60) { user_tick_ = li.dwTime; user_seen_ = true; }
        if (!user_seen_) return 1e9;
        return (double)(DWORD)(GetTickCount() - user_tick_) / 1000.0;
    }
    void bring_to_front(Hwnd h) override {
        HWND w = reinterpret_cast<HWND>(h);
        if (!w) return;
        if (IsIconic(w)) {
            ShowWindow(w, SW_RESTORE);
            Sleep(300);
        }
        HWND fg = GetForegroundWindow();
        DWORD fg_thread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        DWORD me = GetCurrentThreadId();
        bool attached = fg_thread && fg_thread != me && AttachThreadInput(me, fg_thread, TRUE);
        BringWindowToTop(w);
        SetForegroundWindow(w);
        if (attached) AttachThreadInput(me, fg_thread, FALSE);
    }
    Hwnd foreground() override { return reinterpret_cast<Hwnd>(GetForegroundWindow()); }
    DWORD user_tick_ = 0;                // when somebody at the computer (not the bot) last typed or used the mouse
    bool user_seen_ = false;
    bool in_front(Hwnd h) override {
        HWND w = reinterpret_cast<HWND>(h);
        if (!w) return true;                                         // not known: nothing to compare with
        HWND fg = GetForegroundWindow();
        return fg && (fg == w || GetAncestor(fg, GA_ROOT) == w || GetAncestor(fg, GA_ROOTOWNER) == w || GetAncestor(w, GA_ROOT) == fg);
    }
    // Puts the line in through the clipboard and Ctrl+V - the one way Paltalk's box takes bold look-alike letters and emoji (typing
    // them in as key presses turned every letter into a row of one emoji, live 2026-12-14).
    //
    // Paltalk can act on the Ctrl+V a moment late. The old way put the clipboard back after 150 ms regardless, so a late paste took
    // whatever had been copied at the PC instead (live, 2026-12-14: a
    // row of 😂 somebody had copied went out instead of the bot's line). Now the line is "delayed rendered": a hidden window of the
    // bot's own owns the clipboard and hands the words over only when Paltalk asks for them - so it is known exactly when the paste
    // happened, and nothing is put back before then. Somebody copying something meanwhile is noticed (the bot's window loses the
    // clipboard) and the paste counts as failed; the caller then checks the box and never presses Enter on anything but its own line.
    // Everything that was on the clipboard (text, pictures, files...) is put back afterwards, unless something new was copied.
    struct PasteJob { std::wstring text; bool armed = false, rendered = false, lost = false, restoring = false; };
    static PasteJob*& paste_job() { static thread_local PasteJob* j = nullptr; return j; }
    static LRESULT CALLBACK paste_owner_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        PasteJob* j = paste_job();
        if (msg == WM_RENDERFORMAT) {
            if (j && wp == CF_UNICODETEXT) {
                put_clipboard(CF_UNICODETEXT, j->text.c_str(), (j->text.size() + 1) * sizeof(wchar_t));
                if (j->armed) j->rendered = true;     // (a clipboard viewer asking before Ctrl+V was pressed doesn't count)
            }
            return 0;
        }
        if (msg == WM_RENDERALLFORMATS) return 0;     // never left behind on the clipboard
        if (msg == WM_DESTROYCLIPBOARD) {
            if (j && !j->restoring) j->lost = true;   // somebody copied something else
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }
    bool paste_text(const std::string& utf8) override {
        for (int i = 0; i < 40; ++i) {                // a Ctrl / Shift / Alt / Windows key held (Ctrl+C in progress) is waited out
            bool held = false;
            for (int vk : {VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN}) if (GetAsyncKeyState(vk) & 0x8000) held = true;
            if (!held) break;
            Sleep(50);
        }
        static ATOM cls = 0;
        if (!cls) {
            WNDCLASSW wc{};
            wc.lpfnWndProc = paste_owner_proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"MtPasteOwner";
            cls = RegisterClassW(&wc);
        }
        HWND owner = CreateWindowExW(0, L"MtPasteOwner", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!owner) return false;
        PasteJob job;
        job.text = u2w(utf8);
        paste_job() = &job;
        std::vector<std::pair<UINT, std::vector<char>>> saved;
        bool set = false;
        if (OpenClipboard(owner)) {
            for (UINT f = EnumClipboardFormats(0); f != 0; f = EnumClipboardFormats(f)) {
                // GDI handles and "drawn by the owner" formats can't be copied as bytes; Windows makes them again from the others.
                if (f == CF_BITMAP || f == CF_ENHMETAFILE || f == CF_METAFILEPICT || f == CF_PALETTE || f == CF_OWNERDISPLAY ||
                    f == CF_DSPBITMAP || f == CF_DSPENHMETAFILE || f == CF_DSPMETAFILEPICT)
                    continue;
                HANDLE hd = GetClipboardData(f);
                if (!hd) continue;
                const SIZE_T n = GlobalSize(hd);
                const void* p = n ? GlobalLock(hd) : nullptr;
                if (!p) continue;
                saved.push_back({f, std::vector<char>((const char*)p, (const char*)p + n)});
                GlobalUnlock(hd);
            }
            job.restoring = true;                     // (emptying it is ours, not somebody copying)
            EmptyClipboard();
            SetClipboardData(CF_UNICODETEXT, nullptr);
            // Kept out of Windows' clipboard history (Win+V) and the cloud clipboard: it's the bot's line, not something copied.
            static const UINT no_history = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
            if (no_history) put_clipboard(no_history, "", 0);
            set = GetClipboardOwner() == owner && IsClipboardFormatAvailable(CF_UNICODETEXT);
            job.restoring = false;
            CloseClipboard();
        }
        auto pump = [&](DWORD ms) {
            const ULONGLONG until = GetTickCount64() + ms;
            MSG m;
            while (GetTickCount64() < until) {
                while (PeekMessageW(&m, owner, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
                if (job.rendered || job.lost) return;
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_ALLINPUT);
            }
        };
        if (set && !job.lost) {
            job.armed = true;
            mark_own_input();
            key_event(VK_CONTROL, false);
            tap('V');
            key_event(VK_CONTROL, true);
            pump(3000);                               // until Paltalk has asked for the words (or somebody copied something)
            if (job.rendered) Sleep(120);             // (the box takes them in)
        }
        // Put back what was there - only while the clipboard is still the bot's (nothing new copied meanwhile).
        if (!job.lost && GetClipboardOwner() == owner && OpenClipboard(owner)) {
            job.restoring = true;
            EmptyClipboard();
            for (auto& f : saved) put_clipboard(f.first, f.second.data(), f.second.size());
            CloseClipboard();
            job.restoring = false;
        }
        paste_job() = nullptr;
        DestroyWindow(owner);
        return job.rendered && !job.lost;
    }
    std::string focused() override {
        Com<IUIAutomationElement> el;
        if (FAILED(ctx_->uia->GetFocusedElement(el.out())) || !el) return "";
        UiaElement e(ctx_, el, 0);
        return e.control_type() + ", '" + e.class_name() + "'";
    }

private:
    static std::string hex(HRESULT hr) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%08X", (unsigned)hr);
        return buf;
    }

    static bool put_clipboard(UINT format, const void* data, size_t bytes) {
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes ? bytes : 1);
        if (!mem) return false;
        void* p = GlobalLock(mem);
        if (!p) { GlobalFree(mem); return false; }
        if (bytes) std::memcpy(p, data, bytes);
        GlobalUnlock(mem);
        if (!SetClipboardData(format, mem)) { GlobalFree(mem); return false; }
        return true;
    }

    std::shared_ptr<Ctx> ctx_;
    bool com_started_ = false;
};

}  // namespace

std::unique_ptr<UiDriver> make_ui() { return std::make_unique<RealUi>(); }

namespace {
class RealPlatform : public Platform {
public:
    RealPlatform() : ui_(make_ui()), api_(make_winapi()) {}       // UI first: it starts COM on this thread
    WinApi& api() override { return *api_; }
    UiDriver& ui() override { return *ui_; }
private:
    std::unique_ptr<UiDriver> ui_;
    std::unique_ptr<WinApi> api_;
};
}  // namespace

std::unique_ptr<Platform> make_platform() { return std::make_unique<RealPlatform>(); }

}  // namespace pal
