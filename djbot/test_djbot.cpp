// test_djbot.cpp - the DJ Bot's logic in a fake room (no Paltalk, no VirtualDJ needed).
//   g++ -specs=specs_nodm.txt -std=c++17 -O1 -Isrc -Idjbot -static -o t_dj.exe djbot/test_djbot.cpp djbot/dj_core.cpp src/util.cpp
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "dj_core.h"

namespace {
int failures = 0, checks = 0;
#define CHECK(cond) do { ++checks; if (!(cond)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { ++checks; const auto& _a = (a); const auto& _b = (b); if (!(_a == _b)) { ++failures; \
    std::printf("FAIL line %d: %s\n   got:  [%s]\n   want: [%s]\n", __LINE__, #a, std::string(_a).c_str(), std::string(_b).c_str()); } } while (0)

struct FakeRoom : pal::Room {
    std::vector<std::string> posts;
    bool fail = false;
    pal::Snapshot read() override { return {}; }
    pal::Result post(const std::string& text) override {
        if (fail) return {false, "the room is gone"};
        posts.push_back(text);
        return {true, ""};
    }
    // Dots: who is in the room, who is dotted, and the clicks the bot asked for.
    std::vector<std::string> people;
    std::set<std::string> dotted;
    std::vector<std::string> clicks;
    bool admin_account = true;           // the bot's own account is a room admin (else Paltalk's menu has no Restrict)
    int flaky = 0;                       // this many clicks say they failed although they went through
    pal::Result dot(const std::string& n) override { return act(n, true); }
    pal::Result undot(const std::string& n) override { return act(n, false); }
    std::vector<std::string> everyone() override { return people; }
    bool can_check_dot_state() const override { return true; }
    pal::Result dot_state(const std::string& n) override { return {true, dotted.count(n) ? "dotted" : "clear"}; }
    pal::Result act(const std::string& n, bool on) {
        clicks.push_back(std::string(on ? "dot " : "undot ") + n);
        if (!admin_account) return {false, "the menu had no Restrict entry"};
        pal::Result r{true, ""};
        r.already = on == (dotted.count(n) > 0);
        if (on) dotted.insert(n); else dotted.erase(n);
        if (flaky > 0) { --flaky; return {false, "the menu closed too soon"}; }
        return r;
    }
};

struct World {
    FakeRoom room;
    double t = 1000;
    long long wall = 1797698239 + 10;           // 10 s after the E-40 song was logged
    std::vector<std::string> log;
    dj::Bot bot{room, [this] { return t; }, [this] { return wall; },
                [this](const std::string& s, const std::string&) { log.push_back(s); }};
    void say(const std::string& who, const std::string& line) {
        pal::Command c;
        if (dj::Bot::own_command(who, line, c)) bot.handle(c);
    }
    std::string last() const { return room.posts.empty() ? "" : room.posts.back(); }
};

// What VirtualDJ wrote today (2026-12-19) - a song without tags, so the file's name is the song.
const char* const REAL_M3U =
    "#EXTVDJ:<time>08:37</time><lastplaytime>1797698239</lastplaytime><filesize>6153541</filesize><songlength>256.325</songlength>\r\n"
    "C:\\Users\\DJ\\Music\\E-40 My Shit Bang.mp3\r\n";
const char* const REAL_LIST = "VirtualDJ History 2026/12/19\r\n------------------------------\r\n08:37 : E - 40 My Shit Bang\r\n";

std::string m3u_line(const std::string& path, long long at, double len, const std::string& artist = "", const std::string& title = "") {
    std::string s = "#EXTVDJ:<time>09:00</time><lastplaytime>" + std::to_string(at) + "</lastplaytime><filesize>1</filesize>";
    if (!artist.empty()) s += "<artist>" + artist + "</artist>";
    if (!title.empty()) s += "<title>" + title + "</title>";
    s += "<songlength>" + std::to_string(len) + "</songlength>\n" + path + "\n";
    return s;
}

void test_parsing() {
    auto t = dj::parse_m3u(REAL_M3U);
    CHECK(t.size() == 1);
    if (t.size() == 1) {
        CHECK_EQ(t[0].song(), "E-40 My Shit Bang");
        CHECK_EQ(t[0].clock, "08:37");
        CHECK(t[0].played_at == 1797698239LL);
        CHECK_EQ(dj::length_text(t[0].length), "4:16");
    }
    // tags win over the file's name; XML escapes are undone; a remix is added once
    auto u = dj::parse_m3u("\xEF\xBB\xBF#EXTM3U\n" + m3u_line("D:\\x.mp3", 5, 200, "Earth, Wind &amp; Fire", "September") +
                           "#EXTVDJ:<lastplaytime>9</lastplaytime><artist>Daft Punk</artist><title>One More Time</title>"
                           "<remix>Radio Edit</remix>\nD:\\y.mp3\n"
                           "#EXTVDJ:<title>Hello (Club Mix)</title><remix>Club Mix</remix>\nD:\\z.mp3\n"
                           "E:\\plain_file_name.flac\n");
    CHECK(u.size() == 4);
    if (u.size() == 4) {
        CHECK_EQ(u[0].song(), "Earth, Wind & Fire - September");
        CHECK_EQ(u[1].song(), "Daft Punk - One More Time (Radio Edit)");
        CHECK_EQ(u[2].song(), "Hello (Club Mix)");
        CHECK_EQ(u[3].song(), "plain file name");
    }
    auto l = dj::parse_tracklist(REAL_LIST);
    CHECK(l.size() == 1);
    if (l.size() == 1) { CHECK_EQ(l[0].song(), "E - 40 My Shit Bang"); CHECK_EQ(l[0].clock, "08:37"); }
    // the second entry VirtualDJ wrote that morning: a video with no artist
    auto v = dj::parse_tracklist(std::string(REAL_LIST) + "08:41 :  - Party Intro\r\n09:02 : Artist Only - \r\n");
    CHECK(v.size() == 3);
    if (v.size() == 3) { CHECK_EQ(v[1].song(), "Party Intro"); CHECK_EQ(v[1].clock, "08:41"); CHECK_EQ(v[2].song(), "Artist Only"); }
    auto vm = dj::parse_m3u(std::string(REAL_M3U) +
        "#EXTVDJ:<time>08:41</time><lastplaytime>1797698474</lastplaytime><filesize>120442467</filesize><songlength>266.133</songlength>\r\n"
        "C:\\Users\\DJ\\Videos\\Party Intro.mp4\r\n");
    CHECK(vm.size() == 2);
    if (vm.size() == 2) { CHECK_EQ(vm[1].song(), "Party Intro"); CHECK_EQ(dj::length_text(vm[1].length), "4:26"); }
    CHECK_EQ(dj::length_text(3725), "1:02:05");
    CHECK_EQ(dj::length_text(0), "");
    CHECK_EQ(dj::xml_text("a &#233; &#x41; &bogus; &"), "a \xC3\xA9 A &bogus; &");
    CHECK_EQ(dj::cut_utf8("ab\xC3\xA9", 3), "ab");
    CHECK_EQ(dj::file_stem("C:/Music/50 Cent - In Da Club.mp3"), "50 Cent - In Da Club");
}

void test_connect_posts_the_song_still_playing() {
    World w;
    w.bot.history(dj::parse_m3u(REAL_M3U));
    CHECK(w.room.posts.size() == 1);
    CHECK_EQ(w.last(), "Now playing: E-40 My Shit Bang [4:16]");
    // the same history again: nothing new
    w.t += 30;
    w.bot.history(dj::parse_m3u(REAL_M3U));
    CHECK(w.room.posts.size() == 1);
}

void test_loaded_line_then_song() {
    World w;
    w.bot.announce("DJ Bot Loaded");
    w.bot.hold_posts(4);
    w.bot.history(dj::parse_m3u(REAL_M3U));
    CHECK(w.room.posts.size() == 1);            // the song waits 4 s after the Loaded line
    w.t += 3;
    w.bot.tick();
    CHECK(w.room.posts.size() == 1);
    w.t += 1.5;
    w.bot.tick();
    CHECK(w.room.posts.size() == 2);
    CHECK_EQ(w.last(), "Now playing: E-40 My Shit Bang [4:16]");
}

void test_connect_skips_a_finished_song() {
    World w;
    w.wall = 1797698239 + 600;                  // 10 minutes later: the 4:16 song is over
    w.bot.history(dj::parse_m3u(REAL_M3U));
    CHECK(w.room.posts.empty());
    // !song then says it was the last one played
    w.say("Bob", "!song");
    CHECK_EQ(w.last(), "Bob: the last song played was E-40 My Shit Bang (at 08:37).");
}

void test_new_songs_and_the_gap() {
    World w;
    w.bot.cfg.post_on_connect = false;
    std::string h = m3u_line("C:\\a.mp3", 100, 180, "A", "First");
    w.bot.history(dj::parse_m3u(h));
    CHECK(w.room.posts.empty());                // connect: not posted (post_on_connect off)
    w.t += 200;
    h += m3u_line("C:\\b.mp3", 300, 200, "B", "Second");
    w.wall = 310;
    w.bot.history(dj::parse_m3u(h));
    CHECK_EQ(w.last(), "Now playing: B - Second [3:20]");
    // two more songs come within the 15 s gap: only the newer is posted, once the gap is over
    w.t += 5;
    h += m3u_line("C:\\c.mp3", 320, 200, "C", "Third");
    w.bot.history(dj::parse_m3u(h));
    w.t += 2;
    h += m3u_line("C:\\d.mp3", 322, 200, "D", "Fourth");
    w.bot.history(dj::parse_m3u(h));
    CHECK(w.room.posts.size() == 1);
    w.t += 5;
    w.bot.tick();
    CHECK(w.room.posts.size() == 1);            // 12 s after the last post
    w.t += 4;
    w.bot.tick();
    CHECK(w.room.posts.size() == 2);
    CHECK_EQ(w.last(), "Now playing: D - Fourth [3:20]");
}

void test_same_song_again() {
    World w;
    w.bot.cfg.post_on_connect = false;
    std::string h = m3u_line("C:\\a.mp3", 100, 180, "A", "Song");
    w.bot.history(dj::parse_m3u(h));
    w.t += 100;
    h += m3u_line("C:\\b.mp3", 200, 180, "B", "Song");
    w.wall = 205;                                             // (VirtualDJ's clock: each song is read just after it is logged)
    w.bot.history(dj::parse_m3u(h));
    w.t += 100;
    h += m3u_line("C:\\B.MP3", 300, 180, "B", "Song");      // the same file again, 100 s later
    w.wall = 305;
    w.bot.history(dj::parse_m3u(h));
    CHECK(w.room.posts.size() == 1);
    w.t += 11 * 60;
    h += m3u_line("C:\\b.mp3", 1000, 180, "B", "Song");     // 11+ minutes later it is posted again
    w.wall = 1005;
    w.bot.history(dj::parse_m3u(h));
    CHECK(w.room.posts.size() == 2);
    // A song VirtualDJ logs long after it finished isn't posted as playing.
    h += m3u_line("C:\\c.mp3", 1010, 100, "C", "Old");
    w.wall = 1500;
    w.bot.history(dj::parse_m3u(h));
    CHECK(w.room.posts.size() == 2);
}

void test_commands() {
    World w;
    w.say("Ann", "!song");
    CHECK_EQ(w.last(), "Ann: nothing has played in VirtualDJ yet.");
    std::string h = m3u_line("C:\\a.mp3", w.wall - 5, 180, "A", "One") + m3u_line("C:\\b.mp3", w.wall - 4, 180, "B", "Two") +
                    m3u_line("C:\\c.mp3", w.wall - 3, 180, "C", "Three");
    w.bot.history(dj::parse_m3u(h));
    const size_t n = w.room.posts.size();
    w.t += 10;
    w.say("Ann", "!np");
    CHECK_EQ(w.last(), "Ann: Now playing: C - Three [3:00]");
    w.t += 1;
    w.say("Cat", "!song");                       // the same answer 1 s later isn't posted again
    CHECK(w.room.posts.size() == n + 1);
    w.t += 10;
    w.say("Cat", "!lastsongs");
    CHECK_EQ(w.last(), "Cat: the last 3 songs: 1. C - Three, 2. B - Two, 3. A - One");
    w.t += 10;
    w.say("Cat", "!dj off");
    CHECK_EQ(w.last(), "Cat: only the room's admins can use !dj off.");
    CHECK(w.bot.cfg.auto_post);
    bool saved = false;
    w.bot.settings_changed = [&] { saved = true; };
    w.say("sodadapimp", "!dj off");
    CHECK(!w.bot.cfg.auto_post);
    CHECK(saved);
    CHECK_EQ(w.last(), "sodadapimp: posting every new song is OFF (!np still works).");
    w.t += 10;
    w.say("Dee", "!dj");
    CHECK_EQ(w.last(), "Dee: posting every new song is OFF, the bot is running, 0 requests in the queue.");
    // off: a new song isn't posted
    const size_t before = w.room.posts.size();
    w.t += 30;
    h += m3u_line("C:\\d.mp3", w.wall, 180, "D", "Four");
    w.bot.history(dj::parse_m3u(h));
    CHECK(w.room.posts.size() == before);
    w.bot.cfg.admins = {"@Dee"};
    w.say("Dee", "!dj on");
    CHECK(w.bot.cfg.auto_post);
    w.t += 10;
    w.say("Eve", "!djhelp");
    CHECK(w.last().find("!np") != std::string::npos && w.last().find("!request") != std::string::npos);
    w.t += 10;
    w.say("Eve", "!dj banana");
    CHECK_EQ(w.last(), "Eve: use !dj on / off (posting every song) or !dj pause / resume (admins), or !dj to see how it is.");
    // not the DJ Bot's: never answered
    pal::Command c;
    CHECK(!dj::Bot::own_command("Eve", "!vote 2", c));
    CHECK(!dj::Bot::own_command("Eve", "song please", c));
    CHECK(dj::Bot::own_command("Eve", "!SONG", c) && c.cmd == "song");
    // commands switched off: they say so (but !djhelp still works)
    w.bot.cfg.commands = false;
    w.t += 10;
    w.say("Eve", "!song");
    CHECK_EQ(w.last(), "Eve: the DJ Bot's room commands are switched off in this room.");
}

void test_post_text() {
    World w;
    dj::Track t;
    t.path = "C:\\x.mp3";
    w.bot.cfg.line = "{title} by {artist} ({length})";
    CHECK_EQ(w.bot.line_for(t), "x by x");                   // no length: the empty brackets go
    w.bot.cfg.line = "";
    t.length = 61;
    CHECK_EQ(w.bot.line_for(t), "Now playing: x [1:01]");
    const auto B = pal::to_bold_unicode;
    // the song line's label, marked for bold: the template's words up to the first ':' or '!'
    CHECK_EQ(w.bot.line_for(t, true), "\x01Now playing:\x02 x [1:01]");
    w.bot.cfg.line = "{song} is on";                         // a template that starts with the song: no label
    CHECK_EQ(w.bot.line_for(t, true), "x is on");
    w.bot.cfg.line = "Spinning now {song}";                  // no ':' or '!': the words before the song
    CHECK_EQ(w.bot.line_for(t, true), "\x01Spinning now\x02 x");
    w.bot.cfg.line = "";
    // everything bold: the whole line in bold letters when it is short enough
    w.bot.cfg.bold = dj::Config::BOLD_ALL;
    w.bot.announce("Now");
    CHECK_EQ(w.last(), B("Now"));
    std::string longsong(150, 'a');
    w.bot.announce(longsong);                                // too long for all-bold and no label: plain
    CHECK_EQ(w.last(), longsong);
    dj::Track bigvon;                                        // too long for all-bold: just its label in bold
    bigvon.artist = "Big Von feat. Keak Da Sneak, The Jacka, Mickey Shiloh";
    bigvon.title = "Windows [Prod. By Traxamillion]";
    bigvon.length = 170;
    w.bot.announce(w.bot.line_for(bigvon, true));
    CHECK_EQ(w.last(), B("Now playing:") + " Big Von feat. Keak Da Sneak, The Jacka, Mickey Shiloh - Windows [Prod. By Traxamillion] [2:50]");
    // labels only: the label bold, the rest plain - however short the line
    w.bot.cfg.bold = dj::Config::BOLD_LABELS;
    w.bot.announce(w.bot.line_for(t, true));
    CHECK_EQ(w.last(), B("Now playing:") + " x [1:01]");
    w.bot.announce("Now");                                   // no label: plain
    CHECK_EQ(w.last(), "Now");
    w.bot.announce(w.bot.line_for(bigvon, true));
    CHECK_EQ(w.last(), B("Now playing:") + " Big Von feat. Keak Da Sneak, The Jacka, Mickey Shiloh - Windows [Prod. By Traxamillion] [2:50]");
    w.t += 10;
    w.say("Eve", "!djhelp");                                 // an answer: the name it is for
    CHECK(w.last().rfind(B("Eve:") + " DJ Bot: !np", 0) == 0);
    w.bot.history({bigvon}, true);                           // !np: the name and "Now playing:" bold
    w.t += 10;
    w.say("Eve", "!np");
    CHECK_EQ(w.last(), B("Eve:") + " " + B("Now playing:") + " Big Von feat. Keak Da Sneak, The Jacka, Mickey Shiloh - Windows [Prod. By Traxamillion] [2:50]");
    w.bot.cfg.bold = dj::Config::BOLD_NONE;
    w.t += 10;
    w.say("Eve", "!dj");
    CHECK_EQ(w.last(), "Eve: posting every new song is ON, the bot is running, 0 requests in the queue.");
    w.bot.announce(std::string(500, 'b'));                   // never longer than Paltalk takes
    CHECK(w.last().size() == dj::Bot::MAX_LINE_BYTES);
    // a post that fails is logged, nothing else
    w.room.fail = true;
    w.bot.announce("x");
    CHECK(!w.log.empty() && w.log.back().find("Couldn't post") == 0);
}

void test_unreadable_history() {
    World w;
    w.bot.history({}, false, "VirtualDJ isn't open");
    w.bot.history({}, false, "VirtualDJ isn't open");
    int said = 0;
    for (auto& l : w.log) if (l.find("Can't read") == 0) ++said;
    CHECK(said == 1);                                        // said once, not every second
    w.bot.history(dj::parse_m3u(REAL_M3U));
    CHECK(w.room.posts.size() == 1);
}
// ------------------------------------------------------------------ the decks (the DJ Bot's VirtualDJ plugin)
const char* const E40 = "C:\\Users\\DJ\\Music\\E-40 My Shit Bang.mp3";
const char* const DOT = "C:\\Users\\DJ\\Videos\\Party Intro.mp4";
const char* const CALI = "C:\\Music\\01 Track.mp3";

dj::Deck deck(int n, bool heard, const std::string& path, double pos = 30) {
    dj::Deck d;
    d.number = n;
    d.loaded = true;
    d.audible = heard;
    d.position = pos;
    d.track.path = path;
    d.track.deck = n;
    if (path == E40) { d.track.artist = "E"; d.track.title = "40 My Shit Bang"; d.track.length = 256.325; }   // VirtualDJ's guess
    else if (path == DOT) { d.track.title = "Party Intro"; d.track.length = 266.133; }
    else { d.track.artist = "2Pac"; d.track.title = "California Love"; d.track.length = 266; }
    return d;
}

dj::DeckLook look(std::vector<dj::Deck> decks) {
    dj::DeckLook L;
    L.ok = true;
    L.written_at = 1;
    L.decks = std::move(decks);
    return L;
}

void test_parse_decks() {
    // What the plugin wrote in the stand-in VirtualDJ (vdjplugin\test_host.cpp), 2026-12-19.
    const std::string file =
        "djbot_nowplaying 1\r\nwritten=1797700740\r\nseq=4\r\nplugin=1.0\r\nmode=timer\r\nactivedeck=2.000\r\n"
        "d1.loaded=1.000\r\nd1.audible=0.000\r\nd1.pos=0.500\r\nd1.moving=0\r\nd1.len=256.325\r\nd1.title=40 My Shit Bang\r\n"
        "d1.artist=E\r\nd1.remix=\r\nd1.path=C:\\Users\\DJ\\Music\\E-40 My Shit Bang.mp3\r\n"
        "d2.loaded=1.000\r\nd2.audible=1.000\r\nd2.pos=0.108\r\nd2.moving=1\r\nd2.len=266.133\r\nd2.title=California Love\r\n"
        "d2.artist=2Pac\r\nd2.remix=\r\nd2.path=C:\\Music\\2Pac - California Love.mp3\r\n"
        "d3.loaded=0.000\r\nd3.audible_hr=-2147467259\r\nd3.pos_hr=-2147467259\r\nd3.moving=0\r\nd3.len_hr=-2147467259\r\n"
        "end=1\r\n";
    dj::DeckLook L = dj::parse_decks(file);
    CHECK(L.ok && !L.closed && L.written_at == 1797700740LL);
    CHECK(L.decks.size() == 3);
    if (L.decks.size() == 3) {
        CHECK(L.decks[0].loaded && !L.decks[0].audible);
        CHECK_EQ(L.decks[0].track.song(), "E-40 My Shit Bang");          // VirtualDJ's made-up "E" / "40 My Shit Bang": the name
        CHECK(L.decks[1].audible && L.decks[1].number == 2);
        CHECK_EQ(L.decks[1].track.song(), "2Pac - California Love");
        CHECK(L.decks[1].position > 28.7 && L.decks[1].position < 28.8); // 0.108 of 266 s
        CHECK(!L.decks[2].loaded && !L.decks[2].audible);
    }
    CHECK(!dj::parse_decks(file.substr(0, file.size() - 8)).ok);         // half written
    CHECK(!dj::parse_decks("hello\nend=1\n").ok);                        // not the plugin's
    CHECK(dj::parse_decks("djbot_nowplaying 1\r\nwritten=5\r\nclosed=1\r\nend=1\r\n").closed);
    dj::Track tagged;                                                     // real tags are kept
    tagged.path = "C:\\Music\\01 Track.mp3";
    tagged.artist = "2Pac";
    tagged.title = "California Love";
    CHECK_EQ(tagged.song(), "2Pac - California Love");

    // The real VirtualDJ (2026-12-19 09:52, two decks on screen, the plugin as deck 2's effect): decks 3 and 4 answer with
    // deck 2's song at deck 2's spot. They are left out.
    const std::string real =
        "djbot_nowplaying 1\r\nwritten=1797702707\r\nseq=9\r\nplugin=1.1\r\nmode=timer\r\nactivedeck=2.000\r\n"
        "d1.loaded=1.000\r\nd1.audible=0.000\r\nd1.pos=0.104\r\nd1.moving=0\r\nd1.len=256.000\r\nd1.title=40 My Shit Bang\r\n"
        "d1.artist=E\r\nd1.path=C:\\Users\\DJ\\Music\\E-40 My Shit Bang.mp3\r\n"
        "d2.loaded=1.000\r\nd2.audible=1.000\r\nd2.pos=0.457\r\nd2.moving=1\r\nd2.len=266.000\r\nd2.title=Party Intro\r\n"
        "d2.path=C:\\Users\\DJ\\Videos\\Party Intro.mp4\r\n"
        "d3.loaded=1.000\r\nd3.audible=1.000\r\nd3.pos=0.457\r\nd3.moving=1\r\nd3.len=266.000\r\nd3.title=Party Intro\r\n"
        "d3.path=C:\\Users\\DJ\\Videos\\Party Intro.mp4\r\n"
        "d4.loaded=1.000\r\nd4.audible=1.000\r\nd4.pos=0.457\r\nd4.moving=1\r\nd4.len=266.000\r\nd4.title=Party Intro\r\n"
        "d4.path=C:\\Users\\DJ\\Videos\\Party Intro.mp4\r\n"
        "end=1\r\n";
    dj::DeckLook R = dj::parse_decks(real);
    CHECK(R.ok && R.decks.size() == 2);
    if (R.decks.size() == 2) {
        CHECK(R.decks[0].number == 1 && !R.decks[0].audible);
        CHECK(R.decks[1].number == 2 && R.decks[1].audible);
        CHECK_EQ(R.decks[1].track.song(), "Party Intro");
    }
}

void test_on_air() {
    double t = 0;
    long long wall = 1797700000;
    dj::OnAir oa([&] { return t; }, [&] { return wall; });
    oa.history(dj::parse_m3u(REAL_M3U));
    CHECK(oa.songs().size() == 1 && !oa.live());
    // The first look: E-40 has been heard for 46 s (a replay VirtualDJ never logged) - on air at once.
    CHECK(oa.decks(look({deck(1, true, E40, 46), deck(2, false, DOT, 0)})));
    CHECK(oa.live() && oa.songs().size() == 2);
    CHECK_EQ(oa.songs().back().song(), "E-40 My Shit Bang");
    CHECK(oa.songs().back().deck == 1 && oa.songs().back().played_at == wall - 46);
    // A long mix: deck 2 comes in while E-40 is still heard. It is the song playing 6 s after it is heard, not before.
    t += 1; wall += 1;
    CHECK(!oa.decks(look({deck(1, true, E40), deck(2, true, CALI, 0)})));
    t += 5; wall += 5;
    CHECK(!oa.decks(look({deck(1, true, E40), deck(2, true, CALI, 5)})));
    t += 1; wall += 1;
    CHECK(oa.decks(look({deck(1, true, E40), deck(2, true, CALI, 6)})));
    CHECK_EQ(oa.songs().back().song(), "2Pac - California Love");
    CHECK(oa.songs().back().deck == 2);
    CHECK(oa.on_air(oa.songs().back()));
    // E-40 fades out, California Love plays on: nothing new.
    t += 10; wall += 10;
    CHECK(!oa.decks(look({deck(2, true, CALI)})));
    // A song cued in the headphones (playing, volume down) and a 5 s scratch with the volume up never count.
    CHECK(!oa.decks(look({deck(1, false, DOT), deck(2, true, CALI)})));
    t += 1; oa.decks(look({deck(1, true, DOT), deck(2, true, CALI)}));
    t += 5; oa.decks(look({deck(1, true, DOT), deck(2, true, CALI)}));
    t += 1;
    CHECK(!oa.decks(look({deck(2, true, CALI)})));
    CHECK(oa.songs().size() == 3);
    // VirtualDJ logs California Love late: left out, the decks had it first.
    oa.history(dj::parse_m3u(std::string(REAL_M3U) + m3u_line(CALI, wall - 5, 266, "2Pac", "California Love")));
    CHECK(oa.songs().size() == 3);
    // Post it now: a song heard for 2 s is the one posted, and it counts as on air from then on.
    t += 30; wall += 30;
    oa.decks(look({deck(1, true, DOT, 0), deck(2, true, CALI)}));
    t += 2; wall += 2;
    dj::Track now;
    CHECK(oa.heard_now(now) && now.song() == "Party Intro");
    oa.adopt(now);
    CHECK(oa.songs().size() == 4);
    t += 8; wall += 8;
    CHECK(!oa.decks(look({deck(1, true, DOT), deck(2, true, CALI)})));   // (already the song on air)
    // VirtualDJ closes: the history alone again, without the same plays twice.
    oa.decks_gone();
    CHECK(!oa.live() && !oa.on_air(oa.songs().back()));
    CHECK(oa.songs().size() == 4);
}

void test_on_air_quick() {
    // A song heard by itself is on air after 2 s, not 8.
    double t = 0;
    long long wall = 1797700000;
    dj::OnAir oa([&] { return t; }, [&] { return wall; });
    auto at = [&](double s, std::vector<dj::Deck> d) { t += s; wall += (long long)s; return oa.decks(look(d)); };
    CHECK(!at(0, {deck(1, false, E40, 0)}));                          // (loaded, not playing yet)
    // A slip: a song plays for 1 s with the volume up, over nothing - never counts.
    CHECK(!at(1, {deck(1, false, E40, 0), deck(2, true, DOT, 0)}));
    CHECK(!at(1, {deck(1, false, E40, 0), deck(2, false, DOT)}));
    CHECK(oa.songs().empty());
    CHECK(!at(1, {deck(1, true, E40, 0)}));                           // the DJ starts E-40
    CHECK(!at(1, {deck(1, true, E40, 1)}));                           // 1 s: could still be a slip
    CHECK(at(1, {deck(1, true, E40, 2)}));                            // 2 s: on air
    CHECK_EQ(oa.songs().back().song(), "E-40 My Shit Bang");
    // A quick blend: California Love comes in, E-40 is gone 3 s later - on air at that moment, not at 6 s.
    CHECK(!at(60, {deck(1, true, E40), deck(2, true, CALI, 0)}));
    CHECK(!at(2, {deck(1, true, E40), deck(2, true, CALI, 2)}));
    CHECK(at(1, {deck(2, true, CALI, 3)}));
    CHECK_EQ(oa.songs().back().song(), "2Pac - California Love");
    // A cut: the DJ stops California Love and starts Party Intro - on air after 2 s.
    CHECK(!at(20, {deck(1, true, DOT, 0)}));
    CHECK(at(2, {deck(1, true, DOT, 2)}));
    CHECK_EQ(oa.songs().back().song(), "Party Intro");
    // A tease: E-40 over Party Intro for 7 s (counted), then pulled back. Party Intro never stopped: not a new play.
    const size_t n = oa.songs().size();
    CHECK(!at(30, {deck(1, true, DOT), deck(2, true, E40, 0)}));
    CHECK(at(7, {deck(1, true, DOT), deck(2, true, E40, 7)}));
    CHECK(!at(1, {deck(1, true, DOT)}));
    CHECK(!at(5, {deck(1, true, DOT)}));
    CHECK(oa.songs().size() == n + 1);
}

void test_bot_with_the_decks() {
    // What happened on 2026-12-19: VirtualDJ's history ended with Party Intro (08:41), while E-40 played on deck 1.
    World w;
    w.wall = 1797700000;
    dj::OnAir oa([&] { return w.t; }, [&] { return w.wall; });
    w.bot.onair = &oa;
    oa.history(dj::parse_m3u(std::string(REAL_M3U) + m3u_line(DOT, 1797698474, 266.133)));
    oa.decks(look({deck(1, true, E40, 46), deck(2, false, DOT, 0)}));
    w.bot.history(oa.songs());                               // Connect
    CHECK_EQ(w.last(), "Now playing: E-40 My Shit Bang [4:16]");
    CHECK(w.bot.still_playing(oa.songs().back()));
    w.t += 6;
    w.say("Bob", "!song");
    CHECK_EQ(w.last(), "Bob: Now playing: E-40 My Shit Bang [4:16]");
    // The DJ brings in Party Intro on deck 2 over E-40: posted 6 s after the room hears it (8 s: same post).
    auto step = [&](double s, std::vector<dj::Deck> d) {
        w.t += s; w.wall += (long long)s;
        if (oa.decks(look(d))) w.bot.history(oa.songs());
        w.bot.tick();
    };
    const size_t before = w.room.posts.size();
    step(20, {deck(1, true, E40), deck(2, true, DOT, 0)});
    step(4, {deck(1, true, E40), deck(2, true, DOT, 4)});
    CHECK(w.room.posts.size() == before);
    step(4, {deck(1, true, E40), deck(2, true, DOT, 8)});
    CHECK_EQ(w.last(), "Now playing: Party Intro [4:26]");
    // Post it now while a new song has been heard for 3 s: that song, at once - and not again 6 s on.
    step(30, {deck(1, true, CALI, 0), deck(2, true, DOT)});
    step(3, {deck(1, true, CALI, 3), deck(2, true, DOT)});
    CHECK(w.bot.post_now());
    CHECK_EQ(w.last(), "Now playing: 2Pac - California Love [4:26]");
    const size_t n = w.room.posts.size();
    step(6, {deck(1, true, CALI, 9), deck(2, true, DOT)});
    step(20, {deck(1, true, CALI, 29)});
    CHECK(w.room.posts.size() == n);
    // The music stops: !song tells the last song played.
    step(10, {});
    w.say("Bob", "!song");
    CHECK(w.last().find("Bob: the last song played was 2Pac - California Love (at ") == 0);
    w.say("Bob", "!lastsongs");
    CHECK(w.last().find("1. 2Pac - California Love, 2. Party Intro, 3. E-40 My Shit Bang") != std::string::npos);
    // ...and Announce (the window, the tray, !announce) says it the same way - not "Now playing" for a song that ended.
    CHECK(w.bot.post_now());
    CHECK(w.last().find("Last played: 2Pac - California Love (at ") == 0);
    CHECK(w.last().find("Now playing") == std::string::npos);
}

// ---- requests, VIPs, the soundboard, admin commands, VirtualDJ's orders
struct Orders {
    struct One { long long id; std::string action, words; };
    std::vector<One> sent;
    long long next = 1;
    bool up = true;
    void hook(dj::Bot& b) {
        b.send_order = [this](const std::string& a, const std::string& w, std::string& why) -> long long {
            if (!up) { why = "VirtualDJ isn't open"; return 0; }
            sent.push_back({next, a, w});
            return next++;
        };
    }
    std::string last() const { return sent.empty() ? "" : sent.back().action + " " + sent.back().words; }
    long long last_id() const { return sent.empty() ? 0 : sent.back().id; }
};

bool logged(const World& w, const std::string& text) {
    for (const auto& l : w.log) if (l.find(text) != std::string::npos) return true;
    return false;
}

void test_request_words() {
    CHECK(dj::same_request("California Love", "2Pac - California Love"));
    CHECK(dj::same_request("2pac california love", "2Pac feat. Dr. Dre - California Love (Official Video)"));
    CHECK(!dj::same_request("Love", "2Pac - California Love"));
    CHECK(!dj::same_request("California Dreamin", "2Pac - California Love"));
    CHECK(dj::same_request("e40 my shit bang", "E-40 My Shit Bang"));
    CHECK(dj::same_request("Don't Stop", "dont stop"));
    CHECK(dj::same_request("Hello", "hello"));
    CHECK(!dj::same_request("", "x"));
    CHECK(!dj::same_request("the", "The"));
    auto L = dj::parse_decks("djbot_nowplaying 1\nplugin=1.2\norders=1\nd1.loaded=1.000\nd1.title=X\nr=101|found|3\n"
                             "r=105|loaded|1|Dr. Dre - Still D.R.E.\nr=106|stale|\nend=1\n");
    CHECK(L.ok && L.orders && L.plugin == "1.2" && L.answers.size() == 3);
    if (L.answers.size() == 3) {
        CHECK(L.answers[1].id == 105);
        CHECK_EQ(L.answers[1].status, "loaded");
        CHECK_EQ(L.answers[1].detail, "1|Dr. Dre - Still D.R.E.");
        CHECK_EQ(L.answers[2].status, "stale");
    }
    auto old = dj::parse_decks("djbot_nowplaying 1\nplugin=1.1\nd1.loaded=1.000\nend=1\n");
    CHECK(old.ok && !old.orders && old.answers.empty());
    CHECK(dj::parse_decks("djbot_nowplaying 1\nr=1|found|3\n").answers.empty());     // (half a file)
    World w;
    w.bot.cfg.line = "NOW SPINNING: %TRACK%";
    dj::Track t;
    t.artist = "2Pac";
    t.title = "California Love";
    CHECK_EQ(w.bot.line_for(t), "NOW SPINNING: 2Pac - California Love");
    pal::Command c;
    CHECK(dj::Bot::own_command("Bob", "!request " + std::string(150, 'a'), c));
    CHECK(!dj::Bot::own_command("Bob", "!np " + std::string(40, 'a'), c));
    for (const char* v : {"!last", "!req x", "!requests", "!queue", "!myreq", "!myrequests", "!cancelreq all", "!airhorn", "!hype",
                          "!djhype", "!rewind", "!shoutout Ann", "!autoload", "!mixnow", "!skipreq", "!clearreq", "!announce"})
        CHECK(dj::Bot::own_command("Bob", v, c));
    // !last
    World x;
    dj::Track a, b;
    a.path = "C:\\Music\\Ice Cube - It Was A Good Day.mp3"; a.played_at = x.wall - 600; a.length = 200; a.clock = "09:00";
    b.path = "C:\\Music\\Nate Dogg - Regulate.mp3"; b.played_at = x.wall - 10; b.length = 200; b.clock = "09:10";
    x.say("Bob", "!last");
    CHECK_EQ(x.last(), "Bob: nothing has played in VirtualDJ yet.");
    x.t += 6;
    x.bot.history({a, b});
    CHECK_EQ(x.last(), "Now playing: Nate Dogg - Regulate [3:20]");
    x.say("Bob", "!last");
    CHECK_EQ(x.last(), "Bob: the song before this one was Ice Cube - It Was A Good Day (at 09:00).");
    CHECK_EQ(x.bot.previous_song(), "Ice Cube - It Was A Good Day");
}

void test_requests() {
    World w;
    w.bot.cfg.admins = {"Boss"};
    Orders o;
    o.hook(w.bot);
    int changed = 0;
    w.bot.requests_changed = [&] { ++changed; };
    dj::Track e;                                               // played 10 minutes ago
    e.path = "C:\\Music\\E-40 My Shit Bang.mp3"; e.played_at = w.wall - 600; e.length = 256; e.clock = "09:00";
    w.bot.history({e});
    CHECK(w.room.posts.empty());
    w.say("Bob", "!request 2Pac - California Love");
    CHECK(w.room.posts.empty());                               // (it waits for VirtualDJ's search)
    CHECK_EQ(o.last(), "search 2Pac - California Love");
    w.bot.order_answer(1, "found", "3");
    CHECK_EQ(w.last(), "Bob: got it - 2Pac - California Love is #1 in the queue (the DJ has it).");
    CHECK(w.bot.requests().size() == 1 && w.bot.requests()[0].found == 3);
    w.t += 6;
    w.say("Ann", "!req california love");
    CHECK_EQ(w.last(), "Ann: 2Pac - California Love is already in the queue (#1, Bob asked for it).");
    w.say("Bob", "!request \"Dr. Dre - Still D.R.E.\"");
    CHECK_EQ(o.last(), "search Dr. Dre - Still D.R.E.");
    w.bot.order_answer(2, "notfound", "0");
    CHECK_EQ(w.last(), "Bob: got it - Dr. Dre - Still D.R.E. is #2 in the queue (it isn't in the DJ's library - the DJ may not have it).");
    w.t += 6;
    w.say("Bob", "!request Snoop Dogg - Gin and Juice");
    CHECK_EQ(w.last(), "Bob: you have 2 requests in the queue already (2 each). !cancelreq takes one back.");
    w.say("Ann", "!request e40 my shit bang");
    CHECK_EQ(w.last(), "Ann: E-40 My Shit Bang was played 10 minutes ago - ask for it again in 35 minutes.");
    w.say("Boss", "!request e40 my shit bang");                // (admins: no waiting, no limit)
    w.bot.order_answer(3, "found", "1");
    CHECK_EQ(w.last(), "Boss: got it - e40 my shit bang is #3 in the queue (the DJ has it).");
    w.say("Cy", "!request");
    CHECK_EQ(w.last(), "Cy: say which song: !request Artist - Title");
    w.t += 6;
    w.say("Cy", "!requests");
    CHECK_EQ(w.last(), "Cy: the request queue (3): 1. 2Pac - California Love (Bob), 2. Dr. Dre - Still D.R.E. (Bob), 3. e40 my shit bang (Boss).");
    w.say("Bob", "!myreq");
    CHECK_EQ(w.last(), "Bob: your requests: #1 2Pac - California Love, #2 Dr. Dre - Still D.R.E.");
    w.say("Ann", "!myrequests");
    CHECK_EQ(w.last(), "Ann: you have no requests in the queue - !request Artist - Title asks for a song.");
    w.say("Bob", "!cancelreq");
    CHECK_EQ(w.last(), "Bob: took back Dr. Dre - Still D.R.E. (!cancelreq all takes back the rest.)");
    w.t += 6;
    w.say("Bob", "!cancelreq all");
    CHECK_EQ(w.last(), "Bob: took back your request.");
    w.t += 6;
    w.say("Bob", "!cancelreq");
    CHECK_EQ(w.last(), "Bob: you have no requests in the queue to take back.");
    CHECK(w.bot.requests().size() == 1);
    CHECK(changed >= 6);
    // VirtualDJ can't be asked: the answer comes at once
    o.up = false;
    w.say("Dee", "!request Warren G - Regulate");
    CHECK_EQ(w.last(), "Dee: got it - Warren G - Regulate is #2 in the queue.");
    // VirtualDJ never answers the search: answered without it
    o.up = true;
    w.say("Eve", "!request Tha Dogg Pound - Let's Play House");
    const size_t n = w.room.posts.size();
    w.t += 5;
    w.bot.tick();
    CHECK(w.room.posts.size() == n);
    w.t += 4;
    w.bot.tick();
    CHECK_EQ(w.last(), "Eve: got it - Tha Dogg Pound - Let's Play House is #3 in the queue.");
    // the song playing now
    dj::Track now;
    now.path = "C:\\Music\\Nate Dogg - Regulate.mp3"; now.played_at = w.wall; now.length = 240;
    w.t += 20;
    w.bot.history({e, now});
    w.say("Fay", "!request nate dogg regulate");
    CHECK_EQ(w.last(), "Fay: Nate Dogg - Regulate is playing right now!");
    // saved and read back
    World w2;
    w2.bot.load_requests(w.bot.requests_text());
    CHECK(w2.bot.requests().size() == 3);
    if (w2.bot.requests().size() == 3) {
        CHECK_EQ(w2.bot.requests()[0].song, "e40 my shit bang");
        CHECK_EQ(w2.bot.requests()[0].who, "Boss");
        CHECK(w2.bot.requests()[0].found == 1 && w2.bot.requests()[0].at == w.bot.requests()[0].at);
        CHECK_EQ(w2.bot.requests()[2].song, "Tha Dogg Pound - Let's Play House");
    }
    w2.bot.load_requests("\xEF\xBB\xBF" "djbot_requests 1\r\nBob\t1\t2\tx\r\n");               // (with a BOM, Windows line ends)
    CHECK(w2.bot.requests().size() == 1 && w2.bot.requests()[0].song == "x" && w2.bot.requests()[0].found == 2);
    w2.bot.load_requests("something else\nBob\t1\t2\tx\n");
    CHECK(w2.bot.requests().empty());
    // switched off
    w.bot.cfg.requests = false;
    w.say("Gus", "!request anything");
    CHECK_EQ(w.last(), "Gus: requests are switched off right now.");
}

void test_autoload_and_mix() {
    World w;
    w.bot.cfg.admins = {"Boss"};
    w.bot.cfg.auto_search = false;
    Orders o;
    o.hook(w.bot);
    w.bot.history({});                                         // (the first look: nothing played yet)
    w.say("Bob", "!request 2Pac - California Love");
    CHECK_EQ(w.last(), "Bob: got it - 2Pac - California Love is #1 in the queue.");
    CHECK(o.sent.empty());
    w.say("Ann", "!request Snoop Dogg - Gin and Juice");
    w.say("Bob", "!autoload");
    CHECK_EQ(w.last(), "Bob: only the room's admins can use !autoload.");
    w.say("Boss", "!autoload");
    CHECK_EQ(o.last(), "load 2Pac - California Love");
    const long long load_id = o.last_id();
    w.say("Boss", "!autoload");
    CHECK_EQ(w.last(), "Boss: a request is being loaded already - one moment.");
    w.bot.order_answer(load_id, "loaded", "1|2Pac - California Love");
    CHECK_EQ(w.last(), "Boss: loaded 2Pac - California Love onto deck 1 - Bob's request is up next.");
    CHECK(w.bot.requests().size() == 1 && w.bot.requests()[0].who == "Ann");
    // it comes on: the post says who asked for it
    dj::Track cali;
    cali.artist = "2Pac"; cali.title = "California Love"; cali.path = "C:\\Music\\2Pac - California Love.mp3";
    cali.played_at = w.wall; cali.length = 266;
    w.bot.history({cali});
    CHECK_EQ(w.last(), "Now playing: 2Pac - California Love [4:26] - requested by Bob");
    // a request that plays without Auto-load: off the queue, and said
    dj::Track gin;
    gin.path = "C:\\Music\\Snoop Dogg - Gin & Juice (feat. Dat Nigga Daz).mp3"; gin.played_at = w.wall + 200; gin.length = 211;
    w.wall += 200;
    w.t += 200;
    w.bot.history({cali, gin});
    CHECK(w.bot.requests().empty());
    CHECK_EQ(w.last(), "Now playing: Snoop Dogg - Gin & Juice (feat. Dat Nigga Daz) [3:31] - requested by Ann");
    CHECK(logged(w, "Ann's request (Snoop Dogg - Gin and Juice) is playing - taken off the queue."));
    // not in VirtualDJ: off the queue
    w.say("Cy", "!request Some Song Nobody Has");
    w.t += 6;
    w.say("Boss", "!autoload");
    w.bot.order_answer(o.last_id(), "notfound", "0");
    CHECK_EQ(w.last(), "Boss: Some Song Nobody Has (Cy's request) isn't in VirtualDJ - taken off the queue.");
    CHECK(w.bot.requests().empty());
    w.say("Boss", "!autoload");
    CHECK_EQ(w.last(), "Boss: the request queue is empty.");
    // both decks busy: it stays
    w.say("Cy", "!request Warren G - Regulate");
    w.say("Boss", "!autoload");
    w.bot.order_answer(o.last_id(), "busy", "both decks are playing");
    CHECK_EQ(w.last(), "Boss: both decks are playing - load Warren G - Regulate once one of them stops.");
    CHECK(w.bot.requests().size() == 1);
    // mixing
    w.say("Boss", "!mixnow");
    CHECK_EQ(o.last(), "mix ");
    w.bot.order_answer(o.last_id(), "mixing", "1|Dr. Dre - Still D.R.E.");
    CHECK_EQ(w.last(), "Boss: mixing into Dr. Dre - Still D.R.E. now (deck 1).");
    w.say("Boss", "!mixnow");
    w.bot.order_answer(o.last_id(), "empty", "2");
    CHECK_EQ(w.last(), "Boss: deck 2 is empty - load a song first (!autoload loads the top request).");
    w.say("Boss", "!mixnow");
    w.bot.order_answer(o.last_id(), "both", "1");
    CHECK_EQ(w.last(), "Boss: both decks are playing already.");
    w.say("Ann", "!mixnow");
    CHECK_EQ(w.last(), "Ann: only the room's admins can use !mixnow.");
    // VirtualDJ never answers
    w.say("Boss", "!mixnow");
    w.t += 16;
    w.bot.tick();
    CHECK_EQ(w.last(), "Boss: VirtualDJ didn't answer - is DJ Bot Now Playing still in one of the decks' effect slots?");
    o.up = false;
    w.say("Boss", "!mixnow");
    CHECK_EQ(w.last(), "Boss: can't reach VirtualDJ right now (VirtualDJ isn't open).");
    // from the window: the log, not the room
    const size_t n = w.room.posts.size();
    w.bot.mix_now();
    o.up = true;
    w.bot.autoload();
    w.bot.order_answer(o.last_id(), "loaded", "2|Warren G - Regulate");
    CHECK(w.room.posts.size() == n);
    CHECK(logged(w, "Can't reach VirtualDJ right now (VirtualDJ isn't open)."));
    CHECK(logged(w, "Loaded Warren G - Regulate onto deck 2 - Cy's request is up next."));
    w.bot.search("Ice Cube");
    CHECK_EQ(o.last(), "search Ice Cube");
    w.bot.order_answer(o.last_id(), "found", "7");
    CHECK(logged(w, "VirtualDJ looked for Ice Cube: 7 songs found."));
    CHECK(w.room.posts.size() == n);
    // a file without tags: the reply names it the way the post will (VirtualDJ's own answer cuts the name in two)
    w.say("Ivy", "!request E-40 - My Shit Bang");
    w.t += 6;
    w.bot.deck_songs = {{1, "E-40 My Shit Bang"}, {2, "Warren G - Regulate"}};
    w.say("Boss", "!autoload");
    w.bot.order_answer(o.last_id(), "loaded", "1|E - 40 My Shit Bang");
    CHECK_EQ(w.last(), "Boss: loaded E-40 My Shit Bang onto deck 1 - Ivy's request is up next.");
    w.say("Boss", "!mixnow");
    w.bot.order_answer(o.last_id(), "mixing", "1|E - 40 My Shit Bang");
    CHECK_EQ(w.last(), "Boss: mixing into E-40 My Shit Bang now (deck 1).");
    w.bot.deck_songs.clear();
    w.t += 6;
    // skip, clear, announce
    w.say("Boss", "!skipreq");
    CHECK_EQ(w.last(), "Boss: the request queue is empty.");
    w.say("Dee", "!request One");
    w.say("Eve", "!request Two Songs");
    w.t += 6;
    w.say("Boss", "!skipreq");
    CHECK_EQ(w.last(), "Boss: skipped One (Dee's request). Next up: Two Songs.");
    w.say("Fay", "!request Three Songs");
    w.say("Boss", "!clearreq");
    CHECK_EQ(w.last(), "Boss: cleared the request queue (2 requests).");
    CHECK(w.bot.requests().empty());
    w.t += 20;
    w.say("Boss", "!announce");
    CHECK_EQ(w.last(), "Now playing: Snoop Dogg - Gin & Juice (feat. Dat Nigga Daz) [3:31] - requested by Ann");
    w.say("Bob", "!announce");
    CHECK_EQ(w.last(), "Bob: only the room's admins can use !announce.");
    // the window's buttons
    w.say("Gus", "!request Four Songs");
    w.say("Hal", "!request Five Songs");
    CHECK(w.bot.remove_request(0) && w.bot.requests().size() == 1 && w.bot.requests()[0].who == "Hal");
    CHECK(!w.bot.remove_request(5));
    w.bot.clear_requests();
    CHECK(w.bot.requests().empty());
}

void test_soundboard_vips_pause() {
    World w;
    w.bot.cfg.admins = {"Boss"};
    w.bot.cfg.vips = {"Vee", "@Zed"};
    Orders o;
    o.hook(w.bot);
    w.bot.history({});
    w.say("Bob", "!airhorn");
    CHECK_EQ(w.last(), "Bob: only VIPs and admins can use the soundboard (!airhorn, !hype, !rewind, !shoutout).");
    size_t n = w.room.posts.size();
    w.say("Bob", "!hype");                                     // (another bot's !hype)
    CHECK(w.room.posts.size() == n && o.sent.empty());
    w.say("Vee", "!airhorn");
    CHECK_EQ(w.last(), "Vee hits the AIRHORN! BWAAP BWAAP BWAAAAP!");
    CHECK_EQ(o.last(), "pad 1");
    w.t += 5;
    w.say("Zed", "!rewind");
    CHECK_EQ(w.last(), "Zed: the soundboard is cooling down - 10 more seconds.");
    w.say("Boss", "!rewind");
    CHECK_EQ(w.last(), "REWIND! Boss says pull it up, selecta - run it back!");
    CHECK_EQ(o.last(), "pad 3");
    w.t += 11;
    w.say("Zed", "!hype");
    CHECK_EQ(w.last(), "Zed brings the HYPE! Make some noise in here!");
    CHECK_EQ(o.last(), "pad 2");
    w.t += 16;
    w.say("Vee", "!shoutout @Ann");
    CHECK_EQ(w.last(), "Vee sends a SHOUTOUT to @Ann from the DJ booth!");
    CHECK_EQ(o.last(), "pad 1");
    w.bot.order_answer(o.last_id(), "error", "a pad is 1 to 8");
    CHECK(logged(w, "VirtualDJ's sampler pad 1: error - a pad is 1 to 8"));
    w.t += 16;
    w.say("Vee", "!airhorn");
    w.bot.order_answer(o.last_id(), "refused", "VirtualDJ didn't take sampler_play");     // (no sound on the pad)
    CHECK(logged(w, "VirtualDJ didn't play sampler pad 1 - is there a sound on it? Put your sounds on VirtualDJ's sampler pads: "
                    "1 = airhorn, 2 = hype, 3 = rewind."));
    w.t += 16;
    w.say("Vee", "!djhype");
    CHECK_EQ(o.last(), "pad 2");
    w.t += 16;
    o.up = false;
    w.say("Vee", "!shoutout");                                 // (the line goes out without VirtualDJ)
    CHECK_EQ(w.last(), "SHOUTOUT to @Vee from the DJ booth!");
    w.t += 16;
    w.say("Vee", "!airhorn");
    CHECK_EQ(w.last(), "Vee: the soundboard can't reach VirtualDJ right now (VirtualDJ isn't open).");
    o.up = true;
    // VIP greetings
    n = w.room.posts.size();
    w.bot.heard("Bob");
    CHECK(w.room.posts.size() == n);
    const size_t orders_before = o.sent.size();
    w.bot.heard("Zed");
    CHECK_EQ(w.last(), "VIP IN THE BUILDING! Shoutout to @Zed!");
    CHECK(o.sent.size() == orders_before + 1 && o.last() == "pad 1");
    w.bot.heard("zed");
    CHECK(w.room.posts.size() == n + 1);
    w.bot.cfg.vip_line = "%USER% is in the house";
    w.bot.heard("Vee");
    CHECK_EQ(w.last(), "Vee is in the house");
    // paused
    w.say("Bob", "!dj pause");
    CHECK_EQ(w.last(), "Bob: only the room's admins can use !dj pause.");
    w.say("Boss", "!dj pause");
    CHECK_EQ(w.last(), "Boss: the DJ Bot is paused - nothing is posted by itself and only admins are answered. !dj resume starts it again.");
    CHECK(w.bot.paused());
    w.say("Bob", "!np");
    CHECK_EQ(w.last(), "Bob: the DJ Bot is paused right now.");
    w.say("Vee", "!airhorn");
    CHECK_EQ(w.last(), "Vee: the DJ Bot is paused right now.");
    w.bot.cfg.vips.push_back("Kay");
    n = w.room.posts.size();
    w.bot.heard("Kay");
    dj::Track t;
    t.path = "C:\\Music\\Ice Cube - Today Was A Good Day.mp3"; t.played_at = w.wall; t.length = 260;
    w.t += 30;
    w.bot.history({t});
    CHECK(w.room.posts.size() == n);                           // (no greeting, no post)
    w.say("Boss", "!dj");
    CHECK_EQ(w.last(), "Boss: posting every new song is ON, the bot is PAUSED, 0 requests in the queue.");
    w.say("Boss", "!dj resume");
    CHECK_EQ(w.last(), "Boss: the DJ Bot is running again.");
    CHECK(!w.bot.paused());
    w.say("Bob", "!djhelp");
    CHECK(w.last().find("Bob: DJ Bot: !np = the song now") == 0 && w.last().size() <= dj::Bot::MAX_LINE_BYTES);
    w.bot.heard("Kay");
    CHECK_EQ(w.last(), "Kay is in the house");
}

// !dot @name / !undot @name: admins only; the name is looked up in the room; the room is told what happened.
void test_dot_commands() {
    World w;
    w.bot.cfg.admins = {"Boss", "Ace"};
    w.room.people = {"Boss", "Ace", "SodaDaPimp", "Troll_King", "Bobby", "Bob", "B0bcat", "Jazz~Lady"};
    pal::Command c;
    // the parse: "!dot @name", "!dot name", "!DOT"; never "!dotty"
    CHECK(dj::Bot::own_command("Boss", "!dot @Troll_King", c) && c.cmd == "dot" && c.target == "@Troll_King");
    CHECK(dj::Bot::own_command("Boss", "!UNDOT troll", c) && c.cmd == "undot" && c.target == "troll");
    CHECK(dj::Bot::own_command("Boss", "!dot", c) && c.cmd == "dot" && c.target.empty());
    CHECK(!dj::Bot::own_command("Boss", "!dotty Bob", c));
    // not an admin: refused, nothing clicked
    w.say("Bob", "!dot @Troll_King");
    CHECK_EQ(w.last(), "Bob: only the room's admins can use !dot.");
    CHECK(w.room.clicks.empty());
    w.say("Bob", "!dot @Troll_King");                       // (not said again within 5 s)
    CHECK(w.room.posts.size() == 1);
    // an admin: dotted, the room is told
    w.say("Boss", "!dot @Troll_King");
    CHECK_EQ(w.last(), "Troll_King was dotted by Boss.");
    CHECK(w.room.dotted.count("Troll_King") == 1);
    w.say("Ace", "!dot troll_king");
    CHECK_EQ(w.last(), "Ace: Troll_King was already dotted.");
    w.say("Ace", "!undot @troll");                          // a part of the name, when only one person fits
    CHECK_EQ(w.last(), "Troll_King's dot was taken off by Ace.");
    CHECK(w.room.dotted.empty());
    w.say("Ace", "!undot Troll_King");
    CHECK_EQ(w.last(), "Ace: Troll_King wasn't dotted.");
    // the exact name wins; a look-alike; more than one fits; nobody fits
    w.say("Boss", "!dot @bob");
    CHECK_EQ(w.last(), "Bob was dotted by Boss.");
    w.say("Boss", "!dot jazz~lady");
    CHECK_EQ(w.last(), "Jazz~Lady was dotted by Boss.");
    w.say("Boss", "!undot @bo8");
    CHECK_EQ(w.last(), "Boss: bo8 isn't in the room.");
    w.say("Boss", "!dot @bobb");                            // Bobby (B0bcat squeezes to "bobcat": no)
    CHECK_EQ(w.last(), "Bobby was dotted by Boss.");
    w.say("Boss", "!undot @bob");
    CHECK_EQ(w.last(), "Bob's dot was taken off by Boss.");
    w.say("Boss", "!undot b0b");                            // "b0b" squeezes to "bob": Bob exactly - then Bobby, B0bcat start with it
    CHECK_EQ(w.last(), "Boss: Bob wasn't dotted.");
    w.say("Boss", "!dot @Nobody");
    CHECK_EQ(w.last(), "Boss: Nobody isn't in the room.");
    w.room.people.push_back("Bobcat99");
    w.say("Boss", "!dot bobca");
    CHECK_EQ(w.last(), "Boss: \"bobca\" fits more than one person: B0bcat or Bobcat99. Type more of the name.");
    // no name
    w.say("Boss", "!dot");
    CHECK_EQ(w.last(), "Boss: !dot needs a name - for example !dot @name.");
    w.say("Boss", "!undot @");
    CHECK_EQ(w.last(), "Boss: !undot needs a name - for example !undot @name.");
    // never the creator; admins on the list only when that's allowed
    const size_t clicks = w.room.clicks.size();
    w.say("Boss", "!dot sodadapimp");
    CHECK_EQ(w.last(), "Boss: SodaDaPimp made the DJ Bot - it won't dot them.");
    w.say("Boss", "!dot @ace");
    CHECK_EQ(w.last(), "Boss: Ace is an admin - the DJ Bot won't dot an admin.");
    CHECK(w.room.clicks.size() == clicks);
    w.bot.cfg.protect_admins = false;
    w.say("Boss", "!dot @ace");
    CHECK_EQ(w.last(), "Ace was dotted by Boss.");
    w.say("SodaDaPimp", "!undot ace");                      // (the creator is always an admin)
    CHECK_EQ(w.last(), "Ace's dot was taken off by SodaDaPimp.");
    // a click that says it failed although it went through: looked into, not said to have failed
    w.room.flaky = 1;
    w.say("Boss", "!dot @Troll_King");
    CHECK_EQ(w.last(), "Troll_King was dotted by Boss.");
    // the bot's account isn't a room admin: it says so
    w.room.admin_account = false;
    w.say("Boss", "!undot @Troll_King");
    CHECK(w.last().find("Boss: Troll_King couldn't be undotted right now") == 0 &&
          w.last().find("has to be an admin in this room") != std::string::npos);
    w.room.admin_account = true;
    // the room's list can't be read: the name as typed
    w.room.people.clear();
    w.say("Boss", "!undot @Troll_King");
    CHECK_EQ(w.last(), "Troll_King's dot was taken off by Boss.");
    // paused: admins still are answered
    w.bot.set_paused(true);
    w.say("Ace", "!dot Troll_King");
    CHECK_EQ(w.last(), "Troll_King was dotted by Ace.");
    w.bot.set_paused(false);
    // switched off: the DJ Bot says nothing (another bot answers), and !djhelp leaves them out
    w.bot.cfg.dot_commands = false;
    const size_t posts = w.room.posts.size();
    w.say("Boss", "!undot Troll_King");
    w.t += 10;
    w.say("Bob", "!dot Troll_King");
    CHECK(w.room.posts.size() == posts);
    w.say("Bob", "!djhelp");
    CHECK(w.last().find("!dot") == std::string::npos);
    w.bot.cfg.dot_commands = true;
    w.t += 10;
    w.say("Bob", "!djhelp");
    CHECK(w.last().find("!dot @name, !undot @name.") != std::string::npos && w.last().size() <= dj::Bot::MAX_LINE_BYTES);
    // the matching on its own
    std::vector<std::string> f;
    CHECK(dj::match_name("@ JAZZ~LADY", {"Jazz~Lady"}, f) == dj::NameMatch::Found && f[0] == "Jazz~Lady");
    CHECK(dj::match_name("ja", {"Jazz~Lady"}, f) == dj::NameMatch::None);              // (two letters could be anybody)
    CHECK(dj::match_name("", {"Jazz~Lady"}, f) == dj::NameMatch::None);
}}  // namespace

int main() {
    test_parsing();
    test_connect_posts_the_song_still_playing();
    test_loaded_line_then_song();
    test_connect_skips_a_finished_song();
    test_new_songs_and_the_gap();
    test_same_song_again();
    test_commands();
    test_post_text();
    test_unreadable_history();
    test_parse_decks();
    test_on_air();
    test_on_air_quick();
    test_bot_with_the_decks();
    test_request_words();
    test_requests();
    test_autoload_and_mix();
    test_soundboard_vips_pause();
    test_dot_commands();
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
