// dj_core.h - the PALTALK DJ BOT: posts the song VirtualDJ is playing into a Paltalk room.
//
// Where the song comes from:
//  - The DJ Bot's VirtualDJ plugin (vdjplugin\djbot_vdj.cpp, in VirtualDJ's Plugins64\AutoStart): twice a second it writes what is
//    on each deck, and whether the audience hears it, into djbot_nowplaying.txt in VirtualDJ's folder. A song counts as on air
//    once its deck has been heard by itself for 2 seconds, or for 6 seconds while another deck is heard too (a mix; OnAir
//    below). This is the song playing right now.
//  - VirtualDJ's history, when the plugin isn't there: History\<date>.m3u and History\tracklist.txt in VirtualDJ's own folder
//    (AppData\Local\VirtualDJ, or Documents\VirtualDJ in older versions). VirtualDJ logs a song only a while after it starts,
//    and a replay sometimes not at all (seen 2026-12-19), so this is the fallback.
// The window's worker reads the decks about three times a second and the history once a second, and hands the songs to the Bot,
// which posts each new one.
//
// Everybody:   !np (!song, !nowplaying)  the song playing now      !last  the song before it      !lastsongs (!played)  the last 5
//              !request (!req) Artist - Title   ask the DJ for a song (into the request queue)
//              !requests (!queue)  the next 4 requests    !myreq (!myrequests)  yours    !cancelreq [all]  take yours back
//              !djhelp (!djcommands)
// VIPs and admins (the soundboard - VirtualDJ's sampler pads): !airhorn (pad 1)  !hype / !djhype (pad 2)  !rewind (pad 3)
//              !shoutout [name] (pad 1 and a shoutout line). VIPs: once every 15 seconds between them all; admins any time.
// Admins:      !autoload  the top request found in VirtualDJ and loaded onto the deck that isn't playing
//              !mixnow  mix over to the other deck      !skipreq  !clearreq  the queue      !announce  the song playing now
//              !dj on / off  posting every new song      !dj pause / resume  the whole bot (only admins are answered)
//              !dot @name / !undot @name  the dot on (or off) somebody in the room: Paltalk's own Restrict / Remove
//              Restrictions, clicked in the room's user list - the bot's Paltalk account has to be an admin of the room
// A VIP's first line in the room gets a greeting (and pad 1). VirtualDJ is told what to do through the plugin (djbot_orders.txt).
//
// Plain C++ (no Windows code): it talks to the room through pal::Room, so the tests run it in a fake room.
#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "room.h"
#include "util.h"

namespace dj {

struct Track {
    std::string path;                    // the file VirtualDJ played ("" when only tracklist.txt's line is known)
    std::string artist, title, remix;    // from the song's tags (VirtualDJ's history); "" when it has none
    std::string list_line;               // VirtualDJ's own words for it in tracklist.txt ("E - 40 My Shit Bang")
    double length = 0;                   // seconds (0 = not known)
    long long played_at = 0;             // when VirtualDJ put it in its history (Unix seconds; 0 = not known)
    std::string clock;                   // "08:37", as VirtualDJ wrote it (or when the decks showed it coming on)
    int deck = 0;                        // the deck it was heard on (0 = it comes from VirtualDJ's history)

    // What is posted: "Artist - Title (Remix)" from the tags; with no tags the file's own name ("E-40 My Shit Bang" - VirtualDJ
    // guesses an artist from a name like that and gets "E - 40 My Shit Bang"); else tracklist.txt's line.
    std::string song() const;
    std::string key() const;             // one entry of the history (the file and when it was played)
    std::string same_song() const;       // the same song played again (its file, or its name)
};

// VirtualDJ's history playlist (#EXTVDJ lines). Oldest first.
std::vector<Track> parse_m3u(const std::string& text);
// VirtualDJ's History\tracklist.txt ("08:37 : Artist - Title"). Oldest first.
std::vector<Track> parse_tracklist(const std::string& text);
std::string file_stem(const std::string& path);      // "C:\Music\E-40 My Shit Bang.mp3" -> "E-40 My Shit Bang"
std::string length_text(double seconds);              // 256.3 -> "4:16"   (0 -> "")
std::string xml_text(const std::string& s);           // "R&amp;B" -> "R&B"
// The longest start of `s` that is at most `bytes` long without cutting a letter in half.
std::string cut_utf8(const std::string& s, size_t bytes);

// One of VirtualDJ's decks, as the DJ Bot's VirtualDJ plugin wrote it.
struct Deck {
    int number = 0;
    bool loaded = false;
    bool audible = false;                // playing with its volume up: the audience hears it
    double position = -1;                // seconds into the song (-1 = not known)
    Track track;                         // path, artist, title, remix, length (VirtualDJ's own words for them)
};
// The plugin's answer to one of the bot's orders: "r=<number>|<status>|<details>".
struct OrderAnswer {
    long long id = 0;
    std::string status, detail;
};
struct DeckLook {
    bool ok = false;                     // it is the plugin's file, and whole
    long long written_at = 0;            // Unix seconds
    bool closed = false;                 // VirtualDJ was closing
    std::string plugin;                  // the plugin's version ("1.2")
    bool orders = false;                 // it takes orders (plugin 1.2 on VirtualDJ's window thread)
    std::vector<Deck> decks;
    std::vector<OrderAnswer> answers;    // its newest answers
};
DeckLook parse_decks(const std::string& text);   // djbot_nowplaying.txt
std::string local_clock(long long unix_seconds);  // "09:12"

// Which songs have played, newest last: VirtualDJ's history, with what the decks showed (the plugin) on top of it. A song is on
// air once its deck has been heard for ALONE_SECONDS with no other deck heard (a start, a cut, or the end of a mix), or for
// ON_AIR_SECONDS while another deck is heard too (a long mix: the one that came in last is the song playing). Shorter than
// that - a song cued with the volume up by mistake, a scratch or a tease over the song playing - never counts.
// While the decks can be read, history lines VirtualDJ wrote since then are left out: the decks had those songs first.
class OnAir {
public:
    OnAir(std::function<double()> clock, std::function<long long()> wall) : clock_(std::move(clock)), wall_(std::move(wall)) {}
    void history(const std::vector<Track>& h) { hist_ = h; rebuild(); }
    // A fresh look at the decks. true = a new song came on air.
    bool decks(const DeckLook& look);
    // The plugin stopped writing (VirtualDJ closed, or the plugin is gone): back to the history alone.
    void decks_gone();
    bool live() const { return live_; }
    const std::vector<Track>& songs() const { return songs_; }
    int version() const { return version_; }       // goes up each time songs() changes
    bool on_air(const Track& t) const;              // the decks show this song heard right now
    bool heard_now(Track& out) const;               // the song heard right now, even before ON_AIR_SECONDS (for Post it now)
    void adopt(const Track& t);                     // Post it now posted this one: it is the song on air
    static constexpr double ALONE_SECONDS = 2;      // heard by itself
    static constexpr double ON_AIR_SECONDS = 6;     // heard while another deck is heard too (was 8 before 2026-12-19)

private:
    struct Seen { std::string song; double since = 0; long long started = 0; Track track; };
    void rebuild();
    Track as_played(const Seen& s) const;
    std::function<double()> clock_;
    std::function<long long()> wall_;
    std::vector<Track> hist_, live_tracks_, songs_;
    std::map<int, Seen> seen_;                     // the decks heard right now
    bool live_ = false;
    long long live_since_ = 0;
    int version_ = 0;
};

// A song somebody asked for with !request.
struct Request {
    std::string who;                     // who asked
    std::string song;                    // what they typed ("2Pac - California Love")
    long long at = 0;                    // when (Unix seconds)
    int found = -1;                      // VirtualDJ's search found this many songs for it (-1 = not looked for)
};
// The words of a song's name, to tell two names of the same song apart from different songs: small letters and digits, without
// "the", "feat", "official video" and the like.
std::vector<std::string> song_words(const std::string& s);
// The same song? All the words of the shorter name (two or more, or the very same one word) are in the longer one - "California
// Love" is "2Pac - California Love" - or its letters run on inside the other's ("e40 my shit bang", "E-40 My Shit Bang").
bool same_request(const std::string& a, const std::string& b);

struct Config {
    bool auto_post = true;               // every new song is posted
    // How bold the posts are: plain letters; only the label at the front of each post in bold ("Now playing:", the name an
    // answer is for, "DJ Bot Loaded:"); or every post bold all the way through (a line too long for that
    // gets its label in bold instead - Paltalk drops a line bold all the way past ~110 letters). Paltalk takes bold letters
    // only typed into the room's own box, so with bold the room comes to the front for a moment (an emoji does the same).
    enum : int { BOLD_NONE = 0, BOLD_LABELS = 1, BOLD_ALL = 2 };
    int bold = BOLD_NONE;
    std::string line = "Now playing: {song} [{length}]";
    bool post_on_connect = true;         // on Connect, the song that is still playing is posted
    bool post_loaded = true, post_disconnected = true;
    bool commands = true;                // !song, !lastsongs, !djhelp are answered
    int gap_seconds = 15;                // two song posts at least this far apart (a newer song replaces one that's waiting)
    int repeat_minutes = 10;             // the same song played again within this long isn't posted again (0 = it is)
    std::vector<std::string> admins;     // may use the admin commands (SodaDaPimp, the creator, always may)
    std::string history_folder;          // VirtualDJ's History folder ("" = found by itself)
    // Requests and VIPs
    bool requests = true;                // !request takes songs into the queue
    int max_requests = 2;                // each person's requests in the queue at once (0 = no limit; admins: none)
    int replay_minutes = 45;             // a song played this recently can't be asked for again (0 = it can; admins always can)
    bool auto_search = true;             // each request is looked for in VirtualDJ (its search box), to tell whether the DJ has it
    std::vector<std::string> vips;       // may use the soundboard, and are greeted
    bool vip_greet = true;               // a VIP's first line in the room gets the greeting (and sampler pad 1)
    std::string vip_line = "VIP IN THE BUILDING! Shoutout to @{user}!";
    int sound_gap = 15;                  // seconds between soundboard commands from VIPs (admins: none)
    // !dot / !undot (admins only). Off: the DJ Bot leaves them to the other bots in the room and
    // says nothing, so the room doesn't get two answers.
    bool dot_commands = true;
    bool protect_admins = true;          // an admin on the list (and SodaDaPimp) can't be dotted with !dot
};

// Who a typed name means, out of the people in the room: the very name (big or small letters alike), else the same once
// look-alike letters are squeezed ("B0b" is "Bob"), else names it starts, else names it is part of (three letters or more).
// The first step that fits anybody decides. found: who fits (sorted when more than one).
enum class NameMatch { Found, Several, None };
NameMatch match_name(const std::string& typed, const std::vector<std::string>& people, std::vector<std::string>& found);

class Bot {
public:
    using LogFn = std::function<void(const std::string& text, const std::string& level)>;
    // clock: seconds that only go up (for gaps); wall: Unix seconds now (to compare with VirtualDJ's times).
    Bot(pal::Room& room, std::function<double()> clock, std::function<long long()> wall, LogFn log = nullptr);

    Config cfg;
    // What the decks show (the worker's; nullptr = VirtualDJ's history alone). Decides whether a song is still playing, and what
    // Post it now posts.
    OnAir* onair = nullptr;
    // An admin changed a setting in the room (!dj on / off): the window saves it.
    std::function<void()> settings_changed;
    // The request queue changed: the window saves it (djbot_requests.txt) and shows it.
    std::function<void()> requests_changed;
    // The song on each of VirtualDJ's decks, named the way the posts name it (the window fills it in from the plugin's file), so
    // "loaded ... onto deck 1" says the same name the post will ("E-40 My Shit Bang", not VirtualDJ's made-up "E - 40 My Shit Bang").
    std::map<int, std::string> deck_songs;
    // VirtualDJ, through the plugin: an order ("search", "load", "mix" or "pad" and its words) gets a number back, or 0 and `why`
    // when VirtualDJ can't take orders right now. The worker writes it into djbot_orders.txt and hands the answer to
    // order_answer().
    std::function<long long(const std::string& action, const std::string& words, std::string& why)> send_order;
    void order_answer(long long id, const std::string& status, const std::string& detail);

    bool is_admin(const std::string& nickname) const;
    bool is_vip(const std::string& nickname) const;      // on the VIP list (not admins, unless they are on it too)
    // Somebody typed a line in the room: a VIP's first line since Connect gets the greeting.
    void heard(const std::string& sender);
    // Paused: nothing is posted by itself and only admins are answered.
    bool paused() const { return paused_; }
    void set_paused(bool p, const std::string& by = "");
    // Is this chat line one of the DJ Bot's commands? (Given to PaltalkRoom::own_command.)
    static bool own_command(const std::string& sender, const std::string& message, pal::Command& out);
    void handle(const pal::Command& c);

    // The latest list of songs played (OnAir::songs(), or VirtualDJ's history; oldest first). ok = false: it couldn't be read,
    // `why` says why (nothing changes). The first look only learns what has played already: of that, at most the song still
    // playing is posted (post_on_connect). After that each new song is posted while it is still playing.
    void history(const std::vector<Track>& tracks, bool ok = true, const std::string& why = "");
    // Posts a song that is waiting for the gap after the last post, once the gap is over. Call it a few times a second.
    void tick();
    // From the window: posts the newest song now (false = nothing has played yet).
    bool post_now();
    void announce(const std::string& marked) { say(marked); }
    // The next song post waits at least this long (after the "Loaded" line, so the two don't go out in the same moment).
    void hold_posts(double seconds) { last_post_at_ = std::max(last_post_at_, clock_() - cfg.gap_seconds + seconds); }

    // The request queue (oldest first), and what the window's buttons do with it. From the window nothing goes into the room:
    // what happened goes into the log.
    const std::vector<Request>& requests() const { return requests_; }
    std::string requests_text() const;                   // saved in djbot_requests.txt
    void load_requests(const std::string& text);
    bool remove_request(size_t index);
    void clear_requests();
    void autoload(const std::string& who = "");          // who = "" : the window's button
    void mix_now(const std::string& who = "");
    void search(const std::string& song);                // VirtualDJ's search box
    bool busy_loading() const;                           // an Auto-load is waiting for VirtualDJ

    // For the window.
    bool have_song() const { return !tracks_.empty(); }
    std::string previous_song() const;                   // the song before the one playing ("" = none)
    Track now_playing() const { return tracks_.empty() ? Track{} : tracks_.back(); }
    std::vector<Track> recent(size_t n) const;     // newest first
    int posted_count() const { return posted_; }
    std::string waiting_song() const { return pending_ ? waiting_.song() : ""; }
    std::string last_posted() const { return last_posted_; }
    // The line a song is posted as (cfg.line filled in). marked: its label ("Now playing:") marked for bold (see say).
    std::string line_for(const Track& t, bool marked = false) const;
    // The decks show it heard (with the plugin), or else: judged by when VirtualDJ logged it and how long it is.
    bool still_playing(const Track& t) const;

    static constexpr double REPLY_GAP_SECONDS = 5;      // the same command is answered at most this often
    static constexpr size_t MAX_QUEUE = 50;             // requests waiting at once
    static constexpr size_t MAX_REQUEST_CHARS = 100;
    static constexpr double ORDER_WAIT_SECONDS = 15;    // VirtualDJ's answer to an order (a search answers within 8)
    static constexpr int PAD_AIRHORN = 1, PAD_HYPE = 2, PAD_REWIND = 3;
    static constexpr size_t MAX_LINE_BYTES = 400;       // Paltalk refuses a line longer than about 414 bytes
    static constexpr size_t MAX_ALL_BOLD_CHARS = 100;   // ...and drops a line that is bold all the way through past ~110 letters

private:
    struct Pending {
        std::string action;              // "search" (a request's), "load", "mix", "find" (the window's search)
        std::string who;                 // who to answer ("" = the window: the log)
        Request req;                     // the request it is for
        std::string reply;               // a request's answer, said once VirtualDJ has looked
        double at = 0;
    };
    void queue(const Track& t, const std::string& why);
    void post_track(const Track& t);
    void tell(const std::string& who, const std::string& text, const std::string& reply_key = "");
    void say(const std::string& text);
    void answer(const std::string& who, const std::string& text);     // the room (who said it) or, from the window, the log
    void request(const std::string& who, const std::string& song);
    void soundboard(const std::string& who, const std::string& verb, const std::string& arg);
    void dot_command(const std::string& who, bool dot, const std::string& arg);
    pal::Result dot_checked(const std::string& name, bool dot);   // a failure is looked into (and tried once more) before it's believed
    long long order(const std::string& action, const std::string& words, std::string& why);
    void finish(const Pending& p, const std::string& status, const std::string& detail);
    int find_request(const Request& r) const;            // its place in the queue (-1 = gone)
    void changed_queue();
    void check_orders();                                  // answers VirtualDJ never gave
    std::string request_list(size_t from, size_t n) const;

    pal::Room& room_;
    std::function<double()> clock_;
    std::function<long long()> wall_;
    LogFn log_;
    std::vector<Track> tracks_;          // the history as last read, oldest first
    bool first_look_ = true;
    std::string last_key_;               // the newest entry seen so far
    bool pending_ = false;
    Track waiting_;                      // a new song waiting for the gap
    double last_post_at_ = -1e9;
    std::map<std::string, double> posted_at_;      // same_song() -> clock() when it was posted
    std::map<std::string, double> replied_;        // reply_key -> clock() when it was answered
    int posted_ = 0;
    std::string last_posted_;
    std::string source_problem_;         // why VirtualDJ's history can't be read right now ("" = it can)
    bool paused_ = false;
    std::vector<Request> requests_;
    std::map<long long, Pending> orders_;              // sent to VirtualDJ, not answered yet
    std::set<std::string> greeted_;                    // VIPs greeted since Connect
    double sound_at_ = -1e9;                           // the last soundboard command from a VIP
    std::map<std::string, std::string> requested_by_;  // same_song() of a song a request brought on -> who asked
    std::vector<std::pair<std::string, std::string>> loaded_;   // what Auto-load put on a deck (VirtualDJ's name) -> who asked
};

}  // namespace dj
