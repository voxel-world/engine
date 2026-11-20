export module vw.core:voxel.colors;

import std;

import :types;
import :color.color;

export namespace vw {

struct color_id {
    uint8 value = 0;

    constexpr color_id() = default;

    constexpr explicit color_id(
        uint8 value_
    )
        : value(value_) {}

    [[nodiscard]] constexpr auto is_empty() const -> bool {
        return value == 0;
    }

    constexpr auto operator==(const color_id&) const -> bool = default;
};

inline constexpr uint32 color_capacity = 256;

namespace color_ids {
inline constexpr auto air = color_id{};
}  // namespace color_ids

struct color_span {
    color_id first;
    uint8 count = 1;

    constexpr color_span() = default;

    constexpr color_span(
        uint8 first_value, uint8 count_
    )
        : first(first_value), count(count_) {}

    [[nodiscard]] constexpr auto operator[](
        uint32 variant
    ) const -> color_id {
        const uint32 available = size();
        return available == 0 ?
            color_id{} :
            color_id{static_cast<uint8>(first.value + (variant % available))};
    }

    [[nodiscard]] constexpr auto pick(
        uint32 patch_noise
    ) const -> color_id {
        return (*this)[patch_noise];
    }

    [[nodiscard]] constexpr auto contains(
        color_id id
    ) const -> bool {
        return id.value >= first.value && id.value < first.value + size();
    }

    [[nodiscard]] constexpr auto size() const -> uint32 {
        return std::min(static_cast<uint32>(count), color_capacity - first.value);
    }
};

struct color_group {
    std::string_view name;
    color_id first;
    uint8 count = 1;

    [[nodiscard]] constexpr auto at(
        uint8 offset
    ) const -> color_id {
        return color_id{static_cast<uint8>(first.value + offset)};
    }
};

struct color_def {
    color_id id;
    std::string name;
    color value;
};

class color_catalog {
public:
    color_catalog();

    explicit color_catalog(std::span<const color_def> extra);

    [[nodiscard]] auto get(
        color_id id
    ) const -> const color_def& {
        return rows_[id.value];
    }

    [[nodiscard]] auto known(
        color_id id
    ) const -> bool {
        return known_[id.value];
    }

    [[nodiscard]] auto find(std::string_view name) const -> std::optional<color_id>;

    [[nodiscard]] auto groups() const -> std::span<const color_group> {
        return groups_;
    }

    [[nodiscard]] auto all() const -> std::span<const color_def> {
        return rows_;
    }

private:
    auto add_(const color_def& definition) -> void;

    std::vector<color_def> rows_;
    std::vector<color_group> groups_;
    std::bitset<color_capacity> known_;
    string_map<color_id> by_name_;
};

}  // namespace vw
