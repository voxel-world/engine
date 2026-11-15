#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;

using namespace vw;

namespace {

auto prefab(
    std::string_view name
) -> vw::content::vox_prefab_data {
    vw::content::vox_parser_plain parser;
    const auto parsed =
        parser.parse(std::filesystem::path{VW_ASSET_DIR} / "prefabs" / std::format("{}.vox", name));
    REQUIRE(parsed.has_value());
    return *parsed;
}

auto without_appearance(
    vw::content::vox_prefab_data data
) -> vw::content::vox_prefab_data {
    for (auto& entity : data.entities) {
        std::erase_if(entity.tags, [](const vw::content::vox_tag& tag) {
            return tag.name == "model" || tag.name == "variant";
        });
    }
    return data;
}

}  // namespace

TEST_CASE(
    "the accepted skeleton under undead preserves the complete humanoid rig", "[asset][undead][rig]"
) {
    const auto human    = prefab("p_humanoid");
    const auto skeleton = prefab("p_undead");

    REQUIRE(skeleton.rig == "humanoid");
    REQUIRE(without_appearance(skeleton) == without_appearance(human));

    for (const auto& entity : skeleton.entities) {
        const auto model = entity.value_of("model");
        if (!model.empty()) {
            INFO(entity.name);
            REQUIRE(model == std::format("models/p_undead/m_{}_skeleton.voxm", entity.name));
            REQUIRE(std::filesystem::exists(std::filesystem::path{VW_ASSET_DIR} / model));
        }
    }
}

TEST_CASE(
    "every humanoid clip drives the accepted skeleton under undead", "[asset][undead][rig]"
) {
    const auto skeleton = prefab("p_undead");
    std::set<std::string, std::less<>> targets;
    for (const auto& entity : skeleton.entities) {
        if (const auto target = entity.value_of("anim_target"); !target.empty()) {
            targets.emplace(target);
        }
    }
    REQUIRE(targets.size() == 6);

    int32 clips = 0;
    for (const auto& file :
         std::filesystem::directory_iterator{std::filesystem::path{VW_ASSET_DIR} / "animations"}) {
        if (!file.path().filename().string().starts_with("a_humanoid_")) {
            continue;
        }
        INFO(file.path().filename().string());
        vw::content::voxa_deserializer reader;
        const auto clip = reader.deserialize(file.path());
        REQUIRE(clip.has_value());
        REQUIRE((*clip)->get_rig() == "humanoid");
        for (const auto& track : (*clip)->get_tracks()) {
            INFO(track.get_target_name());
            REQUIRE(targets.contains(track.get_target_name()));
        }
        ++clips;
    }
    REQUIRE(clips > 30);
}
