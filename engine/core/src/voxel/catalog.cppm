export module vw.core:voxel.catalog;

import std;

import :types;
import :color.color;
import :color.palette;
import :voxel.colors;
import :voxel.materials;

namespace vw {

struct color_catalog_entry {
    color_id id;
    std::string_view name;
    color value;
};

}  // namespace vw

export namespace vw::color_ids {

inline constexpr auto blue   = color_span{1, 11};
inline constexpr auto green  = color_span{12, 11};
inline constexpr auto brown  = color_span{23, 11};
inline constexpr auto amber  = color_span{34, 11};
inline constexpr auto red    = color_span{45, 11};
inline constexpr auto purple = color_span{56, 11};
inline constexpr auto gray   = color_span{67, 19};
inline constexpr auto white  = color_id{86};
inline constexpr auto black  = color_id{87};

inline constexpr std::array groups = {
    color_group{"blue", blue[0], 11},
    color_group{"green", green[0], 11},
    color_group{"brown", brown[0], 11},
    color_group{"amber", amber[0], 11},
    color_group{"red", red[0], 11},
    color_group{"purple", purple[0], 11},
    color_group{"gray", gray[0], 19},
    color_group{"mono", white, 2},
};

}  // namespace vw::color_ids

export namespace vw {

inline constexpr std::array default_color_defs = {
    color_catalog_entry{color_ids::air, "air", {}},
    color_catalog_entry{color_ids::blue[0], "blue_0", {colors::blue_0}},
    color_catalog_entry{color_ids::blue[1], "blue_1", {colors::blue_1}},
    color_catalog_entry{color_ids::blue[2], "blue_2", {colors::blue_2}},
    color_catalog_entry{color_ids::blue[3], "blue_3", {colors::blue_3}},
    color_catalog_entry{color_ids::blue[4], "blue_4", {colors::blue_4}},
    color_catalog_entry{color_ids::blue[5], "blue_5", {colors::blue_5}},
    color_catalog_entry{color_ids::blue[6], "blue_6", {colors::blue_6}},
    color_catalog_entry{color_ids::blue[7], "blue_7", {colors::blue_7}},
    color_catalog_entry{color_ids::blue[8], "blue_8", {colors::blue_8}},
    color_catalog_entry{color_ids::blue[9], "blue_9", {colors::blue_9}},
    color_catalog_entry{color_ids::blue[10], "blue_10", {colors::blue_10}},
    color_catalog_entry{color_ids::green[0], "green_0", {colors::green_0}},
    color_catalog_entry{color_ids::green[1], "green_1", {colors::green_1}},
    color_catalog_entry{color_ids::green[2], "green_2", {colors::green_2}},
    color_catalog_entry{color_ids::green[3], "green_3", {colors::green_3}},
    color_catalog_entry{color_ids::green[4], "green_4", {colors::green_4}},
    color_catalog_entry{color_ids::green[5], "green_5", {colors::green_5}},
    color_catalog_entry{color_ids::green[6], "green_6", {colors::green_6}},
    color_catalog_entry{color_ids::green[7], "green_7", {colors::green_7}},
    color_catalog_entry{color_ids::green[8], "green_8", {colors::green_8}},
    color_catalog_entry{color_ids::green[9], "green_9", {colors::green_9}},
    color_catalog_entry{color_ids::green[10], "green_10", {colors::green_10}},
    color_catalog_entry{color_ids::brown[0], "brown_0", {colors::brown_0}},
    color_catalog_entry{color_ids::brown[1], "brown_1", {colors::brown_1}},
    color_catalog_entry{color_ids::brown[2], "brown_2", {colors::brown_2}},
    color_catalog_entry{color_ids::brown[3], "brown_3", {colors::brown_3}},
    color_catalog_entry{color_ids::brown[4], "brown_4", {colors::brown_4}},
    color_catalog_entry{color_ids::brown[5], "brown_5", {colors::brown_5}},
    color_catalog_entry{color_ids::brown[6], "brown_6", {colors::brown_6}},
    color_catalog_entry{color_ids::brown[7], "brown_7", {colors::brown_7}},
    color_catalog_entry{color_ids::brown[8], "brown_8", {colors::brown_8}},
    color_catalog_entry{color_ids::brown[9], "brown_9", {colors::brown_9}},
    color_catalog_entry{color_ids::brown[10], "brown_10", {colors::brown_10}},
    color_catalog_entry{color_ids::amber[0], "amber_0", {colors::amber_0}},
    color_catalog_entry{color_ids::amber[1], "amber_1", {colors::amber_1}},
    color_catalog_entry{color_ids::amber[2], "amber_2", {colors::amber_2}},
    color_catalog_entry{color_ids::amber[3], "amber_3", {colors::amber_3}},
    color_catalog_entry{color_ids::amber[4], "amber_4", {colors::amber_4}},
    color_catalog_entry{color_ids::amber[5], "amber_5", {colors::amber_5}},
    color_catalog_entry{color_ids::amber[6], "amber_6", {colors::amber_6}},
    color_catalog_entry{color_ids::amber[7], "amber_7", {colors::amber_7}},
    color_catalog_entry{color_ids::amber[8], "amber_8", {colors::amber_8}},
    color_catalog_entry{color_ids::amber[9], "amber_9", {colors::amber_9}},
    color_catalog_entry{color_ids::amber[10], "amber_10", {colors::amber_10}},
    color_catalog_entry{color_ids::red[0], "red_0", {colors::red_0}},
    color_catalog_entry{color_ids::red[1], "red_1", {colors::red_1}},
    color_catalog_entry{color_ids::red[2], "red_2", {colors::red_2}},
    color_catalog_entry{color_ids::red[3], "red_3", {colors::red_3}},
    color_catalog_entry{color_ids::red[4], "red_4", {colors::red_4}},
    color_catalog_entry{color_ids::red[5], "red_5", {colors::red_5}},
    color_catalog_entry{color_ids::red[6], "red_6", {colors::red_6}},
    color_catalog_entry{color_ids::red[7], "red_7", {colors::red_7}},
    color_catalog_entry{color_ids::red[8], "red_8", {colors::red_8}},
    color_catalog_entry{color_ids::red[9], "red_9", {colors::red_9}},
    color_catalog_entry{color_ids::red[10], "red_10", {colors::red_10}},
    color_catalog_entry{color_ids::purple[0], "purple_0", {colors::purple_0}},
    color_catalog_entry{color_ids::purple[1], "purple_1", {colors::purple_1}},
    color_catalog_entry{color_ids::purple[2], "purple_2", {colors::purple_2}},
    color_catalog_entry{color_ids::purple[3], "purple_3", {colors::purple_3}},
    color_catalog_entry{color_ids::purple[4], "purple_4", {colors::purple_4}},
    color_catalog_entry{color_ids::purple[5], "purple_5", {colors::purple_5}},
    color_catalog_entry{color_ids::purple[6], "purple_6", {colors::purple_6}},
    color_catalog_entry{color_ids::purple[7], "purple_7", {colors::purple_7}},
    color_catalog_entry{color_ids::purple[8], "purple_8", {colors::purple_8}},
    color_catalog_entry{color_ids::purple[9], "purple_9", {colors::purple_9}},
    color_catalog_entry{color_ids::purple[10], "purple_10", {colors::purple_10}},
    color_catalog_entry{color_ids::gray[0], "gray_0", {colors::gray_0}},
    color_catalog_entry{color_ids::gray[1], "gray_1", {colors::gray_1}},
    color_catalog_entry{color_ids::gray[2], "gray_2", {colors::gray_2}},
    color_catalog_entry{color_ids::gray[3], "gray_3", {colors::gray_3}},
    color_catalog_entry{color_ids::gray[4], "gray_4", {colors::gray_4}},
    color_catalog_entry{color_ids::gray[5], "gray_5", {colors::gray_5}},
    color_catalog_entry{color_ids::gray[6], "gray_6", {colors::gray_6}},
    color_catalog_entry{color_ids::gray[7], "gray_7", {colors::gray_7}},
    color_catalog_entry{color_ids::gray[8], "gray_8", {colors::gray_8}},
    color_catalog_entry{color_ids::gray[9], "gray_9", {colors::gray_9}},
    color_catalog_entry{color_ids::gray[10], "gray_10", {colors::gray_10}},
    color_catalog_entry{color_ids::gray[11], "gray_11", {colors::gray_11}},
    color_catalog_entry{color_ids::gray[12], "gray_12", {colors::gray_12}},
    color_catalog_entry{color_ids::gray[13], "gray_13", {colors::gray_13}},
    color_catalog_entry{color_ids::gray[14], "gray_14", {colors::gray_14}},
    color_catalog_entry{color_ids::gray[15], "gray_15", {colors::gray_15}},
    color_catalog_entry{color_ids::gray[16], "gray_16", {colors::gray_16}},
    color_catalog_entry{color_ids::gray[17], "gray_17", {colors::gray_17}},
    color_catalog_entry{color_ids::gray[18], "gray_18", {colors::gray_18}},
    color_catalog_entry{color_ids::white, "white", {colors::white}},
    color_catalog_entry{color_ids::black, "black", {colors::black}},
};

}  // namespace vw

export namespace vw {

// см. docs/architecture/world.md#хранилище-мира
struct catalog_version {
    uint16 major = 1;
    uint16 minor = 0;

    auto operator==(const catalog_version&) const -> bool = default;
};

[[nodiscard]] constexpr auto can_read(
    catalog_version stored, catalog_version current
) -> bool {
    return stored.major == current.major && stored.minor <= current.minor;
}

inline constexpr std::string_view color_catalog_name    = "colors";
inline constexpr std::string_view material_catalog_name = "materials";
inline constexpr catalog_version color_catalog_version{1, 0};
inline constexpr catalog_version material_catalog_version{1, 0};

class voxel_catalog final {
public:
    explicit voxel_catalog(
        std::span<const color_def> color_defs = {}, std::span<const material_def> material_defs = {}
    )
        : colors(color_defs), materials(material_defs) {}

    color_catalog colors;
    material_catalog materials;
};

[[nodiscard]] auto default_voxel_catalog() -> const voxel_catalog&;

}  // namespace vw
