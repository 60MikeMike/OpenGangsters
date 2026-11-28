// The one-line text-entry control 0x62A1D0 builds (class
// 0x5FA5A0, key handler 0x5FAAF0), shared by the book's edits - the gang card's
// team-name line (UI-TEAMNAME) and the vault's save-name edit (UI-SAVENAME).
//
// Retail state: the buffer +292 (space-padded to the capacity +288), the length
// +328, the caret +296, the blink deadline +312 and its shown flag +316, the case
// mode +336 (0 for every book edit: 0x62A1D0 zeroes the record words it passes).
// The recode keeps the text unpadded; the caret is an index into it.
//
//  - Each key read restarts the blink (+312 = now + 500, +316 = 1; L40-42).
//  - 0x83 Left: one back while > 0. 0x84 Right: one on while short of the length
//    and the capacity. 0x80 Home, 0x85 End.
//  - 8 Backspace (0x5FB280): the character before the caret, none at column 0.
//    0x89 Delete (0x5FB400): the character at the caret, while length > 0.
//  - A printable key (> 0x1F) goes through the filter 0x5FB7A0: in mode 0 a
//    character outside the charset off_7A5954 becomes 0 and is dropped (no insert,
//    no message 9). Otherwise 0x5FB110 inserts it at the caret, refused on a full
//    line (length == capacity).
//  - Backspace, Delete and every filtered printable post message 9 with the buffer
//    to the edit's parent (sub_40204F(9, ...) -> the parent's vt+4), refused insert
//    or not; the caret keys post nothing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "platform/sdl/sdl_platform.h"

namespace goc::game::ui::book {

enum class EditKey { Left, Right, Home, End, Delete };

// The platform's named keys -> the control's caret keys (0x83 / 0x84 / 0x80 /
// 0x85) and 0x89 Delete; false for any other key.
inline bool edit_key_from(platform::Key k, EditKey& out) {
    switch (k) {
        case platform::Key::Left: out = EditKey::Left; return true;
        case platform::Key::Right: out = EditKey::Right; return true;
        case platform::Key::Home: out = EditKey::Home; return true;
        case platform::Key::End: out = EditKey::End; return true;
        case platform::Key::Delete: out = EditKey::Delete; return true;
        default: return false;
    }
}

// 0x5FB7A0's charset off_7A5954 (147 bytes, read from the exe): a-z, space, A-Z,
// 0-9, 0xC0..0xFF, and , . ? ! " 0xA3 $ % & * ( ) [ ] + - # > < /.
inline bool edit_char_ok(unsigned cp) {
    if (cp >= 'a' && cp <= 'z') return true;
    if (cp >= 'A' && cp <= 'Z') return true;
    if (cp >= '0' && cp <= '9') return true;
    if (cp >= 0xC0u && cp <= 0xFFu) return true;
    if (cp == ' ' || cp == 0xA3u) return true;
    return cp < 0x80u &&
           std::string_view(",.?!\"$%&*()[]+-#></").find(static_cast<char>(cp)) !=
               std::string_view::npos;
}

// UTF-8 text in (the platform's text events) -> Latin-1 code points, one per
// character; anything above 0xFF comes out as 0x110000 (no Latin-1 byte).
template <typename F>
void edit_for_each_cp(const std::string& text, F&& f) {
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t n = 1;
        unsigned cp = c;
        if (c >= 0x80u) {
            n = (c & 0xE0u) == 0xC0u ? 2 : (c & 0xF0u) == 0xE0u ? 3 : (c & 0xF8u) == 0xF0u ? 4 : 1;
            cp = n == 2 && i + 1 < text.size()
                     ? ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu)
                     : 0x110000u;
        }
        i += n;
        f(cp);
    }
}

// 0x5FB110: insert at the caret, refused on a full line. Returns whether it went in.
inline bool edit_insert(std::string& text, std::size_t& caret, std::size_t cap, char c) {
    caret = caret < text.size() ? caret : text.size();
    if (text.size() >= cap) return false;
    text.insert(caret, 1, c);
    ++caret;
    return true;
}

// 0x5FB280: the character before the caret.
inline void edit_backspace(std::string& text, std::size_t& caret) {
    caret = caret < text.size() ? caret : text.size();
    if (caret == 0) return;
    text.erase(caret - 1, 1);
    --caret;
}

// The caret keys and 0x5FB400 (Delete).
inline void edit_key(std::string& text, std::size_t& caret, std::size_t cap, EditKey k) {
    const std::size_t len = text.size();
    caret = caret < len ? caret : len;
    switch (k) {
        case EditKey::Left:
            if (caret > 0) --caret;
            break;
        case EditKey::Right:
            if (caret < len && caret < cap) ++caret;
            break;
        case EditKey::Home: caret = 0; break;
        case EditKey::End: caret = len; break;
        case EditKey::Delete:
            if (caret < len) text.erase(caret, 1);
            break;
    }
}

// 0x5FB5F0 (the set text): at most the capacity characters (strncpy of +288),
// the caret at the end.
inline void edit_set(std::string& text, std::size_t& caret, std::size_t cap,
                     const std::string& src) {
    text = src.substr(0, src.size() < cap ? src.size() : cap);
    caret = text.size();
}

}  // namespace goc::game::ui::book
