module vw.core;

import std;

namespace vw {

namespace {

[[nodiscard]] consteval auto catalog_ids_unique() -> bool {
    for (std::size_t i = 0; i < default_color_defs.size(); ++i) {
        for (std::size_t j = i + 1; j < default_color_defs.size(); ++j) {
            if (default_color_defs[i].id == default_color_defs[j].id) {
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] consteval auto groups_tile_catalog() -> bool {
    uint32 next = 1;
    for (const color_group& group : color_ids::groups) {
        if (group.first.value != next) {
            return false;
        }
        next += group.count;
    }

    for (const auto& desc : default_color_defs) {
        if (desc.id != color_ids::air && desc.id.value >= next) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] consteval auto catalog_colours_are_palette() -> bool {
    for (const auto& desc : default_color_defs) {
        if (desc.value == colors::empty) {
            continue;
        }
        if (std::ranges::find(colors::all, desc.value) == colors::all.end()) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] consteval auto catalog_covers_colours() -> bool {
    for (const color& clr : colors::all) {
        bool found = false;
        for (const auto& desc : default_color_defs) {
            if (desc.value == clr) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] consteval auto catalog_colours_unique() -> bool {
    for (std::size_t i = 0; i < default_color_defs.size(); ++i) {
        const auto& left = default_color_defs[i];
        if (left.id == color_ids::air) {
            continue;
        }

        for (std::size_t j = i + 1; j < default_color_defs.size(); ++j) {
            const auto& right = default_color_defs[j];
            if (right.id == color_ids::air) {
                continue;
            }
            if (left.value == right.value) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

static_assert(default_color_defs.size() <= color_capacity, "каталог не влезает в байт вокселя");
static_assert(catalog_ids_unique(), "в каталоге повторяется идентификатор");
static_assert(groups_tile_catalog(), "разделы не покрывают каталог подряд и без дыр");
static_assert(catalog_colours_are_palette(), "в каталоге цвет мимо палитры");
static_assert(catalog_covers_colours(), "каталог не покрывает палитру целиком");
static_assert(catalog_colours_unique(), "в каталоге повторяется цвет");

}  // namespace vw

namespace vw {

auto default_voxel_catalog() -> const voxel_catalog& {
    static const voxel_catalog catalog;
    return catalog;
}

}  // namespace vw
