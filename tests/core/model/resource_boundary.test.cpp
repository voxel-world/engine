#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

TEST_CASE(
    "a legacy model resource preserves its model across the loader boundary", "[model][core]"
) {
    content::model_registry registry;
    auto resource = content::create_model_resource(registry, vec3i{8, 8, 8});
    REQUIRE(resource.valid());
    REQUIRE_FALSE(resource.managed());
    const auto& legacy = resource.legacy_model();
    REQUIRE(legacy != nullptr);
    legacy->set_voxel({1, 2, 3}, color_id{7});

    auto wrapped = content::legacy_model_resource(legacy);
    REQUIRE(wrapped.legacy_model().get() == legacy.get());
    REQUIRE(wrapped.identity() == resource.identity());
    REQUIRE(wrapped.read().get_color({1, 2, 3}) == color_id{7});
}

TEST_CASE(
    "a managed model resource has no mutable legacy facade", "[model][core]"
) {
    content::model_store store;
    auto builder = store.create_builder({8, 8, 8});
    REQUIRE(builder.has_value());
    REQUIRE(builder->set_voxel({1, 2, 3}, {color_id{7}, material_id{}}));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner.has_value());
    auto resource = content::resource_from(store, owner->reference());
    REQUIRE(resource.has_value());
    REQUIRE(resource->managed());
    REQUIRE(resource->legacy_model() == nullptr);
    REQUIRE(resource->read().get_color({1, 2, 3}) == color_id{7});
}
