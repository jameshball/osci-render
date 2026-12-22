#pragma once

#include <string_view>

namespace motion {
// Whether JSON is nested deeper than anything osci-motion writes: read, it
// would take the parser deeper than a thread's stack goes.
inline bool nestedTooDeep(std::string_view json) {
    constexpr int most = 32;
    int depth = 0;
    bool quoted = false;
    for (std::size_t index = 0; index < json.size(); ++index) {
        const auto letter = json[index];
        if (quoted) {
            if (letter == '\\') {
                ++index;
            } else if (letter == '"') {
                quoted = false;
            }
            continue;
        }
        if (letter == '"') { quoted = true; }
        if (letter == '[' || letter == '{') { ++depth; }
        if (letter == ']' || letter == '}') { --depth; }
        if (depth > most) { return true; }
    }
    return false;
}
}
