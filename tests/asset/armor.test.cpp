#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

namespace {

struct shape final {
    std::string size;
    std::string pivot;
    std::set<std::string> cells;
};

auto shape_of(std::string_view model) -> shape {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/models/" + std::string{model}};
    REQUIRE(file.good());
    shape made;
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.starts_with("size ")) {
            made.size = line;
        } else if (line.starts_with("pivot ")) {
            made.pivot = line;
        } else if (line.starts_with("r ")) {
            std::istringstream words{line.substr(2)};
            int32 x      = 0;
            int32 y      = 0;
            int32 z      = 0;
            int32 length = 0;
            words >> x >> y >> z >> length;
            for (int32 step = 0; step < length; ++step) {
                made.cells.insert(std::format("{} {} {}", x + step, y, z));
            }
        }
    }
    return made;
}

struct piece final {
    std::string_view part;
    std::string_view armor;
    bool is_cast = true;
};

constexpr std::array<piece, 20> pieces{{
    {"p_humanoid/m_head.voxm", "p_helmet_medium_1/m_root.voxm", false},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_1/m_root.voxm", false},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_1/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_1/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_medium_1/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_heavy_1/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_medium_1/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_heavy_1/m_root.voxm"},
    {"p_humanoid/m_foot_r.voxm", "p_boot_medium_1/m_root.voxm"},
    {"p_humanoid/m_foot_r.voxm", "p_boot_heavy_1/m_root.voxm"},
    {"p_humanoid/m_head.voxm", "p_helmet_medium_2/m_root.voxm", false},
    {"p_humanoid/m_head.voxm", "p_helmet_heavy_2/m_root.voxm", false},
    {"p_humanoid/m_body.voxm", "p_chestplate_medium_2/m_root.voxm"},
    {"p_humanoid/m_body.voxm", "p_chestplate_heavy_2/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_medium_2/m_root.voxm"},
    {"p_humanoid/m_hand_r.voxm", "p_glove_r_heavy_2/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_medium_2/m_root.voxm"},
    {"p_humanoid/m_hand_l.voxm", "p_glove_l_heavy_2/m_root.voxm"},
    {"p_humanoid/m_foot_r.voxm", "p_boot_medium_2/m_root.voxm"},
    {"p_humanoid/m_foot_r.voxm", "p_boot_heavy_2/m_root.voxm"},
}};

}  // namespace

// см. docs/ENGINE.md#первый-тир-снаряжения
TEST_CASE("a piece of armour keeps the pivot of its body part, and a cast never sticks out of it", "[asset][armor]") {
    for (const piece& one : pieces) {
        INFO(one.armor);
        const shape part  = shape_of(one.part);
        const shape armor = shape_of(one.armor);
        CHECK(armor.pivot == part.pivot);
        CHECK_FALSE(armor.cells.empty());
        if (one.is_cast) {
            CHECK(armor.size == part.size);
            CHECK(std::ranges::includes(part.cells, armor.cells));
        }
    }
}
