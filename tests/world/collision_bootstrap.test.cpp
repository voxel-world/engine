#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

class catalog_observer final {
public:
    static constexpr std::string_view system_name = "catalog_observer";

    catalog_observer(
        world& w, uint32& terrain
    ) {
        terrain = w.collisions().bit("terrain");
    }

    auto update(
        float32
    ) -> void {}
};

auto reordered_catalog() -> collision_catalog {
    auto parsed = collision_catalog::parse(
        R"({"schema_version":1,"layers":["prop","terrain","character","fixture","solid"],"profiles":{}})"
    );
    REQUIRE(parsed.has_value());
    return std::move(*parsed);
}

}  // namespace

TEST_CASE(
    "a world owns an immutable collision catalog before installing consumers",
    "[collision][bootstrap]"
) {
    world w{default_voxel_registry(), reordered_catalog()};
    uint32 observed_terrain = 0;
    w.add_system<catalog_observer>(tick_stage::intent, observed_terrain);

    REQUIRE(observed_terrain == 2U);
    REQUIRE(w.collisions().names().size() == 5);
    REQUIRE(w.collisions().profiles().empty());
    STATIC_REQUIRE(std::same_as<decltype(w.collisions()), const collision_catalog&>);
    STATIC_REQUIRE_FALSE(std::is_assignable_v<decltype(w.collisions()), collision_catalog>);
}

TEST_CASE(
    "legacy world construction supplies only terrain to the new catalog", "[collision][bootstrap]"
) {
    world w;
    REQUIRE(w.collisions().names().size() == 1);
    REQUIRE(w.collisions().bit("terrain") != 0);
    REQUIRE(w.collisions().bit("character") == 0);
    REQUIRE(w.collisions().profiles().empty());

    w.create().with<transform_component>().with<collider_component>();
    REQUIRE(w.resource<layer_table>().ensure("legacy_extra") != 0);
    REQUIRE(w.collisions().bit("legacy_extra") == 0);
    REQUIRE_FALSE(w.collisions().resolve("legacy_extra", {}).has_value());
    REQUIRE(w.collisions().names().size() == 1);
}

TEST_CASE(
    "legacy masks cross the catalog boundary by names instead of bit positions",
    "[collision][bootstrap]"
) {
    world w{default_voxel_registry(), reordered_catalog()};
    const auto& legacy = w.resource<layer_table>();
    REQUIRE(legacy.bit("terrain") == spatial_layer::terrain);
    REQUIRE(w.collisions().bit("terrain") != legacy.bit("terrain"));

    const auto mapped =
        remap_legacy_layers(spatial_layer::terrain | spatial_layer::prop, legacy, w.collisions());
    REQUIRE(mapped.has_value());
    REQUIRE(*mapped == (w.collisions().bit("terrain") | w.collisions().bit("prop")));
    REQUIRE(*mapped == 3U);
    REQUIRE(*remap_legacy_layers(0, legacy, w.collisions()) == 0);
}

TEST_CASE(
    "legacy mask remapping rejects unmapped bits and names without growing catalogs",
    "[collision][bootstrap]"
) {
    world w;
    const auto& legacy     = w.resource<layer_table>();
    const auto unknown_bit = remap_legacy_layers(1U << 31U, legacy, w.collisions());
    REQUIRE_FALSE(unknown_bit.has_value());
    REQUIRE(unknown_bit.error().find("source name") != std::string::npos);

    const auto unknown_name = remap_legacy_layers(spatial_layer::fixture, legacy, w.collisions());
    REQUIRE_FALSE(unknown_name.has_value());
    REQUIRE(unknown_name.error().find("fixture") != std::string::npos);
    REQUIRE(w.collisions().names().size() == 1);
    REQUIRE(legacy.names().size() == builtin_layers.size());
}

TEST_CASE(
    "legacy remapping handles bit 31 and a terrain category at the last bit",
    "[collision][bootstrap]"
) {
    layer_table legacy;
    while (legacy.names().size() < 32) {
        REQUIRE(legacy.ensure(std::format("extra_{}", legacy.names().size())) != 0);
    }
    std::string text = R"({"schema_version":1,"layers":[)";
    for (const auto& name : legacy.names() | std::views::reverse) {
        if (text.back() != '[') {
            text += ',';
        }
        text += std::format("\"{}\"", name);
    }
    text += R"(],"profiles":{}})";
    const auto catalog = collision_catalog::parse(text);
    REQUIRE(catalog.has_value());
    REQUIRE(catalog->bit("terrain") == (1U << 31U));
    const auto mapped = remap_legacy_layers((1U << 31U) | spatial_layer::terrain, legacy, *catalog);
    REQUIRE(mapped.has_value());
    REQUIRE(*mapped == ((1U << 31U) | 1U));
}

TEST_CASE(
    "a world keeps its catalog after the bootstrap source is destroyed", "[collision][bootstrap]"
) {
    const auto made = [] {
        const auto source = reordered_catalog();
        return std::make_unique<world>(default_voxel_registry(), source);
    }();
    REQUIRE(made->collisions().bit("terrain") == 2U);
    REQUIRE(made->collisions().bit("prop") == 1U);
}
