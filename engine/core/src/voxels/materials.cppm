export module vw.core:voxels.materials;

import std;

import :types;
import :voxels;

namespace vw {

struct material_catalog_entry {
    std::string_view name;
    uint8 glow     = 0;
    uint8 emission = 0;
    bool sways     = false;
};

}  // namespace vw

export namespace vw {

inline constexpr int32 material_capacity = 256;

struct material {
    uint8 value = 0;

    [[nodiscard]] constexpr auto operator==(const material&) const -> bool = default;
};

// см. docs/architecture/voxels.md#воксельные-данные-и-материалы
struct material_type {
    std::string name;
    uint8 glow     = 0;
    uint8 emission = 0;
    bool sways     = false;

    [[nodiscard]] constexpr auto operator==(const material_type&) const -> bool = default;
};

namespace materials {
inline constexpr auto inert  = material{0};
inline constexpr auto wood   = material{1};
inline constexpr auto leaves = material{2};
inline constexpr auto glow   = material{3};
inline constexpr auto lamp   = material{4};
inline constexpr auto fire   = material{5};
}  // namespace materials

inline constexpr std::array default_material_catalog = {
    material_catalog_entry{.name = "inert"},
    material_catalog_entry{.name = "wood"},
    material_catalog_entry{.name = "leaves", .sways = true},
    material_catalog_entry{.name = "glow", .glow = 200},
    material_catalog_entry{.name = "lamp", .glow = 200, .emission = 14},
    material_catalog_entry{.name = "fire", .glow = 255, .emission = 15},
};

// см. docs/architecture/voxels.md#воксельные-данные-и-материалы
struct matter {
    voxel color;
    material made_of;

    constexpr matter() = default;

    constexpr matter(
        voxel color_, material made_of_ = material{}
    )
        : color(color_), made_of(made_of_) {}

    [[nodiscard]] constexpr auto is_empty() const -> bool {
        return color.is_empty();
    }

    [[nodiscard]] constexpr auto operator==(const matter&) const -> bool = default;
};

// см. docs/architecture/voxels.md#воксельные-данные-и-материалы
struct voxel_state {
    uint8 bits = 0;

    [[nodiscard]] constexpr auto operator==(const voxel_state&) const -> bool = default;
};

using material_set    = std::bitset<material_capacity>;
using material_levels = std::array<uint8, material_capacity>;

class material_table {
public:
    material_table();

    explicit material_table(std::span<const material_type> rows);

    [[nodiscard]] auto all() const -> std::span<const material_type> {
        return rows_;
    }

    [[nodiscard]] auto named() const -> std::span<const material_type> {
        return std::span{rows_}.first(named_);
    }

    [[nodiscard]] auto get(
        material id
    ) const -> const material_type& {
        return rows_[id.value];
    }

    [[nodiscard]] auto find(std::string_view name) const -> std::optional<material>;

    [[nodiscard]] auto swaying() const -> material_set;

    [[nodiscard]] auto emission() const -> material_levels;

private:
    std::vector<material_type> rows_;
    std::size_t named_ = 0;
};

[[nodiscard]] auto default_material_table() -> const material_table&;

}  // namespace vw
