#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

const asset::asset_ref small_ref{"models/m_human/head.voxm"};
const asset::asset_ref big_ref{"models/m_human/head_big.voxm"};

struct variant_fixture final {
    world w;
    voxel_registry voxel_types;
    asset::vox_parser_plain parser;
    asset::model_library library{w.resource<asset::model_registry>(), voxel_types, "."};

    variant_fixture() {
        auto& models = w.resource<asset::model_registry>();

        auto small = models.create_unnamed(vec3i{4, 4, 4});
        small->set_pivot(vec3f{2.0F, 2.0F, 2.0F});
        library.adopt(small_ref, small);

        auto big = models.create_unnamed(vec3i{8, 10, 8});
        big->set_pivot(vec3f{4.0F, 5.0F, 4.0F});
        library.adopt(big_ref, big);
    }

    [[nodiscard]] auto instantiate(const asset::vox_prefab_data& prefab)
        -> vox_deserializer::result {
        vox_deserializer deserializer{w, parser, library};
        auto res = deserializer.instantiate(prefab, {});
        w.step();
        return res;
    }
};

auto make_prefab() -> asset::vox_prefab_data {
    asset::vox_prefab_data prefab;
    prefab.root_name = "head";

    asset::vox_entity_data head;
    head.name = "head";
    head.add("transform", "0 11 0\t0 0 0\t1 1 1");
    head.add("model", small_ref.str());
    head.add("variant", "head")
        .set_prop("candidate", small_ref.str())
        .set_prop("candidate", big_ref.str())
        .set_prop("selected", "0")
        .set_prop("target", "head")
        .set_prop("socket", "helmet");
    prefab.entities.push_back(head);

    asset::vox_entity_data helmet;
    helmet.name        = "helmet";
    helmet.parent_name = "head";
    helmet.add("transform", "0 3 0\t0 0 0\t1 1 1");
    prefab.entities.push_back(helmet);

    return prefab;
}

}  // namespace

TEST_CASE("a variant slot survives a round trip through the world", "[variant]") {
    variant_fixture fx;

    const auto res  = fx.instantiate(make_prefab());
    const auto head = res.name_to_entity.at("head");

    REQUIRE(fx.w.has<variant_slot_component>(head));

    const auto& slot = fx.w.get<variant_slot_component>(head);
    REQUIRE(slot.name == "head");
    REQUIRE(slot.candidates.size() == 2);
    REQUIRE(slot.candidates.back() == big_ref);
    REQUIRE(slot.selected == 0);
    REQUIRE(slot.required_targets == std::vector<std::string>{"head"});
    REQUIRE(slot.required_sockets == std::vector<std::string>{"helmet"});

    asset::vox_writer_plain writer;
    vox_serializer serializer{fx.w, writer, head, {.entity_names = res.entity_to_name}};

    const auto written = serializer.extract();
    const auto* tag    = written.entities.front().find("variant");

    REQUIRE(tag != nullptr);
    REQUIRE(tag->value == "head");
    REQUIRE(tag->prop("candidate") == small_ref.str());
    REQUIRE(tag->prop("selected") == "0");
    REQUIRE(tag->prop("target") == "head");
}

TEST_CASE("switching a variant leaves the node and its subtree in place", "[variant]") {
    variant_fixture fx;

    const auto res    = fx.instantiate(make_prefab());
    const auto head   = res.name_to_entity.at("head");
    const auto helmet = res.name_to_entity.at("helmet");

    const auto head_before   = fx.w.get<transform_component>(head).get_world_matrix();
    const auto helmet_before = fx.w.get<transform_component>(helmet).get_world_matrix();

    REQUIRE(fx.w.system<variant_system>().apply(head, fx.library, 1).has_value());
    fx.w.step();

    REQUIRE(fx.w.get<model_component>(head).get_source() == big_ref);
    REQUIRE(fx.w.get<model_component>(head).size() == vec3i{8, 10, 8});
    REQUIRE(fx.w.get<variant_slot_component>(head).selected == 1);

    REQUIRE(math::approx_equal(
        fx.w.get<transform_component>(head).get_world_matrix(), head_before
    ));
    REQUIRE(math::approx_equal(
        fx.w.get<transform_component>(helmet).get_world_matrix(), helmet_before
    ));
}

TEST_CASE("the selection follows its candidate, not its number", "[variant]") {
    variant_fixture fx;

    const auto res  = fx.instantiate(make_prefab());
    const auto head = res.name_to_entity.at("head");

    auto& variants = fx.w.system<variant_system>();
    REQUIRE(variants.apply(head, fx.library, 1).has_value());

    const bool moved = replace_candidates(fx.w.edit<variant_slot_component>(head), {big_ref});

    REQUIRE_FALSE(moved);
    REQUIRE(fx.w.get<variant_slot_component>(head).selected == 0);
    REQUIRE(fx.w.get<variant_slot_component>(head).selected_ref() == big_ref);
}

TEST_CASE("dropping the chosen candidate is reported", "[variant]") {
    variant_fixture fx;

    const auto res  = fx.instantiate(make_prefab());
    const auto head = res.name_to_entity.at("head");

    auto& variants = fx.w.system<variant_system>();
    REQUIRE(variants.apply(head, fx.library, 1).has_value());

    const bool moved = replace_candidates(fx.w.edit<variant_slot_component>(head), {small_ref});

    REQUIRE(moved);
    REQUIRE(fx.w.get<variant_slot_component>(head).selected == 0);
    REQUIRE(fx.w.get<variant_slot_component>(head).selected_ref() == small_ref);
}

TEST_CASE("a candidate outside the list is refused", "[variant]") {
    variant_fixture fx;

    const auto res  = fx.instantiate(make_prefab());
    const auto head = res.name_to_entity.at("head");

    const auto result = fx.w.system<variant_system>().apply(head, fx.library, 7);

    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == variant_error::out_of_range);
}

TEST_CASE("a subtree candidate is not a volume swap", "[variant]") {
    variant_fixture fx;

    auto prefab = make_prefab();
    prefab.entities.front().tags.back().set_prop("candidate", "prefabs/m_head_orc.vox");

    const auto res  = fx.instantiate(prefab);
    const auto head = res.name_to_entity.at("head");

    const auto result = fx.w.system<variant_system>().apply(head, fx.library, 2);

    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == variant_error::unsupported_kind);
}
