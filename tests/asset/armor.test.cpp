#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

namespace {

struct shape final {
    vec3f pivot{0.0f, 0.0f, 0.0f};
    int32 lowest = std::numeric_limits<int32>::max();
    int32 count  = 0;
};

auto shape_of(std::string_view model) -> shape {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/models/" + std::string{model}};
    REQUIRE(file.good());
    shape made;
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.starts_with("pivot ")) {
            std::istringstream words{line.substr(6)};
            words >> made.pivot.x >> made.pivot.y >> made.pivot.z;
        } else if (line.starts_with("r ")) {
            std::istringstream words{line.substr(2)};
            int32 x = 0;
            int32 y = 0;
            words >> x >> y;
            made.lowest = std::min(made.lowest, y);
            ++made.count;
        }
    }
    return made;
}

struct piece final {
    std::string_view part;
    std::string_view armor;
    bool is_boot = false;
};

constexpr std::array<piece, 52> pieces{{
    {"p_humanoid/m_head.voxm", "p_helmet_medium_hood_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_arming_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_hunter_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_bandit_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_wolf_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_templar_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_boar_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_spartan_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_norman_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_kettle_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_hood_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_arming_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_hunter_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_bandit_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_wolf_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_templar_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_boar_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_spartan_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_norman_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_kettle_1/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_medium_1/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_heavy_1/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_medium_1/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_heavy_1/m_root.voxm"},
    {"p_humanoid/m_foot_r.voxm", "p_boot_medium_1/m_root.voxm", true},
    {"p_humanoid/m_foot_r.voxm", "p_boot_heavy_1/m_root.voxm", true},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_hood_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_arming_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_hunter_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_bandit_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_wolf_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_templar_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_boar_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_spartan_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_norman_2/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_kettle_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_hood_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_arming_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_hunter_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_bandit_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_wolf_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_templar_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_boar_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_spartan_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_norman_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_kettle_2/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_medium_2/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_heavy_2/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_medium_2/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_heavy_2/m_root.voxm"},
    {"p_humanoid/m_foot_r.voxm", "p_boot_medium_2/m_root.voxm", true},
    {"p_humanoid/m_foot_r.voxm", "p_boot_heavy_2/m_root.voxm", true},
}};

}  // namespace

// см. docs/architecture/items.md#сокеты-предметы-и-добыча
TEST_CASE("a piece of armour stands on the voxel grid of its part, and a boot never sinks below the sole", "[asset][armor]") {
    const auto off_grid = [](float32 value) { return value - std::floor(value); };
    for (const piece& one : pieces) {
        INFO(one.armor);
        const shape part  = shape_of(one.part);
        const shape armor = shape_of(one.armor);
        CHECK(armor.count > 0);
        CHECK(off_grid(armor.pivot.x) == off_grid(part.pivot.x));
        CHECK(off_grid(armor.pivot.y) == off_grid(part.pivot.y));
        CHECK(off_grid(armor.pivot.z) == off_grid(part.pivot.z));
        if (one.is_boot) {
            const float32 sole = static_cast<float32>(part.lowest) - part.pivot.y;
            CHECK(static_cast<float32>(armor.lowest) - armor.pivot.y >= sole);
        }
    }
}
