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
        : value(pack(r, g, b, a)) {}

    constexpr auto operator==(const color&) const -> bool = default;

    [[nodiscard]] constexpr auto is_empty() const -> bool {
        return value == 0;
    }

    [[nodiscard]] constexpr auto r() const -> uint8 {
        return unpack(24);
    }

    [[nodiscard]] constexpr auto g() const -> uint8 {
        return unpack(16);
    }

    [[nodiscard]] constexpr auto b() const -> uint8 {
        return unpack(8);
    }

    [[nodiscard]] constexpr auto a() const -> uint8 {
        return unpack(0);
    }

private:
    [[nodiscard]] static constexpr auto pack(
        uint8 r, uint8 g, uint8 b, uint8 a
    ) -> uint32 {
        return                                //
            (static_cast<uint32>(r) << 24) |  //
            (static_cast<uint32>(g) << 16) |  //
            (static_cast<uint32>(b) << 8) |   //
            static_cast<uint32>(a);
    }

    [[nodiscard]] constexpr auto unpack(
        uint32 shift
    ) const -> uint8 {
        return static_cast<uint8>((value >> shift) & 0xFF);
    }
};
}  // namespace vw
