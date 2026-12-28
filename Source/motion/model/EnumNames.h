#pragma once

#include <array>
#include <optional>
#include <string_view>

namespace motion {
// The one of an enum called `name`, where `names` has what each is called in
// a project or a recipe, in its order.
template <typename Enum, std::size_t size>
std::optional<Enum> enumNamed(const std::array<const char*, size>& names, std::string_view name) {
    for (std::size_t index = 0; index < size; ++index) {
        if (name == names[index]) { return static_cast<Enum>(index); }
    }
    return std::nullopt;
}
}
