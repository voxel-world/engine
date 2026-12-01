#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;

using namespace vw;

namespace {

class temp_root final {
public:
    explicit temp_root(
        std::string_view name
    )
        : path_(std::filesystem::temp_directory_path() / std::format("vw_{}", name)) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }

    ~temp_root() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    temp_root(const temp_root&)                    = delete;
    auto operator=(const temp_root&) -> temp_root& = delete;

    [[nodiscard]] auto path() const -> const std::filesystem::path& {
        return path_;
    }

private:
    std::filesystem::path path_;
};

}  // namespace

TEST_CASE(
    "a model survives a round trip through the library", "[library]"
) {
    const temp_root root{"library_round_trip"};
    vw::content::model_store store;
    const voxel_catalog catalog;
    vw::content::model_library library{store, catalog, root.path()};

    auto source = vw::content::model_draft::create(vec3i{4, 4, 4});
    REQUIRE(source->set_voxel({1, 2, 3}, color_ids::green[4]));
    REQUIRE(source->set_pivot(vec3f{1.5F, 2.5F, 3.5F}));

    const vw::content::asset_ref ref{"models/m_human/body.voxm"};
    REQUIRE(library.save(ref, source->read()).has_value());

    REQUIRE(std::filesystem::exists(root.path() / "models/m_human/body.voxm"));

    vw::content::model_store other_store;
    vw::content::model_library other{other_store, catalog, root.path()};

    const auto restored = other.load(ref);
    REQUIRE(restored.has_value());
    REQUIRE(restored->read()->size() == vec3i{4, 4, 4});
    REQUIRE(restored->read()->voxel_at({1, 2, 3}).color == color_ids::green[4]);
    REQUIRE(restored->read()->pivot() == vec3f{1.5F, 2.5F, 3.5F});
}

TEST_CASE(
    "the library hands out one model per ref", "[library]"
) {
    const temp_root root{"library_dedup"};
    vw::content::model_store store;
    const voxel_catalog catalog;
    vw::content::model_library library{store, catalog, root.path()};

    auto source = vw::content::model_draft::create(vec3i{2, 2, 2});
    const vw::content::asset_ref ref{"models/head.voxm"};
    REQUIRE(library.save(ref, source->read()).has_value());

    const auto first  = library.load(ref);
    const auto second = library.load(ref);

    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    REQUIRE(first->id() == second->id());
}

TEST_CASE(
    "a missing model is an error, not a crash", "[library]"
) {
    const temp_root root{"library_missing"};
    vw::content::model_store store;
    const voxel_catalog catalog;
    vw::content::model_library library{store, catalog, root.path()};

    const auto missing = library.load(vw::content::asset_ref{"models/nothing.voxm"});

    REQUIRE_FALSE(missing.has_value());
    REQUIRE(missing.error() == vw::content::voxm_deserializer::error_type::file_open_failed);
}

TEST_CASE(
    "an adopted model answers the next lookup", "[library]"
) {
    const temp_root root{"library_adopt"};
    vw::content::model_store store;
    const voxel_catalog catalog;
    vw::content::model_library library{store, catalog, root.path()};

    auto source = vw::content::model_draft::create(vec3i{2, 2, 2});
    const vw::content::asset_ref ref{"models/hand.voxm"};

    REQUIRE(!library.find(ref).valid());
    const auto adopted = library.adopt(ref, std::move(*source)).value();
    REQUIRE(library.find(ref).id() == adopted.id());

    const auto loaded = library.load(ref);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->id() == adopted.id());
}

TEST_CASE(
    "a forgotten model is read from disk again", "[library]"
) {
    const temp_root root{"library_forget"};
    vw::content::model_store store;
    const voxel_catalog catalog;
    vw::content::model_library library{store, catalog, root.path()};

    auto saved = vw::content::model_draft::create(vec3i{2, 2, 2});
    const vw::content::asset_ref ref{"models/foot.voxm"};
    REQUIRE(library.save(ref, saved->read()).has_value());

    auto edited = vw::content::model_draft::create(vec3i{2, 2, 2});
    REQUIRE(edited->set_voxel({0, 0, 0}, color_ids::green[4]));
    const auto old = library.adopt(ref, std::move(*edited)).value();

    library.forget(ref);
    REQUIRE(!library.find(ref).valid());

    const auto loaded = library.load(ref);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->id() != old.id());
    REQUIRE(loaded->read()->voxel_at({0, 0, 0}).is_empty());
}
