#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

namespace {

constexpr vec4f plain_grid{0.0F, 0.0F, 0.0F, 1.0F};

class volume_words {
public:
    auto add(
        vec3i size
    ) -> gfx::instance_corners {
        const uint32 offset = static_cast<uint32>(words_.size());
        sizes_.push_back({size, offset});
        words_.resize(words_.size() + (::vw::content::bit_row_words(size.x) * size.y * size.z), 0U);
        const vec4<uint32> packed = gfx::pack_model_volume(size, offset);
        return {
            .packed_size = static_cast<float32>(packed.x),
            .word_offset = static_cast<float32>(offset),
        };
    }

    auto fill(
        std::size_t volume, vec3i cell
    ) -> void {
        const auto [size, offset] = sizes_[volume];
        const uint32 row_words    = ::vw::content::bit_row_words(size.x);
        const auto row = static_cast<std::size_t>(cell.y + (size.y * cell.z)) * row_words;
        words_[offset + row + (static_cast<uint32>(cell.x) >> 5U)] |=
            1U << (static_cast<uint32>(cell.x) & 31U);
    }

    [[nodiscard]] auto words() const -> std::span<const uint32> {
        return words_;
    }

private:
    std::vector<std::pair<vec3i, uint32>> sizes_;
    std::vector<uint32> words_;
};

auto entry_of(
    const mat4f& transform, gfx::instance_corners corners, vec4f grid = plain_grid
) -> gfx::model_ray_entry {
    const auto entry = gfx::model_ray_entry_of({.transform = transform, .corners = corners}, grid);
    REQUIRE(entry.has_value());
    return *entry;
}

auto hit_of(
    const volume_words& volumes, const gfx::model_ray_entry& entry, vec3f origin, vec3f direction
) -> std::optional<float32> {
    return gfx::trace_model_volume(volumes.words(), entry.ray, origin, direction, 1000.0F);
}

auto check_cell_tree(
    std::span<const gfx::gpu_model_node> nodes,
    uint32 root,
    std::span<const vec3f> centers,
    uint32 depth
) -> void {
    REQUIRE_FALSE(centers.empty());
    REQUIRE(nodes.size() == root + 2 * centers.size() - 1);
    std::vector<vec3f> missing(centers.begin(), centers.end());
    const auto visit = [&](const auto& self, uint32 at, uint32 skip) -> uint32 {
        const auto& node = nodes[at];
        REQUIRE((node.count >> 8U) == skip);
        if ((node.count & 255U) != 0) {
            REQUIRE((node.count & 255U) == 1);
            REQUIRE(node.first == 0xFFFFFFFFU);
            const auto found = std::ranges::find(missing, node.low + vec3f{0.5F});
            REQUIRE(found != missing.end());
            CHECK(node.high == *found + vec3f{0.5F});
            missing.erase(found);
            return 1;
        }
        REQUIRE(node.first > at);
        REQUIRE(node.first < nodes.size() - 1);
        const auto& left  = nodes[node.first];
        const auto& right = nodes[node.first + 1];
        CHECK(node.low == math::min(left.low, right.low));
        CHECK(node.high == math::max(left.high, right.high));
        const uint32 a = self(self, node.first, node.first + 1);
        const uint32 b = self(self, node.first + 1, skip);
        return 1 + std::max(a, b);
    };
    const auto measured = visit(visit, root, 0xFFFFFFU);
    CHECK(measured == depth);
    CHECK(missing.empty());
}

}  // namespace

TEST_CASE(
    "a model volume packs its size and word offset the way the shader unpacks it", "[model_rays]"
) {
    const vec4<uint32> packed = gfx::pack_model_volume({3, 128, 77}, 4096);
    CHECK(packed.y == 4096);
    CHECK(gfx::model_volume_size(packed) == vec3i{3, 128, 77});
}

TEST_CASE(
    "a moving cube blocks sky and local lights only at its interpolated position",
    "[model_rays][cells]"
) {
    constexpr vec4f grid{128.0F, 0.0F, -128.0F, 0.5F};
    const std::array centers{vec3f{129.0F, 4.5F, -127.0F}};
    gfx::cell_ray_tree tree;
    gfx::model_ray_scene scene;
    REQUIRE(gfx::build_model_ray_scene({}, scene) == 0);
    REQUIRE(tree.append(centers, grid, {}, scene) == 1);
    REQUIRE(scene.nodes.size() == 1);
    CHECK(scene.models.empty());
    CHECK(scene.boxes.empty());
    const auto& grain = scene.nodes.front();
    CHECK(grain.low == vec3f{0.0F, 1.75F, 0.0F});
    CHECK(grain.high == vec3f{1.0F, 2.75F, 1.0F});
    CHECK(grain.first == 0xFFFFFFFFU);
    CHECK(grain.count == 0xFFFFFF01U);
    const auto sky = gfx::trace_model_scene(scene, {}, {0.5F, 0.0F, 0.5F}, {0, 1, 0}, 6.0F);
    REQUIRE(sky);
    CHECK(*sky == Approx(1.75F));
    CHECK_FALSE(gfx::trace_model_scene(scene, {}, {0.5F, 0, 0.5F}, {0, 1, 0}, 1.7F));
    gfx::model_ray_light_lists lists;
    const std::array lights{gfx::model_ray_light{.centre = {2, 2, 0.5F}, .radius = 5.0F}};
    gfx::build_model_ray_light_lists(scene, lights, lists);
    REQUIRE(lists.spans.size() == 1);
    CHECK(lists.spans.front() == vec2<uint32>{0, 1});
    REQUIRE(lists.boxes.size() == 1);
    CHECK(lists.boxes.front().first == 0xFFFFFFFFU);
    CHECK(lists.boxes.front().count == 0xFFFFFF01U);
    CHECK(lists.boxes.front().low == grain.low);
    CHECK(lists.boxes.front().high == grain.high);
    CHECK(gfx::trace_model_light_list(scene, lists, {}, 0, {-1, 2.5F, 0.5F}, {1, 0, 0}, 3));
    CHECK_FALSE(gfx::trace_model_light_list(scene, lists, {}, 0, {-1, 1.5F, 0.5F}, {1, 0, 0}, 3));
    CHECK_FALSE(gfx::trace_model_light_list(scene, lists, {}, 0, {-1, 2.8F, 0.5F}, {1, 0, 0}, 3));
}

TEST_CASE(
    "every model tree exit reaches the moving cubes even when a light skips its own model",
    "[model_rays][cells]"
) {
    volume_words volumes;
    const auto corners = volumes.add({1, 1, 1});
    volumes.fill(0, {0, 0, 0});
    std::array entries{
        entry_of(math::translation_matrix({4, 0, 0}), corners),
        entry_of(math::translation_matrix({8, 0, 0}), corners),
        entry_of(math::translation_matrix({12, 0, 0}), corners),
    };
    entries.front().ray.volume.z = 7;
    gfx::model_ray_scene scene;
    REQUIRE(gfx::build_model_ray_scene(entries, scene) > 1);
    const auto before = scene;
    const auto root   = static_cast<uint32>(before.nodes.size());
    const std::array centers{vec3f{1.5F, 0.5F, 0.5F}, vec3f{2.5F, -2.5F, 0.5F}};
    gfx::cell_ray_tree tree;
    REQUIRE(tree.append(centers, plain_grid, {}, scene) == 2);
    REQUIRE(scene.models.size() == before.models.size());
    REQUIRE(scene.boxes.size() == before.boxes.size());
    for (std::size_t i = 0; i < before.models.size(); ++i) {
        CHECK(scene.models[i].volume == before.models[i].volume);
        CHECK(scene.models[i].to_model == before.models[i].to_model);
        CHECK(scene.boxes[i].first == before.boxes[i].first);
        CHECK(scene.boxes[i].count == before.boxes[i].count);
        CHECK(scene.boxes[i].low == before.boxes[i].low);
        CHECK(scene.boxes[i].high == before.boxes[i].high);
    }
    check_cell_tree(scene.nodes, root, centers, 2);
    for (uint32 i = 0; i < root; ++i) {
        const auto& node = scene.nodes[i];
        const auto& old  = before.nodes[i];
        const auto skip  = old.count >> 8U;
        CHECK(node.first == old.first);
        CHECK(node.low == old.low);
        CHECK(node.high == old.high);
        CHECK((node.count & 255U) == (old.count & 255U));
        REQUIRE((node.count >> 8U) == (skip == 0xFFFFFFU ? root : skip));
    }

    const auto sky = [&](vec3f from, vec3f direction) -> std::optional<float32> {
        return gfx::trace_model_scene(scene, volumes.words(), from, direction, 16.0F);
    };
    const auto nearer_cell    = sky({0, 0.5F, 0.5F}, {1, 0, 0});
    const auto nearer_model   = sky({7, 0.5F, 0.5F}, {-1, 0, 0});
    const auto outside_models = sky({0, -2.5F, 0.5F}, {1, 0, 0});
    REQUIRE(nearer_cell);
    REQUIRE(nearer_model);
    REQUIRE(outside_models);
    CHECK(*nearer_cell == Approx(1));
    CHECK(*nearer_model == Approx(2));
    CHECK(*outside_models == Approx(2));
    CHECK_FALSE(sky({0, -1, 0.5F}, {1, 0, 0}));

    const std::array lights{
        gfx::model_ray_light{.centre = {3, 0.5F, 0.5F}, .radius = 3.25F},
        gfx::model_ray_light{.centre = {2.75F, 0.5F, 0.5F}, .radius = 0.8F},
        gfx::model_ray_light{.centre = {3, 0.5F, 0.5F}, .radius = 3.25F, .skip_model = 7},
    };
    gfx::model_ray_light_lists lists;
    gfx::build_model_ray_light_lists(scene, lights, lists);
    REQUIRE(lists.spans.size() == lights.size());
    REQUIRE(lists.spans[0] == vec2<uint32>{0, 5});
    REQUIRE(lists.spans[1] == vec2<uint32>{5, 1});
    REQUIRE(lists.spans[2] == vec2<uint32>{6, 3});
    check_cell_tree(lists.boxes, lists.spans[2].x, centers, 2);
    CHECK(lists.boxes[5].first == 0xFFFFFFFFU);
    CHECK(lists.boxes[5].low == vec3f{1, 0, 0});
    for (const uint32 light : {0U, 2U}) {
        const auto blocked = [&](float32 x, float32 dx) -> bool {
            return gfx::trace_model_light_list(
                scene, lists, volumes.words(), light, {x, 0.5F, 0.5F}, {dx, 0, 0}, 3
            );
        };
        CHECK(blocked(0, 1));
        CHECK(blocked(6, -1) == (light == 0));
    }

    REQUIRE(gfx::build_model_ray_scene({}, scene) == 0);
    REQUIRE(tree.append(centers, plain_grid, {}, scene) == 2);
    check_cell_tree(scene.nodes, 0, centers, 2);
    REQUIRE(gfx::build_model_ray_scene(entries, scene) > 1);
    CHECK(tree.append({}, plain_grid, {}, scene) == 0);
    REQUIRE(scene.nodes.size() == before.nodes.size());
    for (uint32 i = 0; i < root; ++i) {
        REQUIRE(scene.nodes[i].count == before.nodes[i].count);
    }
    CHECK(sky({0, 0.5F, 0.5F}, {1, 0, 0}) == std::optional{4.0F});
}

TEST_CASE(
    "cell bounds follow interpolated centers across refits, replacements and empty frames",
    "[model_rays][cells]"
) {
    gfx::cell_ray_tree tree;
    gfx::model_ray_scene scene;
    const auto frame = [&](std::span<const vec3f> centers) -> void {
        REQUIRE(gfx::build_model_ray_scene({}, scene) == 0);
        const auto depth = tree.append(centers, plain_grid, {}, scene);
        check_cell_tree(scene.nodes, 0, centers, depth);
    };
    const auto cast = [&](float32 y) -> std::optional<float32> {
        return gfx::trace_model_scene(scene, {}, {0, y, 0.5F}, {1, 0, 0}, 16.0F);
    };
    std::array centers{
        vec3f{4.5F, 8.5F, 0.5F},
        vec3f{1.5F, 8.5F, 2.5F},
        vec3f{2.5F, 3.5F, 6.5F},
        vec3f{7.5F, 5.5F, -2.5F},
        vec3f{8.5F, 1.5F, 2.5F},
    };
    frame(centers);
    CHECK(cast(8.5F) == std::optional{4.0F});
    for (auto& center : centers) {
        center.y -= 1.25F;
    }
    centers[1].y += 0.5F;
    frame(centers);
    CHECK_FALSE(cast(8.5F));
    CHECK(cast(7.25F) == std::optional{4.0F});
    centers.front() = {12.5F, 2.25F, 0.5F};
    frame(centers);
    CHECK_FALSE(cast(7.25F));
    CHECK(cast(2.25F) == std::optional{12.0F});
    frame(std::span{centers}.subspan(1));
    CHECK_FALSE(cast(2.25F));

    REQUIRE(gfx::build_model_ray_scene({}, scene) == 0);
    CHECK(tree.append({}, plain_grid, {}, scene) == 0);
    CHECK(scene.nodes.empty());
    CHECK_FALSE(cast(2.25F));
    frame(centers);
    CHECK(cast(2.25F) == std::optional{12.0F});
}

TEST_CASE(
    "diagonal rays match a scan of cubes sharing a Morton code and a solid model across a refit",
    "[model_rays][cells]"
) {
    volume_words volumes;
    const auto corners = volumes.add({1, 1, 1});
    volumes.fill(0, {0, 0, 0});
    constexpr vec3f model{3.5F, 2.5F, 2.5F};
    std::array entries{entry_of(math::translation_matrix(model - vec3f{0.5F}), corners)};
    entries.front().ray.volume.z = 7;
    constexpr vec3f light{6.5F, 4.5F, 4.5F};
    const std::array lights{
        gfx::model_ray_light{.centre = light, .radius = 24},
        gfx::model_ray_light{.centre = light, .radius = 24, .skip_model = 7},
    };
    const vec3f start{0.5F, 0.5F, 0.5F};
    gfx::cell_ray_tree tree;
    gfx::model_ray_scene scene;
    gfx::model_ray_light_lists lists;
    for (const float32 drop : {0.0F, 2.5F}) {
        const auto lower = start - vec3f{0, drop, 0};
        const std::array centers{lower, lower + vec3f{0, 1, 0}, start + vec3f{1024, 0, 0}};
        REQUIRE(gfx::build_model_ray_scene(entries, scene) == 1);
        const auto depth = tree.append(centers, plain_grid, {512.5F, 0, 0}, scene);
        check_cell_tree(scene.nodes, 1, centers, depth);
        gfx::build_model_ray_light_lists(scene, lights, lists);
        for (const auto target : {centers[0], centers[1], start, model, vec3f{0.5F, 5.5F, -2.5F}}) {
            CAPTURE(drop, target.y, target.z);
            const auto from      = target - (light - target) * 0.5F;
            const auto reach     = math::length(light - from);
            const auto direction = (light - from) / reach;
            const auto hit       = [&](vec3f center) -> float32 {
                const auto a     = (center - vec3f{0.5F} - from) / direction;
                const auto b     = (center + vec3f{0.5F} - from) / direction;
                const auto lo    = math::min(a, b);
                const auto hi    = math::max(a, b);
                const auto enter = std::max({0.0F, lo.x, lo.y, lo.z});
                const auto leave = std::min({reach, hi.x, hi.y, hi.z});
                return enter <= leave ? enter : reach;
            };
            auto cell = reach;
            for (const auto center : centers) {
                cell = std::min(cell, hit(center));
            }
            const auto nearest = std::min(cell, hit(model));
            const auto sky = gfx::trace_model_scene(scene, volumes.words(), from, direction, reach);
            REQUIRE(sky.has_value() == (nearest < reach));
            if (sky) {
                CHECK(*sky == Approx(nearest));
            }
            for (const uint32 i : {0U, 1U}) {
                const auto blocked = gfx::trace_model_light_list(
                    scene, lists, volumes.words(), i, from, direction, reach
                );
                CHECK(blocked == ((i == 0 ? nearest : cell) < reach));
            }
        }
    }
}

TEST_CASE(
    "the cell tree clips cube bounds to the eye window in grid voxels", "[model_rays][cells]"
) {
    constexpr float32 reach = gfx::model_ray_set::reach_voxels;
    constexpr vec4f grid{128.0F, 0.0F, -128.0F, 0.5F};
    constexpr vec3f eye{2 * reach, 0, 0};
    const vec3f left{eye.x - reach - 0.5F, 0, 0};
    const vec3f right{eye.x + reach + 0.5F, 0, 0};
    const vec3f beyond{right.x + 0.25F, 2, 0};
    const auto world = [](vec3f point) -> vec3f { return vec3f{128, 0, -128} + point * 2.0F; };
    const std::array centers{
        world(left),
        world(right),
        world(beyond),
        world({left.x - 0.25F, 0, 0}),
        world({eye.x, -reach - 0.75F, 0}),
        world({eye.x, 0, reach + 0.75F}),
    };
    gfx::cell_ray_tree tree;
    gfx::model_ray_scene scene;
    REQUIRE(gfx::build_model_ray_scene({}, scene) == 0);
    REQUIRE(tree.append(centers, grid, eye, scene) == 2);
    check_cell_tree(scene.nodes, 0, std::array{left, right}, 2);
    REQUIRE(gfx::build_model_ray_scene({}, scene) == 0);
    REQUIRE(tree.append(centers, grid, eye + vec3f{1, 0, 0}, scene) == 2);
    check_cell_tree(scene.nodes, 0, std::array{right, beyond}, 2);
    REQUIRE(gfx::build_model_ray_scene({}, scene) == 0);
    CHECK(tree.append(centers, grid, -eye, scene) == 0);
    CHECK(scene.nodes.empty());
}

TEST_CASE(
    "a ray stops at the first solid cell of a shifted model", "[model_rays]"
) {
    volume_words volumes;
    const auto corners = volumes.add({4, 4, 4});
    volumes.fill(0, {2, 1, 1});

    const auto entry = entry_of(math::translation_matrix({10.0F, 0.0F, 0.0F}), corners);
    CHECK(entry.low == vec3f{10.0F, 0.0F, 0.0F});
    CHECK(entry.high == vec3f{14.0F, 4.0F, 4.0F});

    const auto hit = hit_of(volumes, entry, {0.0F, 1.5F, 1.5F}, {1.0F, 0.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(*hit == Approx(12.0F));

    CHECK_FALSE(hit_of(volumes, entry, {0.0F, 2.5F, 1.5F}, {1.0F, 0.0F, 0.0F}).has_value());
    CHECK_FALSE(hit_of(volumes, entry, {0.0F, 1.5F, 1.5F}, {-1.0F, 0.0F, 0.0F}).has_value());
    CHECK_FALSE(
        gfx::trace_model_volume(
            volumes.words(), entry.ray, {0.0F, 1.5F, 1.5F}, {1.0F, 0.0F, 0.0F}, 11.5F
        )
            .has_value()
    );
}

TEST_CASE(
    "distances stay in grid voxels when model voxels are smaller", "[model_rays]"
) {
    volume_words volumes;
    const auto corners = volumes.add({8, 8, 8});
    volumes.fill(0, {4, 4, 4});

    const mat4f transform =
        math::translation_matrix({5.0F, 0.0F, 0.0F}) * math::scale_matrix(vec3f{0.25F});
    const vec4f grid{0.0F, 0.0F, 0.0F, 2.0F};
    const auto entry = entry_of(transform, corners, grid);
    CHECK(entry.low.x == Approx(10.0F));
    CHECK(entry.high.x == Approx(14.0F));

    const auto hit = hit_of(volumes, entry, {0.0F, 2.25F, 2.25F}, {1.0F, 0.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(*hit == Approx(12.0F));
}

TEST_CASE(
    "a grid base and a turned model are honoured", "[model_rays]"
) {
    volume_words volumes;
    const auto corners = volumes.add({2, 1, 6});
    volumes.fill(0, {1, 0, 5});

    const mat4f transform = math::translation_matrix({100.0F, 0.0F, 0.0F}) *
        math::rotation_matrix_y(std::numbers::pi_v<float32> * 0.5F);
    const vec4f grid{64.0F, 0.0F, 0.0F, 1.0F};
    const auto entry = entry_of(transform, corners, grid);

    const vec4f placed = transform * vec4f{1.5F, 0.5F, 5.5F, 1.0F};
    const vec3f in_grid{placed.x - 64.0F, placed.y, placed.z};

    const vec3f origin{in_grid.x, 10.0F, in_grid.z};
    const auto hit = hit_of(volumes, entry, origin, {0.0F, -1.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(*hit == Approx(9.0F));

    const vec4f empty = transform * vec4f{0.5F, 0.5F, 5.5F, 1.0F};
    CHECK_FALSE(
        hit_of(volumes, entry, {empty.x - 64.0F, 10.0F, empty.z}, {0.0F, -1.0F, 0.0F}).has_value()
    );
}

TEST_CASE(
    "a ray that starts inside the box walks from its own cell", "[model_rays]"
) {
    volume_words volumes;
    const auto corners = volumes.add({6, 6, 6});
    volumes.fill(0, {5, 3, 3});
    volumes.fill(0, {0, 3, 3});

    const auto entry = entry_of(mat4f{math::translation_matrix({0.0F, 0.0F, 0.0F})}, corners);
    const auto hit   = hit_of(volumes, entry, {2.5F, 3.5F, 3.5F}, {1.0F, 0.0F, 0.0F});
    REQUIRE(hit.has_value());
    CHECK(*hit == Approx(2.5F));

    const vec3f slanted = math::normalize(vec3f{1.0F, 1.0F, 0.0F});
    CHECK_FALSE(hit_of(volumes, entry, {2.5F, 3.5F, 3.5F}, slanted).has_value());
}

TEST_CASE(
    "the model tree returns the same nearest hit as testing every model", "[model_rays]"
) {
    volume_words volumes;
    std::vector<gfx::model_ray_entry> entries;
    std::mt19937 random{7};
    std::uniform_real_distribution<float32> place{-60.0F, 60.0F};
    std::uniform_int_distribution<int32> side{1, 6};

    for (std::size_t i = 0; i < 97; ++i) {
        const vec3i size{side(random), side(random), side(random)};
        const auto corners = volumes.add(size);
        for (int32 z = 0; z < size.z; ++z) {
            for (int32 y = 0; y < size.y; ++y) {
                for (int32 x = 0; x < size.x; ++x) {
                    if (((x + y + z + static_cast<int32>(i)) % 3) == 0) {
                        volumes.fill(i, {x, y, z});
                    }
                }
            }
        }
        const mat4f transform =
            math::translation_matrix({place(random), place(random), place(random)}) *
            math::rotation_matrix_y(place(random) * 0.05F);
        entries.push_back(entry_of(transform, corners));
    }

    gfx::model_ray_scene scene;
    const uint32 depth = gfx::build_model_ray_scene(entries, scene);
    CHECK(scene.models.size() == entries.size());
    CHECK(depth > 0);

    std::size_t leaves = 0;
    for (const gfx::gpu_model_node& node : scene.nodes) {
        if (const uint32 models = gfx::model_ray_node_models(node); models > 0) {
            leaves += models;
            CHECK(models <= gfx::model_ray_leaf_models);
            continue;
        }
        for (const uint32 child : {node.first, node.first + 1}) {
            const gfx::gpu_model_node& inner = scene.nodes[child];
            CHECK(inner.low.x >= node.low.x);
            CHECK(inner.low.y >= node.low.y);
            CHECK(inner.low.z >= node.low.z);
            CHECK(inner.high.x <= node.high.x);
            CHECK(inner.high.y <= node.high.y);
            CHECK(inner.high.z <= node.high.z);
        }
    }
    CHECK(leaves == entries.size());

    std::vector<uint32> visits(scene.nodes.size(), 0);
    uint32 at = 0;
    while (at != gfx::model_ray_skip_end) {
        REQUIRE(at < scene.nodes.size());
        ++visits[at];
        const gfx::gpu_model_node& node = scene.nodes[at];
        at = gfx::model_ray_node_models(node) == 0 ? node.first : gfx::model_ray_node_skip(node);
    }
    CHECK(std::ranges::all_of(visits, [](uint32 seen) { return seen == 1; }));

    std::uniform_real_distribution<float32> turn{-1.0F, 1.0F};
    uint32 hits = 0;
    for (int32 ray = 0; ray < 400; ++ray) {
        const vec3f origin{place(random), place(random), place(random)};
        const vec3f direction = math::normalize(vec3f{turn(random), turn(random), turn(random)});

        std::optional<float32> nearest;
        for (const gfx::model_ray_entry& entry : entries) {
            const auto hit =
                gfx::trace_model_volume(volumes.words(), entry.ray, origin, direction, 200.0F);
            if (hit && (!nearest || *hit < *nearest)) {
                nearest = hit;
            }
        }

        const auto found =
            gfx::trace_model_scene(scene, volumes.words(), origin, direction, 200.0F);
        REQUIRE(found.has_value() == nearest.has_value());
        if (found) {
            ++hits;
            CHECK(*found == Approx(*nearest));
        }
    }
    CHECK(hits > 10);
}

TEST_CASE(
    "an empty set of models is an empty tree", "[model_rays]"
) {
    gfx::model_ray_scene scene;
    CHECK(gfx::build_model_ray_scene({}, scene) == 0);
    CHECK(scene.nodes.empty());
    CHECK_FALSE(
        gfx::trace_model_scene(scene, {}, {0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value()
    );
}

TEST_CASE(
    "a light keeps the models its sphere reaches and answers like the whole tree", "[model_rays]"
) {
    volume_words volumes;
    std::vector<gfx::model_ray_entry> entries;
    std::mt19937 random{11};
    std::uniform_real_distribution<float32> place{-40.0F, 40.0F};
    std::uniform_int_distribution<int32> side{1, 5};

    for (std::size_t i = 0; i < 61; ++i) {
        const vec3i size{side(random), side(random), side(random)};
        const auto corners = volumes.add(size);
        for (int32 z = 0; z < size.z; ++z) {
            for (int32 y = 0; y < size.y; ++y) {
                for (int32 x = 0; x < size.x; ++x) {
                    if (((x + y + z + static_cast<int32>(i)) % 2) == 0) {
                        volumes.fill(i, {x, y, z});
                    }
                }
            }
        }
        const mat4f transform =
            math::translation_matrix({place(random), place(random), place(random)}) *
            math::rotation_matrix_y(place(random) * 0.05F);
        auto entry         = entry_of(transform, corners);
        entry.ray.volume.z = static_cast<uint32>(i) + 1;
        entries.push_back(entry);
    }

    gfx::model_ray_scene scene;
    std::ignore = gfx::build_model_ray_scene(entries, scene);
    REQUIRE(scene.boxes.size() == scene.models.size());

    std::vector<gfx::model_ray_light> lights;
    for (int32 i = 0; i < 24; ++i) {
        lights.push_back({
            .centre =
                ((entries[(i * 5) % entries.size()].low + entries[(i * 5) % entries.size()].high) *
                 0.5F) +
                vec3f{3.0F, 2.0F, -3.0F},
            .radius     = 6.0F + static_cast<float32>(i % 5) * 4.0F,
            .skip_model = i % 3 == 0 ? static_cast<uint32>(i) + 1 : 0,
        });
    }
    lights.push_back({.centre = {500.0F, 500.0F, 500.0F}, .radius = 4.0F});

    gfx::model_ray_light_lists lists;
    gfx::build_model_ray_light_lists(scene, lights, lists);
    REQUIRE(lists.spans.size() == lights.size());
    CHECK(lists.spans.back().y == 0);

    std::uniform_real_distribution<float32> turn{-1.0F, 1.0F};
    uint32 blocked = 0;
    for (std::size_t light = 0; light < lights.size(); ++light) {
        const gfx::model_ray_light& held = lights[light];
        std::set<uint32> expected;
        for (std::size_t i = 0; i < scene.models.size(); ++i) {
            const gfx::gpu_model_node& box = scene.boxes[i];
            const vec3f nearest            = math::min(math::max(held.centre, box.low), box.high);
            const vec3f apart              = nearest - held.centre;
            const bool reached             = math::dot(apart, apart) <= held.radius * held.radius;
            const bool own = held.skip_model != 0 && scene.models[i].volume.z == held.skip_model;
            if (reached && !own) {
                expected.insert(static_cast<uint32>(i));
            }
        }
        std::set<uint32> listed;
        const vec2<uint32> span = lists.spans[light];
        for (uint32 i = span.x; i < span.x + span.y; ++i) {
            const gfx::gpu_model_node& node = lists.boxes[i];
            const uint32 skip               = gfx::model_ray_node_skip(node);
            CHECK((skip == gfx::model_ray_skip_end || (skip >= span.x && skip < span.x + span.y)));
            if (gfx::model_ray_node_models(node) == 0) {
                REQUIRE(node.first + 1 < span.x + span.y);
                for (const uint32 child : {node.first, node.first + 1}) {
                    const gfx::gpu_model_node& inner = lists.boxes[child];
                    CHECK(math::min(inner.low, node.low) == node.low);
                    CHECK(math::max(inner.high, node.high) == node.high);
                }
                continue;
            }
            CHECK(gfx::model_ray_node_models(node) == 1);
            CHECK(listed.insert(node.first).second);
        }
        CHECK(listed == expected);
        CHECK(span.y == (expected.empty() ? 0 : (expected.size() * 2) - 1));

        for (int32 ray = 0; ray < 60; ++ray) {
            const vec3f offset =
                vec3f{turn(random), turn(random), turn(random)} * held.radius * 0.57F;
            const vec3f from  = held.centre + offset;
            const float32 far = math::length(held.centre - from);
            if (far <= 1.0e-3F) {
                continue;
            }
            const vec3f direction = (held.centre - from) / far;

            bool whole = false;
            for (std::size_t i = 0; i < scene.models.size() && !whole; ++i) {
                const bool own =
                    held.skip_model != 0 && scene.models[i].volume.z == held.skip_model;
                whole = !own &&
                    gfx::trace_model_volume(volumes.words(), scene.models[i], from, direction, far)
                        .has_value();
            }
            const bool listed_hit = gfx::trace_model_light_list(
                scene, lists, volumes.words(), static_cast<uint32>(light), from, direction, far
            );
            CHECK(listed_hit == whole);
            blocked += whole ? 1 : 0;
        }
    }
    CHECK(blocked > 10);
}
