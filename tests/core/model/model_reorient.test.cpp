#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr vec3i slab_size{4, 5, 6};

constexpr std::array all_axes{
    vw::content::voxel_axis::x, vw::content::voxel_axis::y, vw::content::voxel_axis::z
};

auto make_slab() -> vw::content::model_draft {
    auto m = vw::content::model_draft::create(slab_size);
    m->set_voxel({1, 2, 3}, color_ids::gray[8]).value();
    m->set_voxel({0, 0, 0}, color_ids::gray[14]).value();
    m->set_voxel({3, 4, 5}, color_ids::gray[4]).value();
    m->set_voxel({2, 0, 4}, color_ids::gray[18]).value();

    m->set_pivot(vec3f{1.5f, 2.f, 0.5f}).value();
    return std::move(*m);
}

auto same_volume(
    vw::content::model_view left, vw::content::model_view right
) -> bool {
    if (left.size() != right.size() || left.pivot() != right.pivot()) {
        return false;
    }

    const auto size = left.size();
    for (int32 x = 0; x < size.x; ++x) {
        for (int32 y = 0; y < size.y; ++y) {
            for (int32 z = 0; z < size.z; ++z) {
                if (left.voxel_at({x, y, z}).color != right.voxel_at({x, y, z}).color) {
                    return false;
                }
            }
        }
    }

    return true;
}

auto solid_count(
    vw::content::model_view m
) -> int32 {
    int32 count     = 0;
    const auto size = m.size();
    for (int32 x = 0; x < size.x; ++x) {
        for (int32 y = 0; y < size.y; ++y) {
            for (int32 z = 0; z < size.z; ++z) {
                count += m.voxel_at({x, y, z}).is_empty() ? 0 : 1;
            }
        }
    }
    return count;
}

}  // namespace

TEST_CASE(
    "the default orientation copies the volume as it is", "[reorient]"
) {
    const auto source = make_slab();

    const auto copy = vw::content::reoriented(source.read(), vw::content::voxel_orientation{});

    REQUIRE(copy);
    REQUIRE(same_volume(copy->read(), source.read()));
}

TEST_CASE(
    "a mirror moves every voxel to the opposite side of its axis", "[reorient]"
) {
    const auto source = make_slab();

    const auto mirror = vw::content::reoriented(
        source.read(), vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );

    REQUIRE(mirror->read().size() == slab_size);
    REQUIRE(mirror->read().voxel_at({2, 2, 3}).color == color_ids::gray[8]);
    REQUIRE(mirror->read().voxel_at({3, 0, 0}).color == color_ids::gray[14]);
    REQUIRE(mirror->read().voxel_at({0, 4, 5}).color == color_ids::gray[4]);
    REQUIRE(mirror->read().voxel_at({1, 0, 4}).color == color_ids::gray[18]);
    REQUIRE(solid_count(mirror->read()) == 4);
}

TEST_CASE(
    "a mirror reflects the pivot along with the voxels", "[reorient]"
) {
    const auto source = make_slab();

    const auto along_x = vw::content::reoriented(
        source.read(), vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    const auto along_z = vw::content::reoriented(
        source.read(), vw::content::mirrored_orientation(vw::content::voxel_axis::z)
    );

    REQUIRE(along_x->read().pivot() == vec3f{2.5f, 2.f, 0.5f});
    REQUIRE(along_z->read().pivot() == vec3f{1.5f, 2.f, 5.5f});
}

TEST_CASE(
    "mirroring twice along one axis restores the volume", "[reorient]"
) {
    const auto source = make_slab();

    for (const auto axis : all_axes) {
        const auto how   = vw::content::mirrored_orientation(axis);
        const auto once  = vw::content::reoriented(source.read(), how);
        const auto twice = vw::content::reoriented(once->read(), how);

        REQUIRE(!same_volume(once->read(), source.read()));
        REQUIRE(same_volume(twice->read(), source.read()));
    }
}

TEST_CASE(
    "a quarter turn swaps the two sizes across its axis", "[reorient]"
) {
    const auto source = make_slab();

    const auto about_x = vw::content::reoriented(
        source.read(), vw::content::rotated_orientation(vw::content::voxel_axis::x, 1)
    );
    const auto about_y = vw::content::reoriented(
        source.read(), vw::content::rotated_orientation(vw::content::voxel_axis::y, 1)
    );
    const auto about_z = vw::content::reoriented(
        source.read(), vw::content::rotated_orientation(vw::content::voxel_axis::z, 1)
    );

    REQUIRE(about_x->read().size() == vec3i{4, 6, 5});
    REQUIRE(about_y->read().size() == vec3i{6, 5, 4});
    REQUIRE(about_z->read().size() == vec3i{5, 4, 6});
}

TEST_CASE(
    "a quarter turn about y carries x onto minus z and z onto x", "[reorient]"
) {
    const auto source = make_slab();

    const auto turned = vw::content::reoriented(
        source.read(), vw::content::rotated_orientation(vw::content::voxel_axis::y, 1)
    );

    REQUIRE(turned->read().voxel_at({3, 2, 2}).color == color_ids::gray[8]);
    REQUIRE(turned->read().voxel_at({0, 0, 3}).color == color_ids::gray[14]);
    REQUIRE(turned->read().voxel_at({5, 4, 0}).color == color_ids::gray[4]);
    REQUIRE(turned->read().voxel_at({4, 0, 1}).color == color_ids::gray[18]);
    REQUIRE(solid_count(turned->read()) == 4);
    REQUIRE(turned->read().pivot() == vec3f{0.5f, 2.f, 2.5f});
}

TEST_CASE(
    "four quarter turns about any axis restore the volume", "[reorient]"
) {
    const auto source = make_slab();

    for (const auto axis : all_axes) {
        const auto how = vw::content::rotated_orientation(axis, 1);

        auto current = vw::content::reoriented(source.read(), how);
        REQUIRE(!same_volume(current->read(), source.read()));

        for (int32 turn = 1; turn < 4; ++turn) {
            current = vw::content::reoriented(current->read(), how);
        }

        REQUIRE(same_volume(current->read(), source.read()));
    }
}

TEST_CASE(
    "a backward quarter turn undoes a forward one", "[reorient]"
) {
    const auto source = make_slab();

    for (const auto axis : all_axes) {
        const auto forward =
            vw::content::reoriented(source.read(), vw::content::rotated_orientation(axis, 1));
        const auto back =
            vw::content::reoriented(forward->read(), vw::content::rotated_orientation(axis, -1));

        REQUIRE(same_volume(back->read(), source.read()));
    }
}

TEST_CASE(
    "quarter turns wrap around a full turn", "[reorient]"
) {
    using vw::content::rotated_orientation;
    using vw::content::voxel_axis;

    REQUIRE(rotated_orientation(voxel_axis::y, 4) == vw::content::voxel_orientation{});
    REQUIRE(rotated_orientation(voxel_axis::y, 5) == rotated_orientation(voxel_axis::y, 1));
    REQUIRE(rotated_orientation(voxel_axis::y, -1) == rotated_orientation(voxel_axis::y, 3));
    REQUIRE(rotated_orientation(voxel_axis::y, -6) == rotated_orientation(voxel_axis::y, 2));
}

TEST_CASE(
    "a half turn mirrors both axes across the turning one", "[reorient]"
) {
    const auto source = make_slab();

    const auto half = vw::content::reoriented(
        source.read(), vw::content::rotated_orientation(vw::content::voxel_axis::y, 2)
    );

    const auto along_x = vw::content::reoriented(
        source.read(), vw::content::mirrored_orientation(vw::content::voxel_axis::x)
    );
    const auto along_both = vw::content::reoriented(
        along_x->read(), vw::content::mirrored_orientation(vw::content::voxel_axis::z)
    );

    REQUIRE(same_volume(half->read(), along_both->read()));
}

TEST_CASE(
    "reorienting leaves the source untouched", "[reorient]"
) {
    const auto source = make_slab();
    const auto before = source.read().pivot();

    const auto turned = vw::content::reoriented(
        source.read(), vw::content::rotated_orientation(vw::content::voxel_axis::z, 1)
    );

    REQUIRE(source.read().pivot() == before);
    REQUIRE(turned->read().pivot() != before);
    REQUIRE(source.read().voxel_at({1, 2, 3}).color == color_ids::gray[8]);
}
