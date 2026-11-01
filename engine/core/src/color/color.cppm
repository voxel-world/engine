export module vw.core:color.color;

import std;

import :types;

export namespace vw {
struct color {
    uint32 value;

    constexpr color() : value(0U) {}
    constexpr explicit color(
        uint32 value_
    )
        : value(value_) {}
    constexpr color(
        uint8 r, uint8 g, uint8 b, uint8 a = 255
    )
        : value((static_cast<uint32>(r) << 24) |
                (static_cast<uint32>(g) << 16) |
                (static_cast<uint32>(b) << 8) |
                static_cast<uint32>(a)) {}

    constexpr auto operator==(const color&) const -> bool = default;

    [[nodiscard]] constexpr auto is_empty() const -> bool;

    [[nodiscard]] constexpr auto r() const -> uint8;
    [[nodiscard]] constexpr auto g() const -> uint8;
    [[nodiscard]] constexpr auto b() const -> uint8;
    [[nodiscard]] constexpr auto a() const -> uint8;
};
}  // namespace vw

namespace vw {

constexpr auto color::is_empty() const -> bool {
    return value == 0;
}

constexpr auto color::r() const -> uint8 {
    return static_cast<uint8>((value >> 24) & 0xFF);
}

constexpr auto color::g() const -> uint8 {
    return static_cast<uint8>((value >> 16) & 0xFF);
}

constexpr auto color::b() const -> uint8 {
    return static_cast<uint8>((value >> 8) & 0xFF);
}

constexpr auto color::a() const -> uint8 {
    return static_cast<uint8>(value & 0xFF);
}
}  // namespace vw
