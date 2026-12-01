#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

const vw::content::asset_ref small_ref{"models/m_human/head.voxm"};
const vw::content::asset_ref big_ref{"models/m_human/head_big.voxm"};

struct variant_fixture final {
    world w;
    voxel_catalog catalog;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library;

    explicit variant_fixture(
        vw::content::model_library_mode mode = vw::content::model_library_mode::runtime_static
    )
        : library{w.system<vw::ecs::model_system>().store(), catalog, ".", mode} {
        auto small = vw::content::model_draft::create(vec3i{4, 4, 4});
        small->set_pivot(vec3f{2.0F, 2.0F, 2.0F}).value();
        REQUIRE(library.adopt(small_ref, std::move(*small)));

        auto big = vw::content::model_draft::create(vec3i{8, 10, 8});
        big->set_pivot(vec3f{4.0F, 5.0F, 4.0F}).value();
        REQUIRE(library.adopt(big_ref, std::move(*big)));
    }

    [[nodiscard]] auto instantiate(
        const vw::content::vox_prefab_data& prefab, const vox_deserializer::options& options = {}
    ) -> vox_deserializer::result {
        vox_deserializer deserializer{w, parser, library};
        auto res = deserializer.instantiate(prefab, options);
        w.step();
        return res;
    }
};

auto make_prefab() -> vw::content::vox_prefab_data {
    vw::content::vox_prefab_data prefab;
    prefab.root_name = "head";

    vw::content::vox_entity_data head;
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

    vw::content::vox_entity_data helmet;
    helmet.name        = "helmet";
    helmet.parent_name = "head";
    helmet.add("transform", "0 3 0\t0 0 0\t1 1 1");
    prefab.entities.push_back(helmet);

    return prefab;
}

}  // namespace

TEST_CASE(
    "a variant slot survives a round trip through the world", "[variant]"
) {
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

    vw::content::vox_writer_plain writer;
    vox_serializer serializer{fx.w, writer, head, {.entity_names = res.entity_to_name}};

    const auto written = serializer.extract();
    const auto* tag    = written.entities.front().find("variant");

    REQUIRE(tag != nullptr);
    REQUIRE(tag->value == "head");
    REQUIRE(tag->prop("candidate") == small_ref.str());
    REQUIRE(tag->prop("selected") == "0");
    REQUIRE(tag->prop("target") == "head");
}

TEST_CASE(
    "switching a variant leaves the node and its subtree in place", "[variant]"
) {
    variant_fixture fx;

    const auto res    = fx.instantiate(make_prefab());
    const auto head   = res.name_to_entity.at("head");
    const auto helmet = res.name_to_entity.at("helmet");

    const auto head_before   = world_matrix_of(fx.w, head);
    const auto helmet_before = world_matrix_of(fx.w, helmet);

    REQUIRE(fx.w.system<variant_system>().apply(head, fx.library, 1).has_value());
    fx.w.step();

    REQUIRE(fx.w.get<model_component>(head).source == big_ref);
    REQUIRE(fx.w.get<model_component>(head).size() == vec3i{8, 10, 8});
    REQUIRE(fx.w.get<variant_slot_component>(head).selected == 1);

    REQUIRE(math::approx_equal(world_matrix_of(fx.w, head), head_before));
    REQUIRE(math::approx_equal(world_matrix_of(fx.w, helmet), helmet_before));
}

TEST_CASE(
    "the selection follows its candidate, not its number", "[variant]"
) {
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

TEST_CASE(
    "dropping the chosen candidate is reported", "[variant]"
) {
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

TEST_CASE(
    "a candidate outside the list is refused", "[variant]"
) {
    variant_fixture fx;

    const auto res  = fx.instantiate(make_prefab());
    const auto head = res.name_to_entity.at("head");

    const auto result = fx.w.system<variant_system>().apply(head, fx.library, 7);

    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == variant_error::out_of_range);
}

TEST_CASE(
    "a subtree candidate is not a volume swap", "[variant]"
) {
    variant_fixture fx;

    auto prefab = make_prefab();
    prefab.entities.front().tags.back().set_prop("candidate", "prefabs/m_head_orc.vox");

    const auto res  = fx.instantiate(prefab);
    const auto head = res.name_to_entity.at("head");

    const auto result = fx.w.system<variant_system>().apply(head, fx.library, 2);

    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == variant_error::unsupported_kind);
}

TEST_CASE(
    "runtime prefab loads share static refs and variant bindings serialize asset paths",
    "[variant][model_runtime]"
) {
    variant_fixture fx;
    const auto first       = fx.instantiate(make_prefab());
    const auto second      = fx.instantiate(make_prefab());
    const auto first_head  = first.name_to_entity.at("head");
    const auto second_head = second.name_to_entity.at("head");
    const auto& initial    = fx.w.get<model_component>(first_head);
    REQUIRE(initial.handle.valid());
    REQUIRE(fx.w.system<model_system>().store().validate_static(initial.handle));
    REQUIRE(initial.handle == fx.w.get<model_component>(second_head).handle);
    const auto shared = initial.handle;
    REQUIRE(fx.w.system<variant_system>().apply(first_head, fx.library, 1));
    REQUIRE(fx.w.get<model_component>(first_head).handle != shared);
    REQUIRE(fx.w.get<model_component>(second_head).handle == shared);
    vw::content::vox_writer_plain writer;
    vox_serializer serializer{fx.w, writer, first_head, {.entity_names = first.entity_to_name}};
    const auto prefab = serializer.extract();
    const auto found  = std::ranges::find(
        prefab.entities, std::string{"head"}, &vw::content::vox_entity_data::name
    );
    REQUIRE(found != prefab.entities.end());
    const auto* model = found->find("model");
    REQUIRE(model != nullptr);
    REQUIRE(model->value == big_ref.str());
    REQUIRE(model->props.empty());
}

TEST_CASE(
    "document prefab instances and variants receive independent editable volumes",
    "[variant][model_document]"
) {
    variant_fixture fx{vw::content::model_library_mode::editor_document};
    auto prefab = make_prefab();
    prefab.entities.back().add("model", small_ref.str());
    const auto first    = fx.instantiate(prefab);
    const auto second   = fx.instantiate(prefab);
    const auto head     = first.name_to_entity.at("head");
    const auto helmet   = first.name_to_entity.at("helmet");
    const auto other    = second.name_to_entity.at("head");
    auto& models        = fx.w.system<model_system>();
    const auto original = models.resource(head);
    REQUIRE_FALSE(fx.w.system<model_system>().store().validate_static(original));
    REQUIRE(original != models.resource(helmet));
    REQUIRE(original != models.resource(other));
    REQUIRE(models.edit(head, [](auto& edit) {
        edit.set_voxel({0, 0, 0}, color_id{9}).value();
        edit.set_state({0, 0, 0}, voxel_state{7}).value();
    }));
    REQUIRE(models.read(helmet).voxel_at({0, 0, 0}).color.is_empty());
    REQUIRE(models.read(other).voxel_at({0, 0, 0}).color.is_empty());
    REQUIRE(fx.library.find(small_ref).read()->voxel_at({0, 0, 0}).color.is_empty());
    auto retained = models.capture(head);
    REQUIRE(retained);
    REQUIRE(fx.w.system<variant_system>().apply(head, fx.library, 1));
    REQUIRE(models.resource(head) != original);
    REQUIRE_FALSE(fx.w.system<model_system>().store().validate_static(models.resource(head)));
    REQUIRE(models.read(head).size() == vec3i{8, 10, 8});
    REQUIRE(retained->read().state_at({0, 0, 0}) == voxel_state{7});
    REQUIRE(models.restore(head, *retained, small_ref));
    REQUIRE(models.read(head).size() == vec3i{4, 4, 4});
    vw::content::vox_writer_plain writer;
    vox_serializer serializer{fx.w, writer, head, {.entity_names = first.entity_to_name}};
    const auto saved = serializer.extract();
    REQUIRE(saved.entities.front().find("model")->value == small_ref.str());
    REQUIRE(saved.entities.front().find("model")->props.empty());
}

TEST_CASE(
    "document previews explicitly share static models while editable overrides remain independent",
    "[variant][model_document]"
) {
    variant_fixture fx{vw::content::model_library_mode::editor_document};
    const auto first =
        fx.instantiate(make_prefab(), {.models = model_instance_mode::static_instance});
    const auto second =
        fx.instantiate(make_prefab(), {.models = model_instance_mode::static_instance});
    const auto editable =
        fx.instantiate(make_prefab(), {.models = model_instance_mode::editable_instance});
    const auto first_head    = first.name_to_entity.at("head");
    const auto second_head   = second.name_to_entity.at("head");
    const auto editable_head = editable.name_to_entity.at("head");
    auto& models             = fx.w.system<model_system>();
    REQUIRE(fx.w.system<model_system>().store().validate_static(models.resource(first_head)));
    REQUIRE(models.resource(first_head) == models.resource(second_head));
    REQUIRE_FALSE(
        fx.w.system<model_system>().store().validate_static(models.resource(editable_head))
    );
    REQUIRE(
        models.edit(first_head, [](auto& edit) { return edit.fill(color_id{9}); }).error() ==
        vw::content::model_error::immutable_model
    );
    REQUIRE(fx.w.system<variant_system>().apply(
        first_head, fx.library, 1, model_instance_mode::static_instance
    ));
    REQUIRE(fx.w.system<model_system>().store().validate_static(models.resource(first_head)));
    REQUIRE(models.read(second_head).size() == vec3i{4, 4, 4});
    REQUIRE(models.read(editable_head).size() == vec3i{4, 4, 4});
    auto old_static = fx.library.find(small_ref);
    fx.library.clear_resources();
    REQUIRE_FALSE(old_static.valid());
    REQUIRE(models.resource(editable_head).valid());
}
