#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.physics;

using namespace vw;
using Catch::Approx;

namespace {

constexpr physics::layer_mask items     = 1U << 0;
constexpr physics::layer_mask creatures = 1U << 1;

struct floor_field final : physics::voxel_field {
    std::set<std::array<int32, 3>> solid_cells;
    int32 loaded_reach = 1000;

    [[nodiscard]] auto cell_units() const -> float32 override {
        return 16.0F;
    }

    [[nodiscard]] auto read(const physics::cell_box& region, std::span<uint8> solid) const -> bool override {
        const auto inside = [&](const vec3i& c) {
            return std::abs(c.x) <= loaded_reach && std::abs(c.z) <= loaded_reach;
        };
        if (!inside(region.low) || !inside(region.high)) {
            return false;
        }
        for (int32 y = region.low.y; y <= region.high.y; ++y) {
            for (int32 z = region.low.z; z <= region.high.z; ++z) {
                for (int32 x = region.low.x; x <= region.high.x; ++x) {
                    solid[region.index_of({x, y, z})] = y < 0 || solid_cells.contains({x, y, z}) ? 1 : 0;
                }
            }
        }
        return true;
    }
};

auto cube(const vec3f& center, float32 half) -> physics::oriented_box {
    return {.center = center, .half = {half, half, half}};
}

}  // namespace

// см. docs/physics-plan.md#1-запросы
TEST_CASE("a body found by overlap once, however many broad cells it spans", "[physics][space]") {
    physics::space bodies;
    const auto wide  = bodies.add({.box = cube({64.0F, 10.0F, 64.0F}, 20.0F), .layer = items, .owner = 7});
    const auto small = bodies.add({.box = cube({300.0F, 10.0F, 0.0F}, 2.0F), .layer = items});
    CHECK(bodies.body_count() == 2);
    CHECK(bodies.owner_of(wide) == 7);

    std::vector<physics::body_id> found;
    CHECK_FALSE(bodies.overlap(nullptr, cube({64.0F, 10.0F, 64.0F}, 30.0F), physics::every_layer, found));
    CHECK(found == std::vector{wide});

    static_cast<void>(bodies.overlap(nullptr, cube({300.0F, 10.0F, 0.0F}, 1.0F), creatures, found));
    CHECK(found.empty());
    static_cast<void>(bodies.overlap(nullptr, cube({300.0F, 10.0F, 0.0F}, 1.0F), items, found));
    CHECK(found == std::vector{small});
}

TEST_CASE("a moved body is found where it went and not where it was", "[physics][space]") {
    physics::space bodies;
    const auto one = bodies.add({.box = cube({0.0F, 0.0F, 0.0F}, 2.0F), .layer = items});
    bodies.place(one, cube({500.0F, 0.0F, -300.0F}, 2.0F));

    std::vector<physics::body_id> found;
    static_cast<void>(bodies.overlap(nullptr, cube({0.0F, 0.0F, 0.0F}, 5.0F), items, found));
    CHECK(found.empty());
    static_cast<void>(bodies.overlap(nullptr, cube({500.0F, 0.0F, -300.0F}, 5.0F), items, found));
    CHECK(found == std::vector{one});
}

TEST_CASE("a removed body is gone and its handle does not reach the next body in its slot", "[physics][space]") {
    physics::space bodies;
    const auto first = bodies.add({.box = cube({0.0F, 0.0F, 0.0F}, 2.0F), .layer = items});
    bodies.remove(first);
    CHECK_FALSE(bodies.contains(first));
    const auto second = bodies.add({.box = cube({0.0F, 0.0F, 0.0F}, 2.0F), .layer = items});
    CHECK(second.index == first.index);
    CHECK_FALSE(bodies.contains(first));
    CHECK(bodies.contains(second));
    CHECK(bodies.body_count() == 1);
}

TEST_CASE("overlap reports voxels as well as bodies", "[physics][space]") {
    floor_field ground;
    physics::space bodies;
    std::vector<physics::body_id> found;
    CHECK(bodies.overlap(&ground, cube({8.0F, 1.0F, 8.0F}, 2.0F), items, found));
    CHECK_FALSE(bodies.overlap(&ground, cube({8.0F, 3.0F, 8.0F}, 2.0F), items, found));
    ground.loaded_reach = 0;
    CHECK(bodies.overlap(&ground, cube({100.0F, 30.0F, 8.0F}, 2.0F), items, found));
}

TEST_CASE("a ray stops at the nearest of a body and the ground, facing back along it", "[physics][space]") {
    floor_field ground;
    physics::space bodies;
    const auto crate = bodies.add({.box = cube({8.0F, 10.0F, 200.0F}, 4.0F), .layer = items});

    const auto down = bodies.cast_ray(&ground, {8.0F, 40.0F, 8.0F}, {8.0F, -40.0F, 8.0F}, items);
    REQUIRE(down);
    CHECK(down->is_voxel());
    CHECK(down->point.y == Approx(0.0F).margin(1.0e-3));
    CHECK(down->normal.y == Approx(1.0F));
    CHECK(down->cell == vec3i{0, -1, 0});

    const auto ahead = bodies.cast_ray(&ground, {8.0F, 10.0F, 0.0F}, {8.0F, 10.0F, 1000.0F}, items);
    REQUIRE(ahead);
    CHECK(ahead->body == crate);
    CHECK(ahead->point.z == Approx(196.0F).margin(1.0e-3));
    CHECK(ahead->normal.z == Approx(-1.0F));

    CHECK_FALSE(bodies.cast_ray(&ground, {8.0F, 10.0F, 0.0F}, {8.0F, 10.0F, 1000.0F}, creatures));
    ground.solid_cells = {{0, 0, 3}};
    const auto wall    = bodies.cast_ray(&ground, {8.0F, 10.0F, 0.0F}, {8.0F, 10.0F, 1000.0F}, items);
    REQUIRE(wall);
    CHECK(wall->is_voxel());
    CHECK(wall->point.z == Approx(48.0F).margin(1.0e-3));
    CHECK(wall->normal.z == Approx(-1.0F));
}

TEST_CASE("a ray far along finds a body many broad cells away", "[physics][space]") {
    physics::space bodies;
    const auto far = bodies.add({.box = cube({4000.0F, 0.0F, 3000.0F}, 3.0F), .layer = items});
    const vec3f to{8000.0F, 0.0F, 6000.0F};
    const auto hit = bodies.cast_ray(nullptr, {0.0F, 0.0F, 0.0F}, to, items);
    REQUIRE(hit);
    CHECK(hit->body == far);
    CHECK(hit->share == Approx(0.5F).margin(0.002F));
}

TEST_CASE("a ray stops quietly at unloaded ground", "[physics][space]") {
    floor_field ground;
    ground.loaded_reach = 2;
    physics::space bodies;
    CHECK_FALSE(bodies.cast_ray(&ground, {8.0F, 10.0F, 8.0F}, {800.0F, 10.0F, 8.0F}, items));
}

TEST_CASE("a swept box stops short of a wall and of a body, and resting on the floor is no hit", "[physics][space]") {
    floor_field ground;
    ground.solid_cells = {{3, 0, 0}, {3, 1, 0}};
    physics::space bodies;

    const auto box = cube({8.0F, 4.0F, 8.0F}, 4.0F);
    const auto wall = bodies.sweep(&ground, box, {100.0F, 0.0F, 0.0F}, items);
    REQUIRE(wall);
    CHECK(wall->is_voxel());
    CHECK(8.0F + 100.0F * wall->share == Approx(44.0F).margin(0.2F));
    CHECK(wall->normal.x == Approx(-1.0F));

    const auto crate = bodies.add({.box = cube({8.0F, 4.0F, 60.0F}, 4.0F), .layer = items});
    const auto met   = bodies.sweep(&ground, box, {0.0F, 0.0F, 100.0F}, items);
    REQUIRE(met);
    CHECK(met->body == crate);
    CHECK(8.0F + 100.0F * met->share == Approx(52.0F).margin(0.2F));
    CHECK(met->normal.z == Approx(-1.0F));

    CHECK_FALSE(bodies.sweep(&ground, box, {0.0F, 0.0F, -40.0F}, items));
}

TEST_CASE("a fast thin box does not pass through a one-voxel wall", "[physics][space]") {
    floor_field ground;
    ground.solid_cells = {{10, 0, 0}};
    physics::space bodies;
    const physics::oriented_box shaft{.center = {8.0F, 8.0F, 8.0F}, .half = {0.5F, 0.5F, 4.0F}};
    const auto hit = bodies.sweep(&ground, shaft, {2000.0F, 0.0F, 0.0F}, items);
    REQUIRE(hit);
    CHECK(hit->cell == vec3i{10, 0, 0});
}

// см. docs/physics-plan.md#уровни-и-неподвижные-тела
TEST_CASE("bodies from a stone to past a chunk are found by overlap, ray and sweep alike", "[physics][space]") {
    physics::space bodies;
    const std::array<float32, 4> halves{4.0F, 60.0F, 512.0F, 1500.0F};
    std::vector<physics::body_id> placed;
    float32 along = 0.0F;
    for (const float32 half : halves) {
        along += half;
        placed.push_back(bodies.add({.box = cube({along, half, 0.0F}, half), .layer = items}));
        along += half + 100.0F;
    }

    std::vector<physics::body_id> found;
    along = 0.0F;
    for (std::size_t at = 0; at < halves.size(); ++at) {
        const float32 half = halves[at];
        INFO("half " << half);
        const vec3f corner{along + 2.0F * half - 1.0F, 1.0F, half - 1.0F};
        CHECK_FALSE(bodies.overlap(nullptr, cube(corner, 0.5F), items, found));
        CHECK(found == std::vector{placed[at]});

        const vec3f above{along + half, 2.0F * half + 50.0F, 0.0F};
        const auto hit = bodies.cast_ray(nullptr, above, above - vec3f{0.0F, 100.0F, 0.0F}, items);
        REQUIRE(hit);
        CHECK(hit->body == placed[at]);
        CHECK(hit->point.y == Approx(2.0F * half));

        const auto met = bodies.sweep(nullptr, cube(above, 2.0F), {0.0F, -100.0F, 0.0F}, items);
        REQUIRE(met);
        CHECK(met->body == placed[at]);
        along += 2.0F * half + 100.0F;
    }

    CHECK_FALSE(bodies.overlap(nullptr, cube({along, 3000.0F, 0.0F}, 5000.0F), items, found));
    CHECK(found.size() == placed.size());
}

TEST_CASE("a ray stops at the nearest body whatever the level of the one behind", "[physics][space]") {
    physics::space bodies;
    const auto stone = bodies.add({.box = cube({0.0F, 0.0F, 100.0F}, 4.0F), .layer = items});
    const auto chunk = bodies.add({.box = cube({0.0F, 0.0F, 700.0F}, 512.0F), .layer = items, .still = true});

    const auto near = bodies.cast_ray(nullptr, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 2000.0F}, items);
    REQUIRE(near);
    CHECK(near->body == stone);

    const auto far = bodies.cast_ray(nullptr, {0.0F, 0.0F, 2000.0F}, {0.0F, 0.0F, 0.0F}, items);
    REQUIRE(far);
    CHECK(far->body == chunk);
}

TEST_CASE("a still body is found and follows where it is placed, like a moving one", "[physics][space]") {
    physics::space bodies;
    const auto chest  = bodies.add({.box = cube({0.0F, 8.0F, 0.0F}, 8.0F), .layer = items, .still = true});
    const auto walker = bodies.add({.box = cube({10.0F, 8.0F, 0.0F}, 4.0F), .layer = creatures});

    std::vector<physics::body_id> found;
    CHECK_FALSE(bodies.overlap(nullptr, cube({5.0F, 8.0F, 0.0F}, 6.0F), physics::every_layer, found));
    CHECK(found.size() == 2);
    CHECK(std::ranges::contains(found, chest));
    CHECK(std::ranges::contains(found, walker));

    bodies.place(chest, cube({400.0F, 8.0F, 0.0F}, 8.0F));
    CHECK_FALSE(bodies.overlap(nullptr, cube({0.0F, 8.0F, 0.0F}, 2.0F), items, found));
    CHECK(found.empty());
    CHECK_FALSE(bodies.overlap(nullptr, cube({400.0F, 8.0F, 0.0F}, 2.0F), items, found));
    CHECK(found == std::vector{chest});
}

TEST_CASE("a body that grows past its cell is still found, and a removed huge body leaves nothing", "[physics][space]") {
    physics::space bodies;
    const auto body = bodies.add({.box = cube({0.0F, 0.0F, 0.0F}, 4.0F), .layer = items});
    bodies.place(body, cube({0.0F, 0.0F, 0.0F}, 300.0F));

    std::vector<physics::body_id> found;
    CHECK_FALSE(bodies.overlap(nullptr, cube({290.0F, 290.0F, 290.0F}, 2.0F), items, found));
    CHECK(found == std::vector{body});

    bodies.place(body, cube({0.0F, 0.0F, 0.0F}, 3000.0F));
    CHECK_FALSE(bodies.overlap(nullptr, cube({2900.0F, 0.0F, 0.0F}, 2.0F), items, found));
    CHECK(found == std::vector{body});

    bodies.remove(body);
    CHECK_FALSE(bodies.overlap(nullptr, cube({0.0F, 0.0F, 0.0F}, 2.0F), items, found));
    CHECK(found.empty());
    CHECK_FALSE(bodies.cast_ray(nullptr, {-5000.0F, 0.0F, 0.0F}, {5000.0F, 0.0F, 0.0F}, items));
}

TEST_CASE("bodies along a segment are every body it crosses on any level, once each", "[physics][space]") {
    physics::space bodies;
    const auto stone = bodies.add({.box = cube({0.0F, 0.0F, 100.0F}, 4.0F), .layer = items});
    const auto crate = bodies.add({.box = cube({0.0F, 0.0F, 300.0F}, 100.0F), .layer = items});
    const auto chunk = bodies.add({.box = cube({0.0F, 0.0F, 1200.0F}, 512.0F), .layer = items, .still = true});
    const auto aside = bodies.add({.box = cube({200.0F, 0.0F, 100.0F}, 4.0F), .layer = items});
    const auto other = bodies.add({.box = cube({0.0F, 0.0F, 200.0F}, 4.0F), .layer = creatures});

    std::vector<physics::body_id> along;
    bodies.bodies_along({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 2000.0F}, items, along);
    CHECK(along.size() == 3);
    CHECK(std::ranges::contains(along, stone));
    CHECK(std::ranges::contains(along, crate));
    CHECK(std::ranges::contains(along, chunk));
    CHECK_FALSE(std::ranges::contains(along, aside));
    CHECK_FALSE(std::ranges::contains(along, other));

    bodies.bodies_along({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 150.0F}, items, along);
    CHECK(along == std::vector{stone});
}

TEST_CASE("broad phase cost against a plain scan", "[.physics_measure]") {
    for (const uint32 count : {300U, 3000U}) {
        physics::space bodies;
        std::vector<physics::oriented_box> boxes;
        std::mt19937 dice{17U};
        std::uniform_real_distribution<float32> across{0.0F, 2000.0F};
        for (uint32 index = 0; index < count; ++index) {
            const auto box = cube({across(dice), 8.0F, across(dice)}, 4.0F);
            boxes.push_back(box);
            static_cast<void>(bodies.add({.box = box, .layer = items}));
        }

        using clock = std::chrono::steady_clock;
        std::vector<physics::body_id> found;
        std::size_t hits = 0;
        const auto grid_start = clock::now();
        for (const auto& box : boxes) {
            static_cast<void>(bodies.overlap(nullptr, physics::grown(box, 2.0F), items, found));
            hits += found.size();
        }
        const auto grid_time = std::chrono::duration<float64, std::micro>(clock::now() - grid_start).count();

        std::size_t scanned = 0;
        const auto scan_start = clock::now();
        for (const auto& box : boxes) {
            const auto wider = physics::grown(box, 2.0F);
            for (const auto& other : boxes) {
                scanned += physics::boxes_overlap(wider, other) ? 1U : 0U;
            }
        }
        const auto scan_time = std::chrono::duration<float64, std::micro>(clock::now() - scan_start).count();

        CHECK(hits == scanned);
        std::cout << count << " bodies: grid " << grid_time / count << " us per query, scan " << scan_time / count
                  << " us per query\n";

        const auto move_start = clock::now();
        for (uint32 index = 0; index < count; ++index) {
            const physics::body_id body{.index = index, .generation = 0};
            bodies.place(body, cube(boxes[index].center + vec3f{3.0F, 0.0F, 0.0F}, 4.0F));
        }
        const auto move_time = std::chrono::duration<float64, std::micro>(clock::now() - move_start).count();
        std::cout << count << " bodies: place " << move_time / count << " us per body\n";
        std::size_t struck   = 0;
        const auto ray_start = clock::now();
        for (const auto& box : boxes) {
            const vec3f from{box.center.x, 8.0F, -100.0F};
            struck += bodies.cast_ray(nullptr, from, from + vec3f{0.0F, 0.0F, 2200.0F}, items) ? 1U : 0U;
        }
        const auto ray_time = std::chrono::duration<float64, std::micro>(clock::now() - ray_start).count();
        std::cout << count << " bodies: ray " << ray_time / count << " us per ray, " << struck << " struck\n";
        std::size_t missed    = 0;
        const auto miss_start = clock::now();
        for (const auto& box : boxes) {
            const vec3f from{box.center.x, 40.0F, -100.0F};
            missed += bodies.cast_ray(nullptr, from, from + vec3f{0.0F, 0.0F, 2200.0F}, items) ? 0U : 1U;
        }
        const auto miss_time = std::chrono::duration<float64, std::micro>(clock::now() - miss_start).count();
        std::cout << count << " bodies: empty ray " << miss_time / count << " us per ray, " << missed << " missed\n";
    }
}
