module;
#include <catch2/catch_test_macros.hpp>

module vw.core;
import std;

import :model.pages;

using namespace vw;

TEST_CASE(
    "fresh slots are distinct and counted", "[asset][pages]"
) {
    vw::content::page_pool pool;

    REQUIRE(pool.allocated_count() == 0);
    REQUIRE(pool.free_count() == 0);

    std::set<uint32> seen;
    for (int32 i = 0; i < 64; ++i) {
        REQUIRE(seen.insert(pool.alloc_dense()).second);
    }

    REQUIRE(pool.allocated_count() == 64);
    REQUIRE(pool.free_count() == 0);
}

TEST_CASE(
    "a freed slot comes back and its bytes are still ours", "[asset][pages]"
) {
    vw::content::page_pool pool;

    const uint32 first = pool.alloc_dense();
    pool.get_dense(first).fill(color_id{7});

    pool.free_dense(first);
    REQUIRE(pool.allocated_count() == 0);
    REQUIRE(pool.free_count() == 1);

    const uint32 again = pool.alloc_dense();
    REQUIRE(again == first);
    REQUIRE(pool.free_count() == 0);
    REQUIRE(pool.get_dense(again)[0] == color_id{7});
}

TEST_CASE(
    "slot addresses survive growth past a block", "[asset][pages]"
) {
    vw::content::page_pool pool;

    const uint32 early = pool.alloc_dense();
    auto* held         = &pool.get_dense(early);
    pool.get_dense(early).fill(color_id{3});

    for (uint32 i = 0; i < vw::content::page_pool::block_size + 16; ++i) {
        static_cast<void>(pool.alloc_dense());
    }

    REQUIRE(&pool.get_dense(early) == held);
    REQUIRE(pool.get_dense(early)[0] == color_id{3});
}

TEST_CASE(
    "a batch hands out distinct slots and takes them all back", "[asset][pages]"
) {
    vw::content::page_pool pool;

    const auto batch = pool.alloc_dense_batch(300);
    REQUIRE(batch.size() == 300);

    const std::set<uint32> distinct{batch.begin(), batch.end()};
    REQUIRE(distinct.size() == batch.size());
    REQUIRE(pool.allocated_count() == 300);

    pool.free_dense_batch(batch);
    REQUIRE(pool.allocated_count() == 0);
    REQUIRE(pool.free_count() == 300);
}

TEST_CASE(
    "a batch spends the free list before growing", "[asset][pages]"
) {
    vw::content::page_pool pool;

    const auto first = pool.alloc_dense_batch(10);
    pool.free_dense_batch(first);

    const auto second = pool.alloc_dense_batch(10);

    const std::set<uint32> returned{first.begin(), first.end()};
    for (const uint32 index : second) {
        REQUIRE(returned.contains(index));
    }

    REQUIRE(pool.allocated_count() == 10);
    REQUIRE(pool.free_count() == 0);
}

TEST_CASE(
    "a batch larger than the free list mixes reuse with growth", "[asset][pages]"
) {
    vw::content::page_pool pool;

    const auto first = pool.alloc_dense_batch(4);
    pool.free_dense_batch(first);

    const auto second = pool.alloc_dense_batch(10);
    REQUIRE(second.size() == 10);

    const std::set<uint32> distinct{second.begin(), second.end()};
    REQUIRE(distinct.size() == second.size());

    const std::set<uint32> returned{first.begin(), first.end()};
    const auto reused = std::ranges::count_if(second, [&returned](uint32 index) -> bool {
        return returned.contains(index);
    });

    REQUIRE(reused == 4);
    REQUIRE(pool.free_count() == 0);
    REQUIRE(pool.allocated_count() == 10);
}

TEST_CASE(
    "dense pool reports active payload separately from retained blocks", "[asset][pages]"
) {
    vw::content::page_pool pool;
    REQUIRE(vw::content::page_pool::dense_store::slot_bytes == 512);
    REQUIRE(pool.allocated_bytes() == 0);
    const auto slot = pool.alloc_dense();
    REQUIRE(pool.dense_count() == 1);
    REQUIRE(pool.bytes_reserved() == 512);
    REQUIRE(pool.allocated_bytes() == std::size_t{vw::content::page_pool::block_size} * 512);
    pool.free_dense(slot);
    REQUIRE(pool.dense_count() == 0);
    REQUIRE(pool.free_count() == 1);
    REQUIRE(pool.bytes_reserved() == 512);
    REQUIRE(pool.allocated_bytes() == std::size_t{vw::content::page_pool::block_size} * 512);
}

TEST_CASE(
    "page descriptors distinguish air uniform and dense without payload aliases", "[asset][pages]"
) {
    const auto air = vw::content::page_entry::make_uniform(color_id{});
    REQUIRE(air.mode() == vw::content::page_mode::empty);
    const auto uniform = vw::content::page_entry::make_uniform(color_id{255});
    REQUIRE(uniform.mode() == vw::content::page_mode::uniform);
    REQUIRE(uniform.fill_color() == color_id{255});
    const uint32 last = vw::content::page_pool::dense_store::capacity - 1;
    const auto dense  = vw::content::page_entry::make_dense(last);
    REQUIRE(dense.mode() == vw::content::page_mode::dense);
    REQUIRE(dense.dense_slot() == last);
    REQUIRE(vw::content::page_pool::dense_store::capacity <= vw::content::page_entry::slot_limit);
}

TEST_CASE(
    "dense page rows and bulk spans agree with independent byte occupancy", "[asset][pages]"
) {
    vw::content::page_pool pool;
    const auto slot = pool.alloc_dense();
    auto& cells     = pool.get_dense(slot);
    for (int32 z = 0; z < 8; ++z) {
        for (int32 y = 0; y < 8; ++y) {
            for (int32 x = 0; x < 8; ++x) {
                cells[static_cast<std::size_t>(x + 8 * y + 64 * z)] =
                    ((x + y * 3 + z * 7) % 5) == 0 ?
                    color_id{} :
                    color_id{static_cast<uint8>(128 + x)};
            }
        }
    }
    const vw::content::page_view view{cells};
    REQUIRE(view.valid());
    REQUIRE(view.cells().data() == cells.data());
    for (int32 z = 0; z < 8; ++z) {
        for (int32 y = 0; y < 8; ++y) {
            uint32 expected = 0;
            for (int32 x = 0; x < 8; ++x) {
                const auto value = cells[static_cast<std::size_t>(x + 8 * y + 64 * z)];
                REQUIRE(view.color_at(x, y, z) == value);
                if (!value.is_empty()) {
                    expected |= uint32{1} << x;
                }
            }
            REQUIRE(view.row_bits(y, z) == expected);
        }
    }
    pool.free_dense(slot);
}

TEST_CASE(
    "retained dense slots are physically counted once and reused only after last release",
    "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    const auto slots = pool.alloc_dense_batch(3);
    pool.get_dense(slots[0]).fill(color_id{173});
    pool.retain_dense_batch(slots);
    REQUIRE(pool.dense_count() == 3);
    pool.free_dense_batch(slots);
    REQUIRE(pool.dense_count() == 3);
    REQUIRE(pool.free_count() == 0);
    REQUIRE(pool.get_dense(slots[0])[37] == color_id{173});
    const auto fresh = pool.alloc_dense();
    REQUIRE(std::ranges::find(slots, fresh) == slots.end());
    pool.free_dense(slots[1]);
    REQUIRE(pool.dense_count() == 3);
    REQUIRE(pool.free_count() == 1);
    REQUIRE(pool.alloc_dense() == slots[1]);
    pool.free_dense(slots[1]);
    pool.free_dense(slots[0]);
    pool.free_dense(slots[2]);
    pool.free_dense(fresh);
    REQUIRE(pool.dense_count() == 0);
    REQUIRE(pool.free_count() == 4);
}

TEST_CASE(
    "published dense payload reads survive concurrent new block allocation", "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    const auto first = pool.alloc_dense();
    pool.get_dense(first).fill(color_id{213});
    const auto* address = &pool.get_dense(first);
    std::atomic<bool> start{false};
    std::atomic<bool> correct{true};
    std::jthread reader{[&] {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (uint32 pass = 0; pass < 10000; ++pass) {
            const auto& page = std::as_const(pool).get_dense(first);
            if (&page != address || page[pass % page.size()] != color_id{213}) {
                correct.store(false, std::memory_order_relaxed);
            }
        }
    }};
    start.store(true, std::memory_order_release);
    const auto fresh = pool.alloc_dense_batch(vw::content::page_pool::block_size * 2);
    reader.join();
    REQUIRE(correct.load(std::memory_order_relaxed));
    REQUIRE(&pool.get_dense(first) == address);
    pool.free_dense_batch(fresh);
    pool.free_dense(first);
    REQUIRE(pool.dense_count() == 0);
}

TEST_CASE(
    "color pool metadata includes stable tables reference blocks and free slots",
    "[asset][pages][cow]"
) {
    vw::content::page_pool pool;
    const auto empty = pool.metadata_bytes();
    REQUIRE(empty >= sizeof(vw::content::page_pool));
    REQUIRE(pool.allocated_bytes() == 0);
    const auto first     = pool.alloc_dense();
    const auto one_block = pool.metadata_bytes();
    const auto reference_block =
        static_cast<std::size_t>(vw::content::page_pool::block_size) * sizeof(uint32);
    REQUIRE(one_block == empty + reference_block);
    const auto rest       = pool.alloc_dense_batch(vw::content::page_pool::block_size);
    const auto two_blocks = pool.metadata_bytes();
    REQUIRE(two_blocks == one_block + reference_block);
    REQUIRE(
        pool.allocated_bytes() ==
        static_cast<std::size_t>(vw::content::page_pool::block_size) * 2 *
            sizeof(vw::content::page_pool::page_type)
    );
    pool.free_dense_batch(rest);
    pool.free_dense(first);
    const auto with_free_slots = pool.metadata_bytes();
    REQUIRE(
        with_free_slots >= two_blocks + static_cast<std::size_t>(pool.free_count()) * sizeof(uint32)
    );
    const auto reused = pool.alloc_dense_batch(vw::content::page_pool::block_size);
    REQUIRE(pool.metadata_bytes() == with_free_slots);
    pool.free_dense_batch(reused);
}
