export module vw.core:text.string_map;

import std;

export namespace vw {

struct string_hash {
    using is_transparent = void;

    [[nodiscard]] auto operator()(std::string_view text) const noexcept -> std::size_t {
        return std::hash<std::string_view>{}(text);
    }
};

template <typename T>
using string_map = std::unordered_map<std::string, T, string_hash, std::equal_to<>>;

}  // namespace vw
