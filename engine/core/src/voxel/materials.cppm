export module vw.core:voxel.materials;

import std;

import :types;
import :color.color;
import :voxel.colors;

export namespace vw {

inline constexpr int32 material_capacity = 256;

struct material_id {
    uint8 value = 0;

    [[nodiscard]] constexpr auto operator==(const material_id&) const -> bool = default;
};

enum class physical_class : uint8 { solid, granular, liquid };
enum class cell_rule : uint8 { none, fall_down };

struct material_reaction {
    material_id contact;
    material_id product;

    auto operator==(const material_reaction&) const -> bool = default;
};

struct material_physics {
    physical_class kind    = physical_class::solid;
    float32 density        = 1.0F;
    float32 repose_degrees = 0.0F;
    float32 opacity        = 1.0F;
    uint32 period_ticks    = 0;
    cell_rule rule         = cell_rule::none;
    std::vector<material_reaction> reactions{};

    auto operator==(const material_physics&) const -> bool = default;
};

struct material_def {
    material_id id;
    std::string name;
    uint8 glow        = 0;
    uint8 light_range = 0;
    bool sways        = false;
    material_physics physics{};

    [[nodiscard]] constexpr auto operator==(const material_def&) const -> bool = default;
};

inline constexpr uint8 light_level_step = 1;
inline constexpr uint8 light_range_max  = 16;
inline constexpr uint8 glow_max         = 16;

[[nodiscard]] constexpr auto light_level_of(
    float32 range
) -> uint8 {
    const float32 kept = std::clamp(range, 0.0F, static_cast<float32>(light_range_max));
    const auto level   = static_cast<int32>((kept * static_cast<float32>(light_level_step)) + 0.5F);
    return static_cast<uint8>(std::min(level, static_cast<int32>(light_range_max)));
}

namespace material_ids {
inline constexpr auto inert      = material_id{0};
inline constexpr auto wood       = material_id{1};
inline constexpr auto leaves     = material_id{2};
inline constexpr auto glow       = material_id{3};
inline constexpr auto lamp       = material_id{4};
inline constexpr auto fire       = material_id{5};
inline constexpr auto lava       = material_id{6};
inline constexpr auto grass      = material_id{7};
inline constexpr auto dirt       = material_id{8};
inline constexpr auto stone      = material_id{9};
inline constexpr auto sand       = material_id{10};
inline constexpr auto sandstone  = material_id{11};
inline constexpr auto peat       = material_id{12};
inline constexpr auto clay       = material_id{13};
inline constexpr auto dry_grass  = material_id{14};
inline constexpr auto gravel     = material_id{15};
inline constexpr auto snow       = material_id{16};
inline constexpr auto ice        = material_id{17};
inline constexpr auto debug_fall = material_id{18};
}  // namespace material_ids

}  // namespace vw

namespace vw {

struct material_catalog_entry {
    uint8 id;
    std::string_view name;
    uint8 glow        = 0;
    uint8 light_range = 0;
    bool sways        = false;
    material_physics physics{};
};

}  // namespace vw

export namespace vw {

inline constexpr std::array default_material_defs = {
    material_catalog_entry{.id = 0, .name = "inert"},
    material_catalog_entry{.id = 1, .name = "wood"},
    material_catalog_entry{.id = 2, .name = "leaves", .sways = true},
    material_catalog_entry{.id = 3, .name = "glow", .glow = 4},
    material_catalog_entry{.id = 4, .name = "lamp", .glow = 8, .light_range = 14},
    material_catalog_entry{.id = 5, .name = "fire", .glow = 12, .light_range = 16},
    material_catalog_entry{
        .id          = 6,
        .name        = "lava",
        .glow        = 8,
        .light_range = 12,
        .physics     = {.kind = physical_class::liquid}
    },
    material_catalog_entry{.id = material_ids::grass.value, .name = "grass"},
    material_catalog_entry{.id = material_ids::dirt.value, .name = "dirt"},
    material_catalog_entry{.id = material_ids::stone.value, .name = "stone"},
    material_catalog_entry{
        .id      = material_ids::sand.value,
        .name    = "sand",
        .physics = {.kind = physical_class::granular}
    },
    material_catalog_entry{.id = material_ids::sandstone.value, .name = "sandstone"},
    material_catalog_entry{.id = material_ids::peat.value, .name = "peat"},
    material_catalog_entry{.id = material_ids::clay.value, .name = "clay"},
    material_catalog_entry{.id = material_ids::dry_grass.value, .name = "dry_grass"},
    material_catalog_entry{
        .id      = material_ids::gravel.value,
        .name    = "gravel",
        .physics = {.kind = physical_class::granular}
    },
    material_catalog_entry{.id = material_ids::snow.value, .name = "snow"},
    material_catalog_entry{.id = material_ids::ice.value, .name = "ice"},
    material_catalog_entry{
        .id   = material_ids::debug_fall.value,
        .name = "debug_fall",
        .physics =
            {.kind = physical_class::granular, .period_ticks = 12, .rule = cell_rule::fall_down}
    },
};

struct voxel {
    color_id color;
    material_id material;

    constexpr voxel() = default;

    constexpr voxel(
        color_id color_, material_id material_ = material_id{}
    )
        : color(color_), material(material_) {}

    [[nodiscard]] constexpr auto is_empty() const -> bool {
        return color.is_empty();
    }

    [[nodiscard]] constexpr auto operator==(const voxel&) const -> bool = default;
};

struct voxel_state {
    uint8 bits = 0;

    [[nodiscard]] constexpr auto operator==(const voxel_state&) const -> bool = default;
};

using material_set    = std::bitset<material_capacity>;
using material_levels = std::array<uint8, material_capacity>;

class material_catalog {
public:
    material_catalog();

    explicit material_catalog(std::span<const material_def> rows);

    [[nodiscard]] auto all() const -> std::span<const material_def> {
        return rows_;
    }

    [[nodiscard]] auto get(
        material_id id
    ) const -> const material_def& {
        return rows_[id.value];
    }

    [[nodiscard]] auto find(std::string_view name) const -> std::optional<material_id>;

    [[nodiscard]] auto known(
        material_id id
    ) const -> bool {
        return known_[id.value];
    }

    [[nodiscard]] auto swaying() const -> const material_set& {
        return swaying_;
    }

    [[nodiscard]] auto emission() const -> const material_levels& {
        return emission_;
    }

    [[nodiscard]] auto simulated() const -> const material_set& {
        return simulated_;
    }

private:
    auto add_(const material_def& definition) -> void;

    std::vector<material_def> rows_;
    std::bitset<material_capacity> known_;
    string_map<material_id> by_name_;
    material_set swaying_;
    material_set simulated_;
    material_levels emission_{};
};

}  // namespace vw
