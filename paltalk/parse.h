// parse.h - reading Paltalk's chat text (no Windows code).
#pragma once
#include <string>
#include <vector>

#include "room.h"

namespace pal {

// Text read back from Paltalk's hidden boxes -> UTF-8. Normally wide characters, but the hook
// sometimes hands over plain bytes instead - this tells which it is.
std::string decode_text(const std::string& raw);
std::string decode_wide(const std::string& raw);    // UTF-16LE up to the first NUL, trimmed
std::string decode_ansi(const std::string& raw);    // UTF-8 if it is valid, else the ANSI code page
std::string utf16le_to_utf8(const std::string& raw);
bool valid_utf8(const std::string& s);

// What to hand to WM_SETTEXT for the bot box: ANSI bytes by default (Paltalk reads them that way;
// a wide string shows only its first letter). Characters ANSI can't hold are dropped.
std::vector<char> text_buffer(const std::string& utf8, const std::string& encoding = "ansi");

// Drops invisible/placeholder characters Paltalk mixes into chat text around names.
std::string clean_name(const std::string& text);

// How the room's chat writes who said something: "Nick: message" on one line, or the nickname on a line of its own with the
// message under it. Worked out from the lines themselves (Unknown while there are too few of them, or they are mixed).
enum class ChatStyle { Unknown, OneLine, TwoLines };
ChatStyle chat_style(const std::vector<std::string>& lines);

// Who said one chat line ("Nick:message", or the nickname on the line above with the message on its own line) -
// "" when it can't be told. Works for any line, not just a command, so it can also say who just typed something.
std::string chat_line_sender(const std::string& line, const std::string& prev_line, ChatStyle style = ChatStyle::Unknown);
// The same, and what was said goes in 'message' (the line without the nickname in front).
std::string chat_line_parts(const std::string& line, const std::string& prev_line, ChatStyle style, std::string& message);

constexpr size_t TAIL_KEEP = 30;
// Chat lines added since last time. 'tail' is the last few lines seen then. Works even when Paltalk
// drops old lines from the top of a busy room's log. 'found' (if given) says whether the tail was found at all: when it wasn't,
// the chat box was emptied or filled again from scratch.
std::vector<std::string> new_lines(const std::vector<std::string>& lines, const std::vector<std::string>& tail, bool* found = nullptr);

// Does 'block' hold four lines in a row that already stood in the same order in 'earlier' (the room's chat as seen before)? Only a
// run from two or more people counts, so somebody flooding the room with the same few lines is never taken for it. That is what the
// chat looks like when Paltalk joins the room again and puts the earlier chat back.
bool repeats_earlier_chat(const std::vector<std::string>& block, const std::vector<std::string>& earlier);

}  // namespace pal
