#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

namespace {

constexpr int32 side      = gfx::emitter_chunk_side;
constexpr float32 falloff = 4.0F;

constexpr material_id rock{1};
constexpr material_id lamp{4};
constexpr material_id ember{5};

auto emission_table() -> material_levels {
    material_levels emission{};
    emission[lamp.value]  = 255;
    emission[ember.value] = 120;
    return emission;
}

auto all_pages() -> gfx::emitter_page_mask {
    gfx::emitter_page_mask pages;
    pages.set();
    return pages;
}

struct scene {
    std::vector<uint32> roots = std::vector<uint32>(gfx::light_tree_table_cells, 0);
    std::vector<gfx::gpu_emitter_node> nodes;
    std::vector<uint32> faces;
    std::vector<std::pair<vec3i, std::vector<uint32>>> chunk_faces;

    auto add(
        vec3i chunk, vw::content::model_draft& model
    ) -> void {
        gfx::emitter_tree tree;
        static_cast<void>(tree.rebuild(model.read(), emission_table(), {}, all_pages()));
        if (tree.empty()) {
            return;
        }

        gfx::emitter_tree_layout layout;
        const auto node_base = static_cast<uint32>(nodes.size());
        gfx::flatten_emitter_tree(
            tree, chunk, falloff, node_base, static_cast<uint32>(faces.size()), layout
        );
        CHECK(layout.nodes.size() == gfx::emitter_tree_node_count(tree));
        CHECK(layout.faces.size() == tree.face_count());

        nodes.insert(nodes.end(), layout.nodes.begin(), layout.nodes.end());
        faces.insert(faces.end(), layout.faces.begin(), layout.faces.end());
        roots[gfx::light_tree_cell(chunk)] = node_base + 1;
        chunk_faces.emplace_back(chunk, layout.faces);
    }

    [[nodiscard]] auto view() const -> gfx::light_tree_view {
        return {.eye_chunk = {}, .radius = 4, .roots = roots, .nodes = nodes, .faces = faces};
    }

    [[nodiscard]] auto brute(
        const gfx::light_receiver& receiver
    ) const -> std::pair<float32, uint32> {
        float32 total = 0.0F;
        uint32 lit    = 0;
        for (const auto& [chunk, packed] : chunk_faces) {
            for (const uint32 face : packed) {
                const float32 light = gfx::emitter_face_light(
                    gfx::unpack_emitter_face(face), chunk, receiver, falloff
                );
                total += light;
                lit += light > 0.0F ? 1U : 0U;
            }
        }
        return {total, lit};
    }
};

auto lit_room() -> scene {
    auto home = vw::content::model_draft::create({side, side, side});
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            home->set_voxel({x, 0, z}, voxel{color_ids::red[8], rock}).value();
        }
    }
    for (int32 z = 20; z < 24; ++z) {
        for (int32 x = 20; x < 26; ++x) {
            home->set_voxel({x, 0, z}, voxel{color_ids::amber[8], lamp}).value();
        }
    }
    for (int32 y = 1; y < 12; ++y) {
        for (int32 z = 0; z < side; ++z) {
            home->set_voxel({40, y, z}, voxel{color_ids::red[8], rock}).value();
        }
    }
    home->set_voxel({40, 6, 30}, voxel{color_ids::amber[8], lamp}).value();
    home->set_voxel({10, 8, 50}, voxel{color_ids::amber[8], ember}).value();
    home->set_voxel({60, 3, 12}, voxel{color_ids::amber[8], lamp}).value();

    auto beside = vw::content::model_draft::create({side, side, side});
    beside->set_voxel({2, 4, 12}, voxel{color_ids::amber[8], lamp}).value();
    beside->set_voxel({5, 9, 40}, voxel{color_ids::amber[8], ember}).value();

    scene lit;
    lit.add({0, 0, 0}, *home);
    lit.add({1, 0, 0}, *beside);
    return lit;
}

}  // namespace

TEST_CASE(
    "the range allocator reuses freed ranges of the same size", "[lights][emitters]"
) {
    gfx::emitter_range_allocator ranges;

    CHECK(gfx::emitter_range_allocator::capacity_for(1) == 2);
    CHECK(gfx::emitter_range_allocator::capacity_for(3) == 4);
    CHECK(gfx::emitter_range_allocator::capacity_for(300) == 512);
    CHECK(ranges.take(0) == gfx::emitter_range{});

    const gfx::emitter_range first  = ranges.take(5);
    const gfx::emitter_range second = ranges.take(100);
    CHECK(first == gfx::emitter_range{.offset = 0, .capacity = 8});
    CHECK(second == gfx::emitter_range{.offset = 8, .capacity = 128});

    ranges.give_back(first);
    CHECK(ranges.take(7) == first);
    CHECK(ranges.take(8).offset == 136);
    CHECK(ranges.take(1U << 20U).capacity == 1U << 20U);
}

TEST_CASE(
    "a flattened tree keeps children together and leaves on their faces", "[lights][tree]"
) {
    const scene lit                 = lit_room();
    const gfx::light_tree_view view = lit.view();

    const std::optional<uint32> root = gfx::light_tree_root(view, {0, 0, 0});
    REQUIRE(root.has_value());
    CHECK(*root == 0);
    CHECK_FALSE(gfx::light_tree_root(view, {0, 1, 0}).has_value());
    CHECK_FALSE(gfx::light_tree_root(view, {9, 0, 0}).has_value());

    uint32 faces = 0;
    std::vector<uint32> stack{*root};
    while (!stack.empty()) {
        const gfx::gpu_emitter_node& node = view.nodes[stack.back()];
        stack.pop_back();
        const uint32 count = node.count & gfx::emitter_node_count_mask;
        REQUIRE(count > 0);
        if ((node.count & gfx::emitter_node_leaf) != 0) {
            CHECK(count == node.faces);
            faces += count;
            continue;
        }
        REQUIRE(count <= 8);
        uint32 below = 0;
        for (uint32 child = 0; child < count; ++child) {
            const gfx::gpu_emitter_node& inside = view.nodes[node.first + child];
            CHECK(inside.low.x >= node.low.x);
            CHECK(inside.high.y <= node.high.y);
            below += inside.faces;
            stack.push_back(node.first + child);
        }
        CHECK(below == node.faces);
    }
    CHECK(faces == lit.chunk_faces[0].second.size());
}

TEST_CASE(
    "the toroidal table wraps negative chunks", "[lights][tree]"
) {
    CHECK(gfx::light_tree_cell({0, 0, 0}) == 0);
    CHECK(gfx::light_tree_cell({-1, 0, 0}) == 15);
    CHECK(gfx::light_tree_cell({16, 0, 0}) == 0);
    CHECK(gfx::light_tree_cell({0, 1, 0}) == 16);
    CHECK(gfx::light_tree_cell({0, 0, -1}) == 15 * 256);
}

TEST_CASE(
    "a face lights only what is in front of it and within reach", "[lights][tree]"
) {
    const gfx::emitter_face up{
        .cell = {4, 0, 4}, .facing = spatial::cube::face::pos_y, .level = 255
    };
    const vec3f down{0.0F, -1.0F, 0.0F};

    CHECK(
        gfx::emitter_face_light(up, {}, gfx::light_receiver_at({4.5F, 5.0F, 4.5F}, down), falloff) >
        0.0F
    );
    CHECK(
        gfx::emitter_face_light(
            up, {}, gfx::light_receiver_at({4.5F, 0.5F, 9.5F}, down), falloff
        ) == 0.0F
    );
    CHECK(
        gfx::emitter_face_light(
            up, {}, gfx::light_receiver_at({4.5F, 5.0F, 4.5F}, -down), falloff
        ) == 0.0F
    );
    CHECK(
        gfx::emitter_face_light(
            up, {}, gfx::light_receiver_at({4.5F, 70.0F, 4.5F}, down), falloff
        ) == 0.0F
    );

    const float32 near =
        gfx::emitter_face_light(up, {}, gfx::light_receiver_at({4.5F, 4.0F, 4.5F}, down), falloff);
    const float32 far =
        gfx::emitter_face_light(up, {}, gfx::light_receiver_at({4.5F, 9.0F, 4.5F}, down), falloff);
    CHECK(near > far);
}

TEST_CASE(
    "pruning by importance keeps every lit face", "[lights][tree]"
) {
    const scene lit                 = lit_room();
    const gfx::light_tree_view view = lit.view();

    gfx::light_random random{.state = 7};
    for (int32 trial = 0; trial < 400; ++trial) {
        const vec3f point{
            (random.next() * 120.0F) - 8.0F, 1.0F + (random.next() * 30.0F), random.next() * 64.0F
        };
        const vec3f normal = math::normalize(
            vec3f{random.next() - 0.5F, random.next() - 0.5F, random.next() - 0.5F}
        );
        const gfx::light_receiver receiver = gfx::light_receiver_at(point, normal);
        const float32 exact                = gfx::light_tree_exact(view, receiver, falloff);
        CHECK(exact == Approx(lit.brute(receiver).first).margin(1.0e-6F));

        const vec3f page =
            vec3f{
                std::floor(point.x / 8.0F), std::floor(point.y / 8.0F), std::floor(point.z / 8.0F)
            } *
            8.0F;
        const gfx::light_receiver region =
            gfx::light_receiver_over(page, page + vec3f{8.0F, 8.0F, 8.0F});
        CHECK(
            gfx::light_tree_exact(view, region, falloff) ==
            Approx(lit.brute(region).first).margin(1.0e-6F)
        );
    }
}

TEST_CASE(
    "sampling the tree is unbiased and its pdf counts the lit faces", "[lights][tree]"
) {
    const scene lit                 = lit_room();
    const gfx::light_tree_view view = lit.view();

    const std::array receivers{
        gfx::light_receiver_at({23.0F, 1.01F, 18.0F}, {0.0F, 1.0F, 0.0F}),
        gfx::light_receiver_at({30.0F, 6.0F, 22.0F}, {-1.0F, 0.0F, 0.0F}),
        gfx::light_receiver_at({39.99F, 5.0F, 28.0F}, {-1.0F, 0.0F, 0.0F}),
        gfx::light_receiver_at({50.0F, 1.01F, 30.0F}, {0.0F, 1.0F, 0.0F}),
        gfx::light_receiver_at({62.0F, 10.0F, 20.0F}, math::normalize(vec3f{1.0F, -1.0F, 0.5F})),
        gfx::light_receiver_over({16.0F, 0.0F, 16.0F}, {24.0F, 8.0F, 24.0F}),
        gfx::light_receiver_over({56.0F, 8.0F, 8.0F}, {64.0F, 16.0F, 16.0F}),
    };

    constexpr int32 draws = 200000;
    for (const gfx::light_receiver& receiver : receivers) {
        const auto [exact, lit_faces] = lit.brute(receiver);
        REQUIRE(exact > 0.0F);

        gfx::light_random random{.state = gfx::light_random_seed(1, 2, 3)};
        float64 estimate = 0.0;
        float64 count    = 0.0;
        for (int32 draw = 0; draw < draws; ++draw) {
            const auto picked = gfx::sample_light_tree(view, receiver, falloff, random);
            if (!picked.has_value()) {
                continue;
            }
            REQUIRE(picked->pdf > 0.0F);
            REQUIRE(picked->pdf <= 1.0F + 1.0e-5F);
            estimate += picked->light / picked->pdf;
            count += 1.0 / picked->pdf;
        }

        CHECK(estimate / draws == Approx(exact).epsilon(0.03));
        CHECK(count / draws == Approx(static_cast<float64>(lit_faces)).epsilon(0.03));
    }
}

TEST_CASE(
    "a page receives every face that lights any point inside it", "[lights][tree]"
) {
    const scene lit                 = lit_room();
    const gfx::light_tree_view view = lit.view();

    gfx::light_random random{.state = 11};
    for (int32 trial = 0; trial < 200; ++trial) {
        const vec3f page{
            std::floor(random.next() * 14.0F) * 8.0F,
            std::floor(random.next() * 3.0F) * 8.0F,
            std::floor(random.next() * 8.0F) * 8.0F,
        };
        const gfx::light_receiver region =
            gfx::light_receiver_over(page, page + vec3f{8.0F, 8.0F, 8.0F});

        for (int32 probe = 0; probe < 20; ++probe) {
            const vec3f point  = page + vec3f{random.next(), random.next(), random.next()} * 8.0F;
            const vec3f normal = math::normalize(
                vec3f{random.next() - 0.5F, random.next() - 0.5F, random.next() - 0.5F}
            );
            const gfx::light_receiver receiver = gfx::light_receiver_at(point, normal);

            for (const auto& [chunk, packed] : lit.chunk_faces) {
                for (const uint32 face : packed) {
                    const gfx::emitter_face unpacked = gfx::unpack_emitter_face(face);
                    if (gfx::emitter_face_light(unpacked, chunk, receiver, falloff) > 0.0F) {
                        REQUIRE(gfx::emitter_face_light(unpacked, chunk, region, falloff) > 0.0F);
                    }
                }
            }
            for (const gfx::gpu_emitter_node& node : view.nodes) {
                if (gfx::emitter_node_importance(node, receiver) > 0.0F) {
                    REQUIRE(gfx::emitter_node_importance(node, region) > 0.0F);
                }
            }
        }
    }
}

TEST_CASE(
    "draws made for a page estimate the light at every point inside it", "[lights][tree]"
) {
    const scene lit                 = lit_room();
    const gfx::light_tree_view view = lit.view();

    const std::array pages{
        vec3f{16.0F, 0.0F, 16.0F},
        vec3f{24.0F, 0.0F, 24.0F},
        vec3f{56.0F, 8.0F, 8.0F},
    };

    constexpr int32 draws = 200000;
    gfx::light_random probe{.state = 5};
    for (const vec3f& page : pages) {
        const gfx::light_receiver region =
            gfx::light_receiver_over(page, page + vec3f{8.0F, 8.0F, 8.0F});

        for (int32 trial = 0; trial < 3; ++trial) {
            const vec3f point = page + vec3f{probe.next(), 0.02F, probe.next()} * 8.0F;
            const gfx::light_receiver receiver =
                gfx::light_receiver_at(point, vec3f{0.0F, 1.0F, 0.0F});
            const float32 exact = lit.brute(receiver).first;
            if (exact <= 0.0F) {
                continue;
            }

            gfx::light_random random{.state = gfx::light_random_seed(7, 8, trial)};
            float64 estimate = 0.0;
            for (int32 draw = 0; draw < draws; ++draw) {
                const auto picked = gfx::sample_light_tree(view, region, falloff, random);
                if (!picked.has_value()) {
                    continue;
                }
                const float32 light = gfx::emitter_face_light(
                    gfx::unpack_emitter_face(view.faces[picked->face]),
                    picked->chunk,
                    receiver,
                    falloff
                );
                estimate += light / picked->pdf;
            }
            CHECK(estimate / draws == Approx(exact).epsilon(0.05));
        }
    }
}
