#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

TEST_CASE(
    "a model handle borrows its static publication and detects scope release", "[model][core]"
) {
    content::model_store store;
    content::model handle;
    {
        auto scope = store.create_scope();
        REQUIRE(scope);
        auto draft = content::model_draft::create({8, 8, 8});
        REQUIRE(draft->set_voxel({1, 2, 3}, color_id{7}));
        auto published = store.publish_static(*scope, std::move(*draft));
        REQUIRE(published);
        REQUIRE_FALSE(draft->read().valid());
        REQUIRE(draft->compact_pages() == 0);
        REQUIRE(content::copy_draft(draft->read()).error() == content::model_error::invalid_handle);
        handle = *published;
        REQUIRE(handle.read()->voxel_at({1, 2, 3}) == color_id{7});
    }
    REQUIRE_FALSE(handle.valid());
    REQUIRE_FALSE(handle.read());
}

TEST_CASE(
    "copying a dynamic model handle only grants read access", "[model][core]"
) {
    content::model_store store;
    auto draft = content::model_draft::create({8, 8, 8});
    REQUIRE(draft->set_voxel({1, 2, 3}, color_id{7}));
    auto owner = store.create_dynamic(std::move(*draft));
    REQUIRE(owner);
    auto handle     = owner->handle();
    const auto copy = handle;
    REQUIRE(copy.id() == handle.id());
    REQUIRE(copy.read()->voxel_at({1, 2, 3}) == color_id{7});
    static_assert(std::is_copy_constructible_v<content::model>);
    static_assert(!std::is_copy_constructible_v<content::model_owner>);
}
