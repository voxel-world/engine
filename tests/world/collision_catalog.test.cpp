#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.physics;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr std::string_view catalog_text = R"({
    "schema_version": 1,
    "layers": ["actor", "terrain", "trigger", "camera"],
    "profiles": {
        "actor": {
            "category": "actor",
            "block_mask": ["actor", "terrain"],
            "overlap_mask": ["trigger"],
            "mode": "both",
            "overlap_events": false,
            "contact_events": true
        },
        "zone": {
            "category": "trigger",
            "block_mask": [],
            "overlap_mask": ["actor"],
            "mode": "queries",
            "overlap_events": true,
            "contact_events": false
        },
        "ground": {
            "category": "terrain",
            "block_mask": ["actor", "camera"],
            "overlap_mask": [],
            "mode": "both",
            "overlap_events": false,
            "contact_events": false
        },
        "camera": {
            "category": "camera",
            "block_mask": ["terrain"],
            "overlap_mask": [],
            "mode": "queries",
            "overlap_events": false,
            "contact_events": false
        }
    }
})";

auto document() -> json::value {
    auto parsed = json::parse(catalog_text);
    REQUIRE(parsed.has_value());
    return std::move(*parsed);
}

auto changed_actor(
    std::string key, json::value value
) -> std::string {
    auto root   = document();
    auto* actor = root.as_object()->find("profiles")->as_object()->find("actor")->as_object();
    actor->set(std::move(key), std::move(value));
    return json::dump(root);
}

struct temporary_catalog final {
    std::filesystem::path file = std::filesystem::temp_directory_path() /
        std::format("vw_collision_catalog_{}.json",
                    std::chrono::steady_clock::now().time_since_epoch().count());

    ~temporary_catalog() {
        std::error_code error;
        std::filesystem::remove(file, error);
    }
};

}  // namespace

TEST_CASE(
    "a collision catalog takes all category bits from its data", "[world][collision_catalog]"
) {
    const auto catalog = collision_catalog::parse(catalog_text);
    REQUIRE(catalog.has_value());
    REQUIRE(catalog->names().size() == 4);
    CHECK(catalog->names()[0] == "actor");
    CHECK(catalog->bit("actor") == 1U);
    CHECK(catalog->bit("terrain") == 2U);
    CHECK(catalog->bit("solid") == 0U);
    CHECK(catalog->bit("fixture") == 0U);
    CHECK(catalog->profiles().size() == 4);
    CHECK(catalog->profile("missing") == nullptr);

    const auto actor = catalog->resolve("actor");
    REQUIRE(actor.has_value());
    CHECK(actor->category == catalog->bit("actor"));
    CHECK(actor->block_mask == (catalog->bit("actor") | catalog->bit("terrain")));
    CHECK(actor->overlap_mask == catalog->bit("trigger"));
    CHECK(actor->mode == physics::collision_mode::both);
    CHECK(actor->contact_events);
    CHECK_FALSE(actor->overlap_events);
}

TEST_CASE(
    "the minimal collision catalog is only an explicit empty world", "[world][collision_catalog]"
) {
    const auto catalog = collision_catalog::minimal();
    REQUIRE(catalog.names().size() == 1);
    CHECK(catalog.names()[0] == "terrain");
    CHECK(catalog.profiles().empty());
    CHECK_FALSE(catalog.resolve("ground", {}, collision_target::field).has_value());
    CHECK(catalog.compile_mask({}) == 0U);

    const auto parsed =
        collision_catalog::parse(R"({"schema_version":1,"layers":["terrain"],"profiles":{}})");
    REQUIRE(parsed.has_value());
    CHECK(parsed->names()[0] == "terrain");
    CHECK_FALSE(collision_catalog::parse(R"({"layers":["terrain"]})").has_value());
}

TEST_CASE(
    "catalog version and required objects are strict JSON types", "[world][collision_catalog]"
) {
    const std::array<std::string_view, 12> invalid{
        R"({"schema_version":true,"layers":["terrain"],"profiles":{}})",
        R"({"schema_version":"1","layers":["terrain"],"profiles":{}})",
        R"({"schema_version":1.0,"layers":["terrain"],"profiles":{}})",
        R"({"schema_version":1e0,"layers":["terrain"],"profiles":{}})",
        R"({"schema_version":2,"layers":["terrain"],"profiles":{}})",
        R"({"schema_version":1,"layers":[],"profiles":{}})",
        R"({"schema_version":1,"layers":["actor"],"profiles":{}})",
        R"({"schema_version":1,"layers":["terrain"],"profiles":[]})",
        R"({"schema_version":1,"layers":["terrain"],"profiles":{},"extra":0})",
        R"({"schema_version":1,"layers":["terrain"],"profiles":{},})",
        R"({"schema_version":1,"layers":["terrain"],"profiles":{}} // comment)",
        R"([{"schema_version":1,"layers":["terrain"],"profiles":{}}])",
    };
    for (const auto text : invalid) {
        CAPTURE(text);
        CHECK_FALSE(collision_catalog::parse(text).has_value());
    }
}

TEST_CASE(
    "catalogs reject duplicate JSON keys including escaped spellings", "[world][collision_catalog]"
) {
    const std::array<std::pair<std::string_view, std::string_view>, 4> invalid{{
        {R"({"schema_version":1,"schema_version":1,"layers":["terrain"],"profiles":{}})",
         "$.schema_version"},
        {R"({"schema_version":1,"\u0073chema_version":1,"layers":["terrain"],"profiles":{}})",
         "$.schema_version"},
        {R"({"schema_version":1,"layers":["terrain"],"profiles":{"same":{},"same":{}}})",
         "$.profiles.same"},
        {R"({"schema_version":1,"layers":["terrain"],"profiles":{"same":{"mode":"queries","mode":"both"}}})",
         "$.profiles.same.mode"},
    }};
    for (const auto& [text, path] : invalid) {
        const auto parsed = collision_catalog::parse(text);
        REQUIRE_FALSE(parsed.has_value());
        CHECK(parsed.error().find(path) != std::string::npos);
        CHECK(parsed.error().find("duplicate JSON key") != std::string::npos);
    }
}

TEST_CASE(
    "category and profile names follow the ASCII grammar", "[world][collision_catalog]"
) {
    const std::array<std::string, 8> invalid_names{
        "",
        "Actor",
        "1actor",
        "two words",
        "with-dash",
        "with.dot",
        "caf\xc3\xa9",
        std::string(64, 'a')
    };
    for (const auto& name : invalid_names) {
        auto root = document();
        root.as_object()->find("layers")->as_array()->push_back(json::value{name});
        CHECK_FALSE(collision_catalog::parse(json::dump(root)).has_value());

        root                    = document();
        auto* profiles          = root.as_object()->find("profiles")->as_object();
        const json::value actor = *profiles->find("actor");
        profiles->set(name, actor);
        CHECK_FALSE(collision_catalog::parse(json::dump(root)).has_value());
    }

    auto root    = document();
    auto* layers = root.as_object()->find("layers")->as_array();
    layers->push_back(json::value{std::string(63, 'a')});
    CHECK(collision_catalog::parse(json::dump(root)).has_value());

    layers->push_back(json::value{"actor"});
    CHECK_FALSE(collision_catalog::parse(json::dump(root)).has_value());
}

TEST_CASE(
    "all 32 bits are available with terrain counted once", "[world][collision_catalog]"
) {
    json::array layers;
    for (uint32 index = 0; index < 31; ++index) {
        layers.emplace_back(std::format("layer_{}", index));
    }
    layers.emplace_back("terrain");
    json::value root{
        json::object{{"schema_version", 1}, {"layers", layers}, {"profiles", json::object{}}}
    };
    const auto full = collision_catalog::parse(json::dump(root));
    REQUIRE(full.has_value());
    CHECK(full->names().size() == 32);
    CHECK(full->bit("terrain") == (uint32{1} << 31));
    const auto compiled = full->compile_mask(full->names());
    REQUIRE(compiled.has_value());
    CHECK(*compiled == std::numeric_limits<uint32>::max());

    layers.emplace_back("overflow");
    root.as_object()->set("layers", std::move(layers));
    CHECK_FALSE(collision_catalog::parse(json::dump(root)).has_value());
}

TEST_CASE(
    "profiles require exactly their complete typed fields", "[world][collision_catalog]"
) {
    const std::array<std::pair<std::string, json::value>, 12> invalid{{
        {"category", json::value{"missing"}},
        {"category", json::value{json::array{json::value{"actor"}}}},
        {"block_mask", json::value{"terrain"}},
        {"block_mask", json::value{json::array{json::value{"missing"}}}},
        {"block_mask", json::value{json::array{json::value{"terrain"}, json::value{"terrain"}}}},
        {"overlap_mask", json::value{json::array{json::value{"terrain"}}}},
        {"mode", json::value{"invalid"}},
        {"mode", json::value{1}},
        {"overlap_events", json::value{0}},
        {"contact_events", json::value{"false"}},
        {"extra", json::value{false}},
        {"parent_profile", json::value{"ground"}},
    }};
    for (const auto& [field, value] : invalid) {
        const auto parsed = collision_catalog::parse(changed_actor(field, value));
        REQUIRE_FALSE(parsed.has_value());
        CHECK(parsed.error().find("$.profiles.actor") != std::string::npos);
    }
    for (const auto field :
         {"category", "block_mask", "overlap_mask", "mode", "overlap_events", "contact_events"}) {
        auto root = document();
        root.as_object()->find("profiles")->as_object()->find("actor")->as_object()->erase(field);
        const auto parsed = collision_catalog::parse(json::dump(root));
        REQUIRE_FALSE(parsed.has_value());
        CHECK(parsed.error().find(field) != std::string::npos);
    }
    CHECK_FALSE(
        collision_catalog::parse(changed_actor("mode", json::value{"queries"})).has_value()
    );
    CHECK_FALSE(
        collision_catalog::parse(changed_actor("mode", json::value{"disabled"})).has_value()
    );
}

TEST_CASE(
    "mode participation validates subscriptions after overrides", "[world][collision_catalog]"
) {
    const auto catalog = collision_catalog::parse(catalog_text);
    REQUIRE(catalog.has_value());
    collision_overrides overrides;
    overrides.mode = physics::collision_mode::physics;
    CHECK_FALSE(catalog->resolve("zone", overrides).has_value());
    overrides.overlap_events = false;
    CHECK(catalog->resolve("zone", overrides).has_value());
    overrides.mode           = physics::collision_mode::queries;
    overrides.contact_events = true;
    CHECK_FALSE(catalog->resolve("zone", overrides).has_value());
    overrides.mode = static_cast<physics::collision_mode>(255);
    CHECK_FALSE(catalog->resolve("zone", overrides).has_value());
}

TEST_CASE(
    "explicit empty masks and false overrides differ from inheritance", "[world][collision_catalog]"
) {
    const auto catalog = collision_catalog::parse(catalog_text);
    REQUIRE(catalog.has_value());
    collision_overrides overrides;
    overrides.block_mask.emplace();
    overrides.overlap_mask.emplace();
    overrides.contact_events = false;
    const auto empty         = catalog->resolve("actor", overrides);
    REQUIRE(empty.has_value());
    CHECK(empty->block_mask == 0U);
    CHECK(empty->overlap_mask == 0U);
    CHECK_FALSE(empty->contact_events);
    CHECK(empty->mode == physics::collision_mode::both);

    const auto inherited = catalog->resolve("actor");
    REQUIRE(inherited.has_value());
    CHECK(inherited->block_mask != 0U);
    CHECK(inherited->overlap_mask != 0U);
    CHECK(inherited->contact_events);

    overrides                = {};
    overrides.overlap_events = false;
    const auto silent_zone   = catalog->resolve("zone", overrides);
    REQUIRE(silent_zone.has_value());
    CHECK_FALSE(silent_zone->overlap_events);
    CHECK(catalog->profile("zone")->filter.overlap_events);
}

TEST_CASE(
    "overrides are fully validated without bypassing the profile", "[world][collision_catalog]"
) {
    const auto catalog = collision_catalog::parse(catalog_text);
    REQUIRE(catalog.has_value());
    collision_overrides overrides;
    overrides.category       = "actor";
    overrides.block_mask     = std::vector<std::string>{"terrain"};
    overrides.overlap_mask   = std::vector<std::string>{};
    overrides.mode           = physics::collision_mode::both;
    overrides.overlap_events = false;
    overrides.contact_events = false;
    CHECK_FALSE(catalog->resolve("missing", overrides).has_value());

    overrides.category = "missing";
    CHECK_FALSE(catalog->resolve("actor", overrides).has_value());
    overrides.category   = "actor";
    overrides.block_mask = std::vector<std::string>{"missing"};
    CHECK_FALSE(catalog->resolve("actor", overrides).has_value());
    overrides.block_mask = std::vector<std::string>{"terrain", "terrain"};
    CHECK_FALSE(catalog->resolve("actor", overrides).has_value());

    overrides              = {};
    overrides.overlap_mask = std::vector<std::string>{"terrain"};
    CHECK_FALSE(catalog->resolve("actor", overrides).has_value());
    overrides.block_mask = std::vector<std::string>{};
    CHECK(catalog->resolve("actor", overrides).has_value());
}

TEST_CASE(
    "terrain is only an actual field or a virtual query source", "[world][collision_catalog]"
) {
    const auto catalog = collision_catalog::parse(catalog_text);
    REQUIRE(catalog.has_value());
    CHECK_FALSE(catalog->resolve("ground").has_value());
    CHECK(catalog->resolve("ground", {}, collision_target::field).has_value());
    CHECK(catalog->resolve("ground", {}, collision_target::query).has_value());
    CHECK_FALSE(catalog->resolve("actor", {}, collision_target::field).has_value());
    CHECK_FALSE(catalog->resolve("actor", {}, static_cast<collision_target>(255)).has_value());

    collision_overrides overrides;
    overrides.category = "terrain";
    CHECK_FALSE(catalog->resolve("actor", overrides).has_value());
    overrides.block_mask.emplace();
    const auto field = catalog->resolve("actor", overrides, collision_target::field);
    REQUIRE(field.has_value());
    CHECK(field->block_mask == 0U);
    CHECK(
        physics::resolve_pair(*field, *catalog->resolve("actor")) !=
        physics::collision_response::block
    );
}

TEST_CASE(
    "catalog remapping uses names and refuses unknown source bits", "[world][collision_catalog]"
) {
    const auto source = collision_catalog::parse(catalog_text);
    REQUIRE(source.has_value());
    auto root = document();
    root.as_object()->set(
        "layers",
        json::array{
            json::value{"camera"},
            json::value{"trigger"},
            json::value{"terrain"},
            json::value{"actor"}
        }
    );
    const auto target = collision_catalog::parse(json::dump(root));
    REQUIRE(target.has_value());
    const uint32 before = source->bit("actor") | source->bit("terrain");
    const auto remapped = target->remap_mask(before, *source);
    REQUIRE(remapped.has_value());
    CHECK(*remapped == (target->bit("actor") | target->bit("terrain")));
    CHECK(*remapped != before);
    CHECK(target->remap_mask(0, *source) == 0U);
    CHECK_FALSE(target->remap_mask(uint32{1} << 31, *source).has_value());
    CHECK_FALSE(collision_catalog::minimal().remap_mask(before, *source).has_value());

    const std::array<std::string, 2> duplicate{"actor", "actor"};
    const std::array<std::string, 1> missing{"missing"};
    CHECK_FALSE(source->compile_mask(duplicate).has_value());
    CHECK_FALSE(source->compile_mask(missing).has_value());
}

TEST_CASE(
    "catalog loading preserves file and schema diagnostics", "[world][collision_catalog]"
) {
    temporary_catalog saved;
    {
        std::ofstream output{saved.file};
        output << catalog_text;
        REQUIRE(output.good());
    }
    const auto loaded = collision_catalog::load(saved.file);
    REQUIRE(loaded.has_value());
    CHECK(loaded->bit("terrain") == 2U);

    {
        std::ofstream output{saved.file, std::ios::trunc};
        output << R"({"schema_version":1,"layers":["actor"],"profiles":{}})";
        REQUIRE(output.good());
    }
    const auto invalid = collision_catalog::load(saved.file);
    REQUIRE_FALSE(invalid.has_value());
    CHECK(invalid.error().find(saved.file.generic_string()) != std::string::npos);
    CHECK(invalid.error().find("$.layers") != std::string::npos);

    const auto missing = collision_catalog::load(saved.file.string() + ".missing");
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().find("cannot open") != std::string::npos);
}
