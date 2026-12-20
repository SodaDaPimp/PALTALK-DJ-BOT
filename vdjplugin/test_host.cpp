// test_host.cpp - loads DJBotNowPlaying.dll the way VirtualDJ does (DllGetClassObject, then OnGetPluginInfo / OnLoad, a window
// thread with a message loop, then Release) and answers its questions with two made-up decks. Checks the file it writes and
// its log - as an AutoStart plugin, as a sound effect, both at once, and as a sound effect alone from Plugins64\SoundEffect.
// Built with Visual C++ by test_plugin.bat:  test_host.exe <folder that holds Plugins64\AutoStart and \SoundEffect>
#include "vdjPlugin8.h"
#include "vdjDsp8.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

// Deck 2 plays (and is heard); deck 1 holds a song and waits. Commands change it the way VirtualDJ would: a search, a load
// onto deck 1 (the song searched for), mix_now (deck 1 starts).
struct FakeVdj : IVdjCallbacks8 {
    int asked = 0, commands = 0;
    std::vector<std::string> sent;
    std::string searched, d1_path = "C:\\Music\\E-40 My Shit Bang.mp3", d1_title = "My Shit Bang", d1_artist = "E-40";
    bool d1_playing = false;
    double d1_pos = 0.5;
    HRESULT SendCommand(const char* c) override {
        ++commands;
        const std::string s = c;
        sent.push_back(s);
        if (s.rfind("search \"", 0) == 0 && s.size() > 9) searched = s.substr(8, s.size() - 9);
        if (s.find("deck 1 load") != std::string::npos && !searched.empty()) {
            d1_path = "C:\\Music\\" + searched + ".mp3"; d1_title = searched; d1_artist = "";
        }
        if (s.find("mix_now") != std::string::npos) d1_playing = true;
        return S_OK;
    }
    HRESULT GetInfo(const char* q, double* r) override {
        ++asked;
        const std::string s = q;
        if (s == "get_activedeck") { *r = 2; return S_OK; }
        if (s == "file_count") { *r = searched.find("nothing") != std::string::npos ? 0 : 3; return S_OK; }
        const bool d1 = s.rfind("deck 1 ", 0) == 0, d2 = s.rfind("deck 2 ", 0) == 0;
        if (!d1 && !d2) { *r = 0; return s.find("loaded") != std::string::npos ? S_OK : E_FAIL; }
        if (s.find("loaded") != std::string::npos) { *r = 1; return S_OK; }
        if (s.find("is_audible") != std::string::npos) { *r = d2 ? 1 : 0; return S_OK; }
        if (s == "deck 1 play" || s == "deck 2 play") { *r = d2 || d1_playing ? 1 : 0; return S_OK; }
        if (s.find("get_position") != std::string::npos) {
            static double p = 0.1;
            p += 0.001;
            if (d1 && d1_playing) d1_pos += 0.001;
            *r = d2 ? p : d1_pos;
            return S_OK;
        }
        if (s.find("get_songlength") != std::string::npos) { *r = d1 ? 256.325 : 266.133; return S_OK; }
        return E_NOTIMPL;
    }
    HRESULT GetStringInfo(const char* q, void* r, int size) override {
        ++asked;
        const std::string s = q;
        const bool d2 = s.rfind("deck 2 ", 0) == 0;
        std::string v;
        if (s.find("get_title") != std::string::npos) v = d2 ? "California Love" : d1_title;
        else if (s.find("get_artist") != std::string::npos) v = d2 ? "2Pac" : d1_artist;
        else if (s.find("get_remix") != std::string::npos) v = "";
        else if (s.find("get_filepath") != std::string::npos) v = d2 ? "C:\\Music\\2Pac - California Love.mp3" : d1_path;
        else return E_NOTIMPL;
        if (s.rfind("deck 1 ", 0) != 0 && !d2) return E_FAIL;
        strncpy_s((char*)r, size, v.c_str(), _TRUNCATE);
        return S_OK;
    }
    HRESULT DeclareParameter(void*, int, int, const char*, const char*, float) override { return S_OK; }
    HRESULT GetSongBuffer(int, int, short**) override { return E_NOTIMPL; }
};

typedef HRESULT(VDJ_API* GetClass)(const GUID&, const GUID&, void**);

static std::string read_all(const std::wstring& path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return "";
    std::string s;
    char b[4096];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
    fclose(f);
    return s;
}

// VirtualDJ's window thread runs its messages (the plugin's timer among them) for a while.
static void run_for(ULONGLONG ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    MSG msg;
    while (GetTickCount64() < until) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(10);
    }
    Sleep(300);
}

// The bot's orders file: o=<number>|<unix time>|<action>|<words>
static void write_orders(const std::wstring& path, const std::string& lines) {
    const std::string s = "djbot_orders 1\r\n" + lines + "end=1\r\n";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") || !f) return;
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
}

static std::string order(long long id, long long at, const char* action, const std::string& words) {
    return "o=" + std::to_string(id) + "|" + std::to_string(at) + "|" + action + "|" + words + "\r\n";
}

// Runs VirtualDJ's window thread until the plugin's file has the text (or the time is up).
static bool wait_for(const std::wstring& out, const std::string& text, ULONGLONG ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    MSG msg;
    while (GetTickCount64() < until) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (read_all(out).find(text) != std::string::npos) return true;
        Sleep(20);
    }
    return false;
}

static bool has(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v) if (x == s) return true;
    return false;
}

static long long seq_of(const std::string& text) {
    const size_t at = text.find("seq=");
    return at == std::string::npos ? -1 : std::atoll(text.c_str() + at + 4);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) { std::printf("usage: test_host <vdj folder>\n"); return 2; }
    const std::wstring home = argv[1];
    const std::wstring dll = home + L"\\Plugins64\\AutoStart\\DJBotNowPlaying.dll";
    const std::wstring fx_dll = home + L"\\Plugins64\\SoundEffect\\DJBotNowPlaying.dll";
    const std::wstring out = home + L"\\djbot_nowplaying.txt";
    const std::wstring log = home + L"\\djbot_plugin_log.txt";
    const std::wstring orders = home + L"\\djbot_orders.txt";
    DeleteFileW(out.c_str());
    DeleteFileW(orders.c_str());
    DeleteFileW(log.c_str());
    int failed = 0;
    auto check = [&](bool ok, const char* what) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++failed; };

    // VirtualDJ's window thread: make it a GUI thread with a message loop, like VirtualDJ's.
    HWND main = CreateWindowExW(0, L"STATIC", L"fake vdj", 0, 0, 0, 10, 10, nullptr, nullptr, nullptr, nullptr);
    check(main != nullptr, "fake VirtualDJ window");

    std::printf("-- as an AutoStart plugin\n");
    HMODULE m = LoadLibraryW(dll.c_str());
    check(m != nullptr, "the DLL loads");
    if (!m) return 1;
    auto get = (GetClass)GetProcAddress(m, "DllGetClassObject");
    check(get != nullptr, "DllGetClassObject is exported");
    void* obj = nullptr;
    const GUID wrong = {1, 2, 3, {4, 5, 6, 7, 8, 9, 10, 11}};
    check(get(CLSID_VdjPlugin8, wrong, &obj) != NO_ERROR, "refuses a plugin type it isn't (a video effect, ...)");
    check(get(CLSID_VdjPlugin8, IID_IVdjPluginBasic8, &obj) == NO_ERROR && obj, "gives a basic plugin");
    auto* p = static_cast<IVdjPlugin8*>(obj);
    FakeVdj fake;
    p->cb = &fake;
    p->hInstance = m;

    TVdjPluginInfo8 info{};
    check(p->OnGetPluginInfo(&info) == S_OK && info.PluginName && std::strcmp(info.PluginName, "DJ Bot Now Playing") == 0,
          "OnGetPluginInfo names it");
    check(p->OnLoad() == S_OK, "OnLoad");
    run_for(2200);
    const std::string text = read_all(out);
    std::printf("---- %ls\n%s----\n", out.c_str(), text.c_str());
    check(text.rfind("djbot_nowplaying 1", 0) == 0, "the file starts with its name");
    check(text.find("plugin=1.2") != std::string::npos, "plugin 1.2");
    check(text.find("d2.playing=1.000") != std::string::npos && text.find("d1.playing=0.000") != std::string::npos, "deck 2 plays, deck 1 waits");
    check(text.find("orders=1") != std::string::npos, "it takes orders (on the window thread)");
    check(text.find("mode=timer") != std::string::npos, "asks on the window thread (timer)");
    check(text.find("d2.audible=1.000") != std::string::npos, "deck 2 is heard");
    check(text.find("d1.audible=0.000") != std::string::npos, "deck 1 isn't");
    check(text.find("d2.title=California Love") != std::string::npos && text.find("d2.artist=2Pac") != std::string::npos, "deck 2's song");
    check(text.find("d2.moving=1") != std::string::npos && text.find("d1.moving=0") != std::string::npos, "deck 2 is moving, deck 1 not");
    check(text.find("d1.path=C:\\Music\\E-40 My Shit Bang.mp3") != std::string::npos, "deck 1's file");
    check(text.find("d3.loaded=0.000") != std::string::npos, "deck 3 is empty");
    check(text.find("end=1") != std::string::npos, "the file is whole");
    check(fake.asked > 40, "it asked a few times");

    std::printf("-- and as a sound effect at the same time (one reader)\n");
    void* obj2 = nullptr;
    check(get(CLSID_VdjPlugin8, IID_IVdjPluginDsp8, &obj2) == NO_ERROR && obj2, "gives a sound effect");
    auto* fx = static_cast<IVdjPluginDsp8*>(obj2);
    FakeVdj fake2;
    fx->cb = &fake2;
    fx->hInstance = m;
    TVdjPluginInfo8 info2{};
    check(fx->OnGetPluginInfo(&info2) == S_OK && std::strcmp(info2.PluginName, "DJ Bot Now Playing") == 0, "the effect has the same name");
    check(fx->OnLoad() == S_OK && fx->OnStart() == S_OK, "the effect loads and switches on");
    float buffer[512], same_buffer[512];
    for (int i = 0; i < 512; ++i) buffer[i] = same_buffer[i] = (float)std::sin(i * 0.05) * 0.8f;
    check(fx->OnProcessSamples(buffer, 256) == S_OK && std::memcmp(buffer, same_buffer, sizeof buffer) == 0,
          "the sound goes through untouched");
    run_for(1200);
    check(fake2.asked == 0, "only one copy asks VirtualDJ");
    const long long seq1 = seq_of(read_all(out));

    std::printf("-- the AutoStart copy goes; the effect keeps it reading\n");
    p->Release();
    run_for(1500);
    const std::string after = read_all(out);
    check(after.find("closed=1") == std::string::npos, "not closed while the effect is still loaded");
    check(seq_of(after) > seq1, "still writing");
    check(fake2.asked > 0, "the effect's copy asks now");
    check(after.find("d2.title=California Love") != std::string::npos, "deck 2's song, through the effect");

    std::printf("-- the effect goes too\n");
    fx->OnStop();
    fx->Release();
    Sleep(200);
    check(read_all(out).find("closed=1") != std::string::npos, "on the last Release it says VirtualDJ closed");
    void* obj3 = nullptr;
    get(CLSID_VdjPlugin8, IID_IVdjPluginDsp8, &obj3);
    static_cast<IVdjPlugin8*>(obj3)->Release();                     // (a copy VirtualDJ only looked at: never loaded)
    run_for(700);
    check(read_all(out).find("closed=1") != std::string::npos, "a copy that never loaded changes nothing");
    check(fake.commands == 0 && fake2.commands == 0, "it never sent VirtualDJ a command");
    FreeLibrary(m);

    std::printf("-- as a sound effect alone, from Plugins64\\SoundEffect\n");
    DeleteFileW(out.c_str());
    HMODULE m2 = LoadLibraryW(fx_dll.c_str());
    check(m2 != nullptr, "the DLL loads from SoundEffect");
    if (!m2) return 1;
    auto get2 = (GetClass)GetProcAddress(m2, "DllGetClassObject");
    void* obj4 = nullptr;
    check(get2(CLSID_VdjPlugin8, IID_IVdjPluginDsp8, &obj4) == NO_ERROR && obj4, "gives a sound effect");
    auto* fx2 = static_cast<IVdjPluginDsp8*>(obj4);
    FakeVdj fake3;
    fx2->cb = &fake3;
    fx2->hInstance = m2;
    check(fx2->OnLoad() == S_OK, "OnLoad (put in an effect slot, not switched on)");
    run_for(1500);
    const std::string alone = read_all(out);
    check(alone.find("mode=timer") != std::string::npos && alone.find("d2.title=California Love") != std::string::npos,
          "writes the decks into VirtualDJ's folder (two above SoundEffect)");
    check(fake3.commands == 0, "no commands until the bot gives an order");

    std::printf("-- orders from the bot\n");
    long long now = (long long)std::time(nullptr);
    std::string sent_orders = order(101, now, "search", "2Pac \"California\" Love") + order(102, now - 100, "search", "an old one") +
                              order(103, now, "pad", "2") + order(104, now, "eject", "1");
    write_orders(orders, sent_orders);
    check(wait_for(out, "r=103|", 8000), "the orders are answered");
    std::string o = read_all(out);
    std::printf("---- answers\n");
    for (size_t at = o.find("\nr="); at != std::string::npos; at = o.find("\nr=", at + 2))
        std::printf("   %s\n", o.substr(at + 1, o.find('\r', at) - at - 1).c_str());
    check(o.find("r=101|found|3") != std::string::npos, "the search found 3 songs");
    check(o.find("r=102|stale|") != std::string::npos, "an order older than 20 s is never carried out");
    check(o.find("r=103|played|2") != std::string::npos, "sampler pad 2 played");
    check(o.find("r=104|unknown|") != std::string::npos, "an order it doesn't know: nothing done");
    check(fake3.sent.size() == 2 && has(fake3.sent, "search \"2Pac California Love\"") && has(fake3.sent, "sampler_play 2"),
          "VirtualDJ was sent exactly the search (quotes taken out) and the pad");

    std::printf("-- load a song onto the deck that isn't playing\n");
    now = (long long)std::time(nullptr);
    sent_orders += order(105, now, "load", "Dr. Dre - Still D.R.E.");                     // (the file keeps the old orders)
    write_orders(orders, sent_orders);
    check(wait_for(out, "r=105|", 8000), "the load is answered");
    o = read_all(out);
    check(o.find("r=105|loaded|1|Dr. Dre Still D.R.E.") != std::string::npos, "loaded onto deck 1 (deck 2 is on air)");
    check(has(fake3.sent, "search \"Dr. Dre Still D.R.E.\"") &&
          has(fake3.sent, "browser_window 'songs' & browser_scroll 'top' & deck 1 load"), "searched, then loaded the top song");
    check(fake3.sent.size() == 4, "the old orders weren't done again");
    check(wait_for(out, "d1.path=C:\\Music\\Dr. Dre Still D.R.E..mp3", 2000), "deck 1 shows the new song");

    std::printf("-- mix over to it\n");
    now = (long long)std::time(nullptr);
    sent_orders += order(106, now, "mix", "");
    write_orders(orders, sent_orders);
    check(wait_for(out, "r=106|", 8000), "the mix is answered");
    check(read_all(out).find("r=106|mixing|1|Dr. Dre Still D.R.E.") != std::string::npos && has(fake3.sent, "mix_now 4000ms"),
          "mix_now, and deck 1 plays");

    std::printf("-- both decks playing; nothing found; a song name made to look like a command; a pad that isn't there\n");
    now = (long long)std::time(nullptr);
    sent_orders = order(107, now, "load", "Snoop Dogg - Gin and Juice") + order(108, now, "mix", "") +
                  order(109, now, "search", "nothing at all") + order(110, now, "search", "x\" & deck 1 eject & \"") +
                  order(111, now, "pad", "9");
    write_orders(orders, sent_orders);
    check(wait_for(out, "r=111|", 12000), "all answered");
    o = read_all(out);
    check(o.find("r=107|busy|both decks are playing") != std::string::npos, "never loads over a deck that plays");
    check(o.find("r=108|both|1") != std::string::npos, "no mix when both decks play");
    check(o.find("r=109|notfound|0") != std::string::npos, "nothing found");
    check(has(fake3.sent, "search \"x deck 1 eject\""), "the words stay words, inside the search");
    check(o.find("r=111|error|a pad is 1 to 8") != std::string::npos, "pad 9 refused");
    bool only_known = true;
    for (const auto& c : fake3.sent)
        if (c.rfind("search \"", 0) != 0 && c.rfind("sampler_play ", 0) != 0 && c != "mix_now 4000ms" &&
            c.rfind("browser_window 'songs' & browser_scroll 'top' & deck ", 0) != 0)
            only_known = false;
    check(only_known, "only the four kinds of command were ever sent");
    for (const auto& c : fake3.sent)
        if (c.rfind("search \"", 0) == 0 && c.find('"', 8) != c.size() - 1) only_known = false;
    check(only_known, "no search ever had a quote inside it");
    DeleteFileW(orders.c_str());

    fx2->Release();
    Sleep(200);
    check(read_all(out).find("closed=1") != std::string::npos, "closed on Release");
    FreeLibrary(m2);

    const std::string lg = read_all(log);
    std::printf("---- %ls\n%s----\n", log.c_str(), lg.c_str());
    check(lg.find("plugin 1.2 loaded into test_host.exe from ") != std::string::npos, "the log says who loaded it");
    check(lg.find("\\AutoStart\\DJBotNowPlaying.dll") != std::string::npos && lg.find("\\SoundEffect\\DJBotNowPlaying.dll") != std::string::npos,
          "... and from where");
    check(lg.find("asked for a basic plugin - yes") != std::string::npos, "the log has the basic plugin");
    check(lg.find("asked for a sound effect - yes") != std::string::npos, "the log has the sound effect");
    check(lg.find("asked for a kind it isn't: {00000001-0002-0003-0405-060708090A0B}") != std::string::npos, "the log has the refusal");
    check(lg.find("loaded as a sound effect (copies running: 2, window thread)") != std::string::npos, "the log has both copies");
    check(lg.find("let go as an AutoStart plugin (copies still running: 1)") != std::string::npos, "the log has the hand-over");
    check(lg.find("reading the decks (timer): ") != std::string::npos, "the log has the first look");
    check(lg.find("order 101 sent VirtualDJ: search \"2Pac California Love\"") != std::string::npos, "the log has each command sent");
    DestroyWindow(main);
    std::printf("%d failed\n", failed);
    return failed ? 1 : 0;
}
