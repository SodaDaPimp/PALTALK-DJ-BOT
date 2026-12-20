// room.h - what the DJ Bot needs from a chat room: the real Paltalk room (paltalk.h) or a stand-in (the tests, watch-only).
#pragma once
#include <string>
#include <vector>

#include "util.h"

namespace pal {

struct Member {
    std::string name;
    bool on_mic = false;
};

struct Snapshot {
    std::vector<Member> members;    // the people on the mic
    bool ok = true;
    std::string error;
    int total = 0;          // people in the room, when known
    std::string note;       // non-fatal problem worth showing once
};

// A DJ Bot command somebody typed in the room ("!request Song", "!dot Bob").
struct Command {
    std::string sender, cmd, target;
    bool whispered = false;     // whispered (to the admins, or to the bot's own account) instead of typed in the room
    bool self = false;          // whispered from the bot's own Paltalk account ("You to Admins")
};

class Room {
public:
    virtual ~Room() = default;
    virtual Snapshot read() = 0;
    // `text` exactly as it should appear - any bold part is already in it, as bold look-alike letters.
    virtual Result post(const std::string& text) = 0;
    virtual Result dot(const std::string& name) = 0;
    virtual Result undot(const std::string& name) = 0;
    // Everybody in the room. Empty when that can't be told for sure (then nobody is ever said not to be there).
    virtual std::vector<std::string> everyone() { return {}; }
    // Looks, without changing anything, whether somebody is dotted right now: ok + detail "dotted" or "clear", or ok = false (and
    // detail says why) when that can't be told. A room that can't tell says so and the bot carries on without the check.
    virtual Result dot_state(const std::string& /*name*/) { return Result{false, "not supported here"}; }
    virtual bool can_check_dot_state() const { return false; }      // true when dot_state() really looks
    virtual std::vector<Command> poll_commands() { return {}; }
    virtual void disconnect() {}
};

}  // namespace pal
