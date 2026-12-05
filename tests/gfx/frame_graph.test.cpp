#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;

using namespace vw;

namespace {

constexpr gfx::access undefined{};

template <typename Mask>
auto has(
    Mask mask, Mask part
) -> bool {
    return (mask & part) == part;
}

auto pass_of(
    std::span<const gfx::image_use> images, std::span<const gfx::buffer_use> buffers = {}
) -> gfx::frame_pass {
    return gfx::frame_pass{.name = "pass", .images = images, .buffers = buffers};
}

}  // namespace

TEST_CASE(
    "the first use of an image only moves it out of the undefined layout", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto target = graph.add_image({}, {});

    const std::array uses{gfx::image_use{.image = target, .how = gfx::accesses::color_target}};
    const auto& barriers = graph.plan(pass_of(uses));

    REQUIRE(barriers.images.size() == 1);
    REQUIRE(!barriers.has_memory());
    const auto& barrier = barriers.images.front();
    REQUIRE(barrier.oldLayout == undefined.layout);
    REQUIRE(barrier.newLayout == gfx::accesses::color_target.layout);
    REQUIRE(!barrier.srcStageMask);
}

TEST_CASE(
    "a sampled read after a render waits for the attachment writes", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto target = graph.add_image({}, {});

    const std::array drawn{gfx::image_use{.image = target, .how = gfx::accesses::color_target}};
    const std::array sampled{
        gfx::image_use{.image = target, .how = gfx::accesses::compute_sampled}
    };
    std::ignore          = graph.plan(pass_of(drawn));
    const auto& barriers = graph.plan(pass_of(sampled));

    REQUIRE(barriers.images.size() == 1);
    const auto& barrier = barriers.images.front();
    REQUIRE(barrier.srcStageMask == gfx::accesses::color_target.stages);
    REQUIRE(has(barrier.srcAccessMask, gfx::accesses::color_target.memory));
    REQUIRE(barrier.dstStageMask == gfx::accesses::compute_sampled.stages);
    REQUIRE(barrier.oldLayout == gfx::accesses::color_target.layout);
    REQUIRE(barrier.newLayout == gfx::accesses::compute_sampled.layout);
}

TEST_CASE(
    "a second read in the same layout and stage needs no barrier", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto target = graph.add_image({}, {});

    const std::array drawn{gfx::image_use{.image = target, .how = gfx::accesses::color_target}};
    const std::array sampled{
        gfx::image_use{.image = target, .how = gfx::accesses::compute_sampled}
    };
    std::ignore = graph.plan(pass_of(drawn));
    std::ignore = graph.plan(pass_of(sampled));

    REQUIRE(graph.plan(pass_of(sampled)).empty());
}

TEST_CASE(
    "a read from another stage after a layout change waits for the change", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto target = graph.add_image({}, {});

    const std::array drawn{gfx::image_use{.image = target, .how = gfx::accesses::color_target}};
    const std::array by_compute{
        gfx::image_use{.image = target, .how = gfx::accesses::compute_sampled}
    };
    const std::array by_fragment{
        gfx::image_use{.image = target, .how = gfx::accesses::fragment_sampled}
    };
    std::ignore          = graph.plan(pass_of(drawn));
    std::ignore          = graph.plan(pass_of(by_compute));
    const auto& barriers = graph.plan(pass_of(by_fragment));

    REQUIRE(barriers.images.size() == 1);
    const auto& barrier = barriers.images.front();
    REQUIRE(has(barrier.srcStageMask, gfx::accesses::compute_sampled.stages));
    REQUIRE(barrier.dstStageMask == gfx::accesses::fragment_sampled.stages);
    REQUIRE(barrier.oldLayout == barrier.newLayout);
}

TEST_CASE(
    "a write after reads waits for every reader", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto target = graph.add_image({}, {});

    const std::array drawn{gfx::image_use{.image = target, .how = gfx::accesses::color_target}};
    const std::array by_compute{
        gfx::image_use{.image = target, .how = gfx::accesses::compute_sampled}
    };
    const std::array by_fragment{
        gfx::image_use{.image = target, .how = gfx::accesses::fragment_sampled}
    };
    std::ignore = graph.plan(pass_of(drawn));
    std::ignore = graph.plan(pass_of(by_compute));
    std::ignore = graph.plan(pass_of(by_fragment));

    const auto& barriers = graph.plan(pass_of(drawn));
    REQUIRE(barriers.images.size() == 1);
    const auto& barrier = barriers.images.front();
    REQUIRE(has(barrier.srcStageMask, gfx::accesses::compute_sampled.stages));
    REQUIRE(has(barrier.srcStageMask, gfx::accesses::fragment_sampled.stages));
    REQUIRE(barrier.newLayout == gfx::accesses::color_target.layout);
}

TEST_CASE(
    "a discarding use drops the old contents but still waits for their readers", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto target = graph.add_image({}, {});

    const std::array drawn{gfx::image_use{.image = target, .how = gfx::accesses::color_target}};
    const std::array cleared{
        gfx::image_use{.image = target, .how = gfx::accesses::color_target, .discards = true}
    };
    const std::array sampled{
        gfx::image_use{.image = target, .how = gfx::accesses::compute_sampled}
    };
    std::ignore = graph.plan(pass_of(drawn));
    std::ignore = graph.plan(pass_of(sampled));

    const auto& barriers = graph.plan(pass_of(cleared));
    REQUIRE(barriers.images.size() == 1);
    REQUIRE(barriers.images.front().oldLayout == undefined.layout);
    REQUIRE(has(barriers.images.front().srcStageMask, gfx::accesses::compute_sampled.stages));
}

TEST_CASE(
    "an acquired swapchain image chains its transition to the acquire wait", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto shown = graph.add_image({}, {});
    graph.assume(shown, gfx::accesses::acquired);

    const std::array drawn{gfx::image_use{.image = shown, .how = gfx::accesses::color_target}};
    const auto& barriers = graph.plan(pass_of(drawn));

    REQUIRE(barriers.images.size() == 1);
    REQUIRE(barriers.images.front().srcStageMask == gfx::accesses::acquired.stages);
    REQUIRE(barriers.images.front().oldLayout == undefined.layout);
}

TEST_CASE(
    "buffer hazards of one pass merge into one memory barrier", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto meshes = graph.add_buffer();
    const auto draws  = graph.add_buffer();

    const std::array upload{
        gfx::buffer_use{.buffer = meshes, .how = gfx::accesses::buffer_transfer_write},
        gfx::buffer_use{.buffer = draws, .how = gfx::accesses::buffer_transfer_write},
    };
    const std::array cull{
        gfx::buffer_use{.buffer = meshes, .how = gfx::accesses::compute_read},
        gfx::buffer_use{.buffer = draws, .how = gfx::accesses::compute_write},
    };
    const std::array draw{
        gfx::buffer_use{.buffer = meshes, .how = gfx::accesses::geometry_read},
        gfx::buffer_use{.buffer = draws, .how = gfx::accesses::indirect_read},
    };

    REQUIRE(graph.plan(pass_of({}, upload)).empty());

    const auto culled = graph.plan(pass_of({}, cull)).memory;
    REQUIRE(culled.srcStageMask == gfx::accesses::buffer_transfer_write.stages);
    REQUIRE(culled.srcAccessMask == gfx::accesses::buffer_transfer_write.memory);
    REQUIRE(culled.dstStageMask == gfx::accesses::compute_read.stages);

    const auto drawn = graph.plan(pass_of({}, draw)).memory;
    REQUIRE(has(drawn.srcStageMask, gfx::accesses::buffer_transfer_write.stages));
    REQUIRE(has(drawn.srcStageMask, gfx::accesses::compute_write.stages));
    REQUIRE(has(drawn.srcAccessMask, gfx::accesses::compute_write.memory));
    REQUIRE(has(drawn.dstStageMask, gfx::accesses::indirect_read.stages));
    REQUIRE(has(drawn.dstStageMask, gfx::accesses::geometry_read.stages));
}

TEST_CASE(
    "state carries over to the next frame", "[frame_graph]"
) {
    gfx::frame_graph graph;
    const auto draws = graph.add_buffer();

    const std::array write{gfx::buffer_use{.buffer = draws, .how = gfx::accesses::compute_write}};
    const std::array read{gfx::buffer_use{.buffer = draws, .how = gfx::accesses::indirect_read}};

    std::ignore = graph.plan(pass_of({}, write));
    std::ignore = graph.plan(pass_of({}, read));

    const auto next = graph.plan(pass_of({}, write)).memory;
    REQUIRE(has(next.srcStageMask, gfx::accesses::indirect_read.stages));
    REQUIRE(next.dstStageMask == gfx::accesses::compute_write.stages);
}
