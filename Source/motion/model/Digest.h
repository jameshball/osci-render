#pragma once

#include <bit>
#include <cstdint>

namespace motion {
// Numbers in a word, the same for the same ones in the same order, to find
// what was worked out from them again by. Only while the program runs: it is
// never saved.
class Digest {
public:
    void add(auto... numbers) { (put(static_cast<double>(numbers)), ...); }
    std::uint64_t value() const { return digest; }

private:
    void put(double number) {
        // -0 is 0.
        digest = (digest ^ std::bit_cast<std::uint64_t>(number == 0 ? 0.0 : number)) * 1099511628211ull;
        digest ^= digest >> 29;
    }
    std::uint64_t digest = 14695981039346656037ull;
};
}
