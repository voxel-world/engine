#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr vec3i slab_size{4, 5, 6};

constexpr std::array all_axes{
    vw::content::voxel_axis::x, vw::content::voxel_axis::y, vw::content::voxel_axis::z
};

auto make_slab(
    vw::content::model_registry& registry
) -> std::shared_ptr<vw::content::model> {
    auto m = registry.create_unnamed(slab_size);
    {
        vw::content::model_writer writer{*m};
        writer.set(1, 2, 3, color_ids::gray[8]);
        writer.set(0, 0, 0, color_ids::gray[14]);
        writer.set(3, 4, 5, color_ids::gray[4]);
        writer.set(2, 0, 4, color_ids::gray[18]);
    }
    m->set_pivot(vec3f{1.5f, 2.f, 0.5f});
    return m;
}

auto same_volume(
    const vw::content::model& left, const vw::content::model& right
) -> bool {
    if (left.size() != right.size() || left.pivot() != right.pivot()) {
        return false;
    }

    const auto size = left.size();
    for (int32 x = 0; x < size.x; ++x) {
        for (int32 y = 0; y < size.y; ++y) {
            for (int32 z = 0; z < size.z; ++z) {
                if (left.get_color(x, y, z) != right.get_color(x, y, z)) {
                    return false;
                }
            }
        }
    }

    return true;
}

auto solid_count(
    const vw::content::model& m
) -> int32 {
    int32 count     = 0;
    const auto size = m.size();
    for (int32 x = 0; x < size.x; ++x) {
        for (int32 y = 0; y < size.y; ++y) {
            for (int32 z = 0; z < size.z; ++z) {
                count += m.is_empty(x, y, z) ? 0 : 1;
            }
        }
    }
    return count;
}

}  // namespace

TEST_CASE(
    "the default orientation copies the volume as it is", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    const auto copy = vw::content::reoriented(*source, vw::content::voxel_orientation{}, registry);

    REQUIRE(copy != nullptr);
    REQUIRE(copy != source);
    REQUIRE(same_volume(*copy, *source));
}

TEST_CASE(
    "a mirror moves every voxel to the opposite side of its axis", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    const auto mirror = vw::content::reoriented(
        *source, vw::content::mirrored_orientation(vw::content::voxel_axis::x), registry
    );

    REQUIRE(mirror->size() == slab_size);
    REQUIRE(mirror->get_color(2, 2, 3) == color_ids::gray[8]);
    REQUIRE(mirror->get_color(3, 0, 0) == color_ids::gray[14]);
    REQUIRE(mirror->get_color(0, 4, 5) == color_ids::gray[4]);
    REQUIRE(mirror->get_color(1, 0, 4) == color_ids::gray[18]);
    REQUIRE(solid_count(*mirror) == 4);
}

TEST_CASE(
    "a mirror reflects the pivot along with the voxels", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    const auto along_x = vw::content::reoriented(
        *source, vw::content::mirrored_orientation(vw::content::voxel_axis::x), registry
    );
    const auto along_z = vw::content::reoriented(
        *source, vw::content::mirrored_orientation(vw::content::voxel_axis::z), registry
    );

    REQUIRE(along_x->pivot() == vec3f{2.5f, 2.f, 0.5f});
    REQUIRE(along_z->pivot() == vec3f{1.5f, 2.f, 5.5f});
}

TEST_CASE(
    "mirroring twice along one axis restores the volume", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    for (const auto axis : all_axes) {
        const auto how   = vw::content::mirrored_orientation(axis);
        const auto once  = vw::content::reoriented(*source, how, registry);
        const auto twice = vw::content::reoriented(*once, how, registry);

        REQUIRE(!same_volume(*once, *source));
        REQUIRE(same_volume(*twice, *source));
    }
}

TEST_CASE(
    "a quarter turn swaps the two sizes across its axis", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    const auto about_x = vw::content::reoriented(
        *source, vw::content::rotated_orientation(vw::content::voxel_axis::x, 1), registry
    );
    const auto about_y = vw::content::reoriented(
        *source, vw::content::rotated_orientation(vw::content::voxel_axis::y, 1), registry
    );
    const auto about_z = vw::content::reoriented(
        *source, vw::content::rotated_orientation(vw::content::voxel_axis::z, 1), registry
    );

    REQUIRE(about_x->size() == vec3i{4, 6, 5});
    REQUIRE(about_y->size() == vec3i{6, 5, 4});
    REQUIRE(about_z->size() == vec3i{5, 4, 6});
}

TEST_CASE(
    "a quarter turn about y carries x onto minus z and z onto x", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    const auto turned = vw::content::reoriented(
        *source, vw::content::rotated_orientation(vw::content::voxel_axis::y, 1), registry
    );

    REQUIRE(turned->get_color(3, 2, 2) == color_ids::gray[8]);
    REQUIRE(turned->get_color(0, 0, 3) == color_ids::gray[14]);
    REQUIRE(turned->get_color(5, 4, 0) == color_ids::gray[4]);
    REQUIRE(turned->get_color(4, 0, 1) == color_ids::gray[18]);
    REQUIRE(solid_count(*turned) == 4);
    REQUIRE(turned->pivot() == vec3f{0.5f, 2.f, 2.5f});
}

TEST_CASE(
    "four quarter turns about any axis restore the volume", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    for (const auto axis : all_axes) {
        const auto how = vw::content::rotated_orientation(axis, 1);

        auto current = vw::content::reoriented(*source, how, registry);
        REQUIRE(!same_volume(*current, *source));

        for (int32 turn = 1; turn < 4; ++turn) {
            current = vw::content::reoriented(*current, how, registry);
        }

        REQUIRE(same_volume(*current, *source));
    }
}

TEST_CASE(
    "a backward quarter turn undoes a forward one", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    for (const auto axis : all_axes) {
        const auto forward =
            vw::content::reoriented(*source, vw::content::rotated_orientation(axis, 1), registry);
        const auto back =
            vw::content::reoriented(*forward, vw::content::rotated_orientation(axis, -1), registry);

        REQUIRE(same_volume(*back, *source));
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
    vw::content::model_registry registry;
    const auto source = make_slab(registry);

    const auto half = vw::content::reoriented(
        *source, vw::content::rotated_orientation(vw::content::voxel_axis::y, 2), registry
    );

    const auto along_x = vw::content::reoriented(
        *source, vw::content::mirrored_orientation(vw::content::voxel_axis::x), registry
    );
    const auto along_both = vw::content::reoriented(
        *along_x, vw::content::mirrored_orientation(vw::content::voxel_axis::z), registry
    );

    REQUIRE(same_volume(*half, *along_both));
}

TEST_CASE(
    "reorienting leaves the source untouched", "[reorient]"
) {
    vw::content::model_registry registry;
    const auto source = make_slab(registry);
    const auto before = source->get_identity();

    const auto turned = vw::content::reoriented(
        *source, vw::content::rotated_orientation(vw::content::voxel_axis::z, 1), registry
    );

    REQUIRE(source->get_identity() == before);
    REQUIRE(turned->get_identity() != before);
    REQUIRE(source->get_color(1, 2, 3) == color_ids::gray[8]);
}
