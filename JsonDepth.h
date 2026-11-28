#pragma once
// A bound on how deeply a JSON text nests, checked before it is parsed: what reads a document (its hashes, its tokens,
// its text again) recurses once a level, and a text nested deeply enough would end the program on its stack.
#include <string_view>

namespace ooidget {

inline constexpr int kJsonDepthLimit = 256;

// whether text's arrays and objects nest more than limit deep (brackets inside strings are text; whether the rest is JSON
// is the parser's to say)
inline bool jsonDeeperThan(std::string_view text, int limit)
{
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\') ++i;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '[' || c == '{') {
            if (++depth > limit) return true;
        } else if (c == ']' || c == '}') --depth;
    }
    return false;
}

}
