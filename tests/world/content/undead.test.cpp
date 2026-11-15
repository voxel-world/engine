#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;

using namespace vw;

TEST_CASE(
    "the production undead prefab has only the approved skeleton candidate", "[asset][undead][rig]"
) {
    const std::filesystem::path root{VW_ASSET_DIR};
    vw::content::vox_parser_plain parser;
    const auto human  = parser.parse(root / "prefabs/p_humanoid.vox");
    const auto undead = parser.parse(root / "prefabs/p_undead.vox");
    REQUIRE(human);
    REQUIRE(undead);
    REQUIRE(undead->rig == "humanoid");
    CHECK(undead->root_name == human->root_name);
    CHECK(undead->fsm_refs == human->fsm_refs);
    REQUIRE(undead->entities.size() == human->entities.size());
    std::set<std::string, std::less<>> targets;
    uint32 slots = 0;
    for (const auto& part : undead->entities) {
        INFO(part.name);
        const auto base =
            std::ranges::find(human->entities, part.name, &vw::content::vox_entity_data::name);
        REQUIRE(base != human->entities.end());
        CHECK(part.parent_name == base->parent_name);
        CHECK(part.value_of("anim_target") == base->value_of("anim_target"));
        if (part.value_of("anim_target").empty()) {
            continue;
        }
        targets.emplace(part.value_of("anim_target"));
        const auto* socket      = part.find("socket");
        const auto* base_socket = base->find("socket");
        REQUIRE(socket != nullptr);
        REQUIRE(base_socket != nullptr);
        CHECK(*socket == *base_socket);
        const auto* slot = part.find("variant");
        REQUIRE(slot != nullptr);
        CHECK(slot->prop("selected") == "0");
        std::set<std::string, std::less<>> candidates;
        uint32 candidate_count = 0;
        for (const auto& [name, value] : slot->props) {
            if (name != "candidate") {
                continue;
            }
            CHECK(value.starts_with("models/p_undead/"));
            CHECK(value == std::format("models/p_undead/m_{}_skeleton.voxm", part.name));
            CHECK(std::filesystem::path{value}.extension() == ".voxm");
            CHECK(std::filesystem::exists(root / value));
            candidates.insert(value);
            ++candidate_count;
        }
        REQUIRE(candidates.size() == 1);
        CHECK(candidate_count == 1);
        CHECK(
            part.value_of("model") == std::format("models/p_undead/m_{}_skeleton.voxm", part.name)
        );
        CHECK(candidates.contains(part.value_of("model")));
        ++slots;
    }
    REQUIRE(slots == 6);
    REQUIRE(targets.size() == 6);
    uint32 clips = 0;
    for (const auto& file : std::filesystem::directory_iterator{root / "animations"}) {
        if (!file.path().filename().string().starts_with("a_humanoid_")) {
            continue;
        }
        INFO(file.path().filename().string());
        vw::content::voxa_deserializer reader;
        const auto clip = reader.deserialize(file.path());
        REQUIRE(clip);
        REQUIRE((*clip)->get_rig() == "humanoid");
        for (const auto& track : (*clip)->get_tracks()) {
            INFO(track.get_target_name());
            CHECK(targets.contains(track.get_target_name()));
        }
        ++clips;
    }
    REQUIRE(clips > 30);
}
