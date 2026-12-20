// paltalk.h - the DJ Bot's link to Paltalk: finds your open rooms, posts the bot's lines in a room, reads the room's chat for
// the DJ Bot's commands, and puts a dot on somebody (or takes it off) for !dot / !undot. All Windows calls go through
// platform.h.
//
// How it hooks in (no DLL injection, so antivirus and Paltalk updates leave it alone):
//   * for each open room Paltalk keeps a hidden "DlgGroupChat Window Class" window titled with the room name
//   * its RichEdit child posts a line to the room when it gets WM_SETTEXT
//   * its list child answers LVM_GETITEMCOUNT / LVM_GETITEMW (iImage 10 = on mic)
// Paltalk has no message for dotting, so that is done like by hand: right-click the nickname and click
// Restrict (or Remove Restrictions) - found through UI Automation and, for the entry Paltalk hides, a picture.
#pragma once
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "menupic.h"
#include "parse.h"
#include "platform.h"
#include "room.h"

namespace pal {

// Where Paltalk's windows and controls are, and the words of its right-click menu.
struct PaltalkCfg {
    std::vector<std::string> room_window_classes{"DlgGroupChat Window Class"};
    std::string process_name_contains = "paltalk";
    std::vector<std::string> ignore_window_titles{"Paltalk", "Paltalk NG", "Room Browser", "Settings"};
    std::vector<std::string> input_control_classes{"RichEdit20W", "RichEdit50W"};
    int input_control_index = 0;
    std::vector<std::string> list_control_classes{"SysListView32", "SysHeader32"};
    std::vector<int> mic_icons{10};
    std::string send_method = "auto";          // auto | settext | keyboard
    std::string send_encoding = "ansi";        // ansi | utf-8 | utf-16
    std::vector<std::string> restrict_menu_text{"Restrict", "Red dot", "Red-dot"};
    std::vector<std::string> unrestrict_menu_text{
        "Unrestrict", "Un-restrict", "Remove restriction", "Remove restrictions", "Lift restriction",
        "Lift restrictions", "Give mic back", "Remove red dot", "Undot", "Un-dot"};
    double menu_timeout_seconds = 2.5;
    double menu_settle_seconds = 0.3;
    std::string menu_anchor_text = "Bounce";
    double restrict_width_ratio = 1.3;
    bool restore_mouse = true;
};

struct RoomInfo {
    std::string name;
    Hwnd hook_hwnd = 0;
    Hwnd ui_hwnd = 0;
    unsigned pid = 0;
};

// The Paltalk rooms you have open.
std::vector<RoomInfo> list_rooms(const PaltalkCfg& cfg, WinApi& api);
// True for Paltalk's process - but not for this program, whose name also contains "Paltalk".
bool is_paltalk(WinApi& api, unsigned pid, const std::string& want);

// "Send &Message\tCtrl+M" -> "send message"
std::string menu_label(const std::string& text);

struct MenuPick {
    int index = -1;
    std::string action;            // "click", "already" or "missing"
    std::string state;             // what the menu says about the person: "dotted", "clear" or "" (can't tell)
};
// toggles: -1 unknown, 0 not checked, 1 checked.   want: "dot" or "undot"
MenuPick pick_menu_item(const std::vector<std::string>& labels, const std::vector<int>& toggles,
                        const std::string& want, const std::vector<std::string>& dot_words,
                        const std::vector<std::string>& undot_words);

struct MenuOutcome {
    bool ok = false;
    std::string detail;
    std::string action;            // click | already | nomenu | unreadable | missing | hidden
    std::string state;             // what the menu showed about the person: "dotted", "clear" or "" (couldn't tell)
};

// Choosing the right person among the rows that a name search leaves.
// True when `target` stands in `label` as a whole nickname, not as a part of a longer one ("Ann" is in "Ann (admin)" and in
// "1  Ann", but not in "AnnMarie" or "xAnn").
bool has_whole_nickname(const std::string& label, const std::string& target);
bool same_nickname(const std::string& label, const std::string& target);
struct RowChoice {
    int index = -1;                // which of the labels is the person (-1 = none can be told for sure)
    std::string problem;           // why not, in words
};
// labels: what each row shows ("" = unreadable). Never guesses between two people.
RowChoice choose_person_row(const std::vector<std::string>& labels, const std::string& target);

using LogFn = std::function<void(const std::string& text, const std::string& level)>;

class PaltalkRoom : public Room {
public:
    PaltalkRoom(PaltalkCfg cfg, WinApi& api, UiDriver& ui, LogFn log = nullptr, std::string logs_dir = "");

    Result connect(const RoomInfo& room);
    // Is the room's own window (or Paltalk's hidden window for it) there at all? Nothing is ever posted or clicked when it is not.
    bool room_open();
    void disconnect() override;
    Snapshot read() override;
    std::vector<std::string> everyone() override;          // every nickname in the room's list; empty when one of them can't be read
    std::vector<Command> poll_commands() override;
    Result post(const std::string& text) override;
    Result dot(const std::string& name) override { return member_action(name, "dot"); }
    Result undot(const std::string& name) override { return member_action(name, "undot"); }
    bool dismiss_error_box(const ElementPtr& root);     // clicks Ok on Paltalk's "Oops! Something went wrong" box
    // Opens the person's right-click menu, reads whether they are dotted, and closes it again without clicking anything.
    Result dot_state(const std::string& name) override { return member_action(name, "dot", true); }
    bool can_check_dot_state() const override { return true; }

    // Somebody at this computer is typing or clicking: the bot waits until they have stopped for this long before it takes
    // over Paltalk's window...
    static constexpr double HANDS_OFF_SECONDS = 0.7;
    // ...but a dot never waits more than this, and a line in the room no more than this.
    static constexpr double HANDS_OFF_MOST_DOT = 1.2;
    static constexpr double HANDS_OFF_MOST_POST = 2.5;
    // Closing the member search: how long to watch for it to go after a click on its X, and how many clicks at most.
    static constexpr double SEARCH_CLOSE_WAIT = 2.0;       // (it takes Paltalk about half a second)
    static constexpr int SEARCH_CLOSE_CLICKS = 3;

    // time and sleeping
    std::function<void(int)> sleep = [](int ms) { sleep_ms(ms); };
    std::function<double()> clock = []() { return monotonic(); };
    int settle_ms = 1000;           // Paltalk's developers: give it a moment after finding the list
    // A chat box whose length has not changed is not read again for this long (a whole chat history is slow to read).
    double chat_reread_seconds = 3.0;
    // The DJ Bot's hooks. own_command: a chat line that is one of the bot's own commands (who typed it, what they typed) -
    // true = put into `out`. heard: every line somebody typed in the room, as it comes. Both only read.
    std::function<bool(const std::string& sender, const std::string& message, Command& out)> own_command;
    std::function<void(const std::string& sender, const std::string& message)> heard;

    // the right-click menu
    MenuOutcome menu_click(const ElementPtr& el, const std::string& want, bool probe = false);

private:
    Result acquire(bool first);
    Hwnd find_hook_by_title(const std::string& name);
    bool title_of_this_room(const std::string& title, const std::vector<Hwnd>& tops);
    Result post_keyboard(const std::string& text);
    // Every line typed into the room is looked for in the chat afterwards. Once in a while Paltalk has sent such a line as a row of
    // one symbol, one for every character of it: such a line is sent once more, in plain letters through the bot's own text box,
    // and for a few minutes after that bold letters and emoji are left out. Nothing is ever sent again just because a line wasn't
    // seen.
    void expect_line(const std::string& text);
    void check_own_line(const std::string& line, const std::string& prev, ChatStyle style, double now);
    void settle_checks(double now);
    void remember_sent(const std::string& text);
    Result member_action(const std::string& name, const std::string& want, bool probe = false);
    Snapshot read_once(bool& steady);                 // one look at the user list; steady = false when the list moved during it
    std::string debug_dump(const ElementPtr& root, const std::string& note);

    std::vector<ElementPtr> uia_roots();
    std::vector<ElementPtr> find_class(const ElementPtr& root, const std::string& cls, bool visible = true);
    struct View { int left, top, right, bottom; };
    View view_rect(const ElementPtr& root);
    static bool inside(const ElementPtr& el, const View& v);
    std::vector<ElementPtr> rows(const ElementPtr& root);
    ElementPtr click_target(const ElementPtr& row);
    ElementPtr search_edit(const ElementPtr& root);
    ElementPtr search_button(const ElementPtr& root);
    std::string open_search(const ElementPtr& root);
    void close_search(const ElementPtr& root);
    bool fill_search(const ElementPtr& root, const std::string& text);   // the nickname into the search box, never elsewhere
    bool search_has_keyboard(const ElementPtr& edit);

    std::set<Hwnd> top_handles();
    void wait_menu(const std::set<Hwnd>& before, double timeout, double settle, std::vector<ElementPtr>& entries,
                   std::vector<Hwnd>& popups);
    bool popup_box(const std::vector<Hwnd>& popups, Rect& box);
    std::string save_menu_picture(const Image& shot, const std::string& prefix);
    MenuOutcome click_first_entry(const Rect& box, const std::string& want, bool probe, const std::string& seen);
    // What to do with the menu's first entry once it has been read ("clear" = Restrict, "dotted" = Remove Restrictions).
    MenuOutcome use_first_entry(const Rect& box, const MenuLine& line, const std::string& state, const std::string& want, bool probe);
    void front(const ElementPtr& el);
    double wait_for_hands_off(double most);
    void dump_tree(const ElementPtr& el, int depth, int max_depth, int& budget, std::vector<std::string>& lines,
                   bool with_detail);

    PaltalkCfg cfg_;
    WinApi& api_;
    UiDriver& ui_;
    LogFn log_;
    std::string logs_dir_;
    bool have_room_ = false;
    RoomInfo room_;
    Hwnd hook_ = 0, input_ = 0, list_ = 0;
    unsigned pid_ = 0;
    std::unique_ptr<ListSource> reader_;
    double last_reacquire_ = 0;
    // Whispers (to the room's admins, or to the bot's own account) show only in Paltalk's newer chat view, never in the hidden chat
    // box the rest of the chat is read from: that view is read too, for whispered commands. Nothing is clicked.
    void scan_chat_view();
    double chat_view_at_ = -1e9;
    bool chat_view_started_ = false;
    // The whispers among the chat view's new lines (the last `fresh` of `boxes`, top to bottom): each one that is a command
    // (own_command) is kept in whisper_cmds_ for poll_commands().
    struct ViewLine { long top = 0, bottom = 0; std::string text; };
    bool chat_at_bottom(const ElementPtr& root);   // is the chat view scrolled all the way down (the newest line on the screen)?
    std::vector<std::string> chat_view_seen_;      // the chat view's lines seen so far (chatview.h)
    void whispered_orders(const ElementPtr& root, const std::vector<ViewLine>& boxes, size_t fresh);
    std::vector<Command> whisper_cmds_;
    std::string own_nick_;                         // the bot's own Paltalk name, once a line of its own was seen in the chat
    std::vector<Hwnd> chat_;
    std::map<Hwnd, std::vector<std::string>> chat_seen_;
    std::map<Hwnd, long> chat_len_;                // length of each chat box the last time its text was read
    std::map<Hwnd, double> chat_read_at_;          // ...and when
    // When Paltalk leaves the room and joins it again (its connection dropped, say), it can put the room's earlier chat back into
    // the chat box - old commands too. Those must never be done a second time.
    std::map<Hwnd, double> chat_settle_until_;     // a chat box only just opened, emptied or filled again: until then, a lot of
                                                   // lines at once is earlier chat put back, not typing
    std::vector<std::string> chat_memory_;         // the room's latest chat lines, oldest first; kept when the room is found again
    std::set<std::string> chat_before_;            // the room's chat as it was when a box began to settle: a line from it is old
    void remember_chat(const std::vector<std::string>& cleaned_lines);
    void begin_settling(Hwnd box, double now);
    Snapshot last_snap_;                           // the newest good read of the room, so a dot need not read it again
    double last_snap_at_ = -1e9;
    bool menu_blind_ = false;                      // the last menu showed nothing readable, so waiting for entries is wasted
    std::vector<std::string> laps_;                // where the time of the current dot went
    double lap_t_ = 0;
    void lap(const char* label);
    std::vector<std::string> sent_;
    struct LineCheck {
        std::string text, words;                   // the line as typed, and its plain words (what it is known by in the chat)
        size_t u16 = 0, chars = 0;                 // its length in UTF-16 units and in characters
        double at = 0;                             // when it was typed
        double garbled_at = -1;                    // when a garbled row in its place was seen (-1: none)
        size_t garbled_count = 0;
        std::string garbled_symbol;
    };
    std::vector<LineCheck> checks_;
    std::string own_sender_;                       // the nickname the bot's own lines come under in the chat (learned from them)
    double plain_until_ = -1e9;                    // bold letters and emoji are left out until then (a line came out garbled)
    double last_plain_end_ = -1e9;
    std::vector<double> resent_at_;                // when garbled lines were sent again (a few in ten minutes at most)
    int lines_confirmed_ = 0, lines_unseen_ = 0, lines_garbled_ = 0, lines_resent_ = 0;
    bool told_confirmed_ = false, told_unseen_ = false;
};

// Class names of Paltalk's new (Qt) window, as UI Automation sees them.
extern const char* const CLS_TALKER;
extern const char* const CLS_MEMBER_ROW;
extern const char* const CLS_MEMBER_LIST;
extern const char* const CLS_QUEUE_TITLE;
extern const char* const CLS_USERNAME;
extern const char* const CLS_SEARCH;

}  // namespace pal
