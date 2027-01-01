#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;
using namespace vw::content;

namespace {

constexpr tile_coord home{-3, 5};

auto catalogs() -> std::vector<catalog_entry> {
    return {{.name = "colors", .version = {1, 0}}, {.name = "items", .version = {2, 4}}};
}

auto stone(
    uint8 color = 70
) -> encoded_chunk {
    return {
        .kind    = stored_chunk_kind::uniform,
        .uniform = {.value = voxel{color_id{color}, material_id{2}}, .state = {}},
        .frame   = {},
    };
}

auto frame_of(
    std::size_t size, uint8 fill
) -> encoded_chunk {
    return {
        .kind    = stored_chunk_kind::data,
        .uniform = {},
        .frame   = std::vector<uint8>(size, fill),
    };
}

auto slot_at(
    int32 lx, int32 y, int32 lz
) -> uint16 {
    return *chunk_slot({(home.x * tile_chunks) + lx, y, (home.y * tile_chunks) + lz});
}

class shared_device final : public tile_device {
public:
    struct state {
        std::vector<uint8> bytes;
        int32 writes_left = std::numeric_limits<int32>::max();
        int32 operations  = 0;
        bool tear         = false;
        std::vector<uint8> durable;
        std::vector<std::pair<uint64, std::vector<uint8>>> unflushed;

        auto lose_power(
            std::mt19937& random
        ) -> void {
            for (const auto& [offset, written] : unflushed) {
                if (random() % 2 == 0) {
                    continue;
                }
                if (durable.size() < offset + written.size()) {
                    durable.resize(offset + written.size());
                }
                std::ranges::copy(
                    written, durable.begin() + static_cast<std::ptrdiff_t>(offset)
                );
            }
            unflushed.clear();
            bytes       = durable;
            writes_left = std::numeric_limits<int32>::max();
            tear        = false;
        }
    };

    explicit shared_device(
        std::shared_ptr<state> held
    )
        : held_{std::move(held)} {}

    [[nodiscard]] auto size() const -> std::expected<uint64, store_error> override {
        return held_->bytes.size();
    }

    [[nodiscard]] auto read_at(
        uint64 offset, std::span<uint8> out
    ) const -> std::expected<void, store_error> override {
        if (offset + out.size() > held_->bytes.size()) {
            return std::unexpected(store_error::malformed);
        }
        std::copy_n(
            held_->bytes.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin()
        );
        return {};
    }

    [[nodiscard]] auto write_at(
        uint64 offset, std::span<const uint8> bytes
    ) -> std::expected<void, store_error> override {
        const bool alive = step_();
        if (!alive) {
            if (!std::exchange(held_->tear, false)) {
                return std::unexpected(store_error::io);
            }
            bytes = bytes.first(bytes.size() / 2);
        }
        if (held_->bytes.size() < offset + bytes.size()) {
            held_->bytes.resize(offset + bytes.size());
        }
        std::ranges::copy(bytes, held_->bytes.begin() + static_cast<std::ptrdiff_t>(offset));
        held_->unflushed.emplace_back(offset, std::vector<uint8>{bytes.begin(), bytes.end()});
        return alive ? std::expected<void, store_error>{} : std::unexpected(store_error::io);
    }

    [[nodiscard]] auto flush() -> std::expected<void, store_error> override {
        if (!step_()) {
            return std::unexpected(store_error::io);
        }
        held_->durable = held_->bytes;
        held_->unflushed.clear();
        return {};
    }

    [[nodiscard]] auto resize(
        uint64 size
    ) -> std::expected<void, store_error> override {
        if (!step_()) {
            return std::unexpected(store_error::io);
        }
        held_->bytes.resize(size);
        held_->durable.resize(std::min<uint64>(held_->durable.size(), size));
        return {};
    }

private:
    auto step_() -> bool {
        ++held_->operations;
        if (held_->writes_left <= 0) {
            return false;
        }
        --held_->writes_left;
        return true;
    }

    std::shared_ptr<state> held_;
};

auto open_shared(
    const std::shared_ptr<shared_device::state>& state
) -> std::expected<tile_file, store_error> {
    return tile_file::open(std::make_unique<shared_device>(state), home);
}

using tile_content = std::map<uint16, encoded_chunk>;

auto content_of(
    const tile_file& file
) -> tile_content {
    tile_content held;
    for (int32 lz = 0; lz < tile_chunks; ++lz) {
        for (int32 lx = 0; lx < tile_chunks; ++lx) {
            const auto column = file.read_column(lx, lz);
            REQUIRE(column);
            column->layout().levels().for_each([&](int32 level) {
                held.emplace(slot_at(lx, level, lz), *column->find(level));
            });
        }
    }
    return held;
}

auto apply(
    tile_content& expected, const tile_change& change
) -> void {
    for (const auto& [slot, chunk] : change.chunks()) {
        if (chunk) {
            expected.insert_or_assign(slot, *chunk);
        } else {
            expected.erase(slot);
        }
    }
}

auto random_change(
    std::mt19937& random, int32 count, int32 side, std::size_t largest
) -> tile_change {
    const auto pick = [&](int32 low, int32 high) {
        return low + static_cast<int32>(random() % static_cast<uint32>(high - low + 1));
    };
    tile_change change;
    for (int32 i = 0; i < count; ++i) {
        const auto slot = slot_at(pick(0, side - 1), pick(-4, 4), pick(0, side - 1));
        switch (pick(0, 5)) {
            case 0:
                change.erase(slot);
                break;
            case 1:
                change.put(slot, stone(static_cast<uint8>(pick(1, 3))));
                break;
            default:
                change.put(
                    slot,
                    frame_of(
                        1 + (random() % largest), static_cast<uint8>(pick(0, 255))
                    )
                );
                break;
        }
    }
    return change;
}

}  // namespace

TEST_CASE(
    "a page allocator reuses the tightest gap and never hands a page out twice", "[storage][pages]"
) {
    page_allocator pages{2};
    const auto a = pages.allocate(4);
    const auto b = pages.allocate(2);
    const auto c = pages.allocate(3);
    const auto d = pages.allocate(1);
    CHECK(a == page_run{2, 4});
    pages.release(a);
    pages.release(c);
    CHECK(pages.free_pages() == 7);
    CHECK(pages.allocate(3) == c);
    CHECK(pages.allocate(2) == page_run{2, 2});
    pages.release(b);
    CHECK(pages.free_runs().size() == 1);
    pages.release(c);
    pages.release(d);
    CHECK(pages.end() == 4);
    CHECK(pages.free_runs().empty());

    std::mt19937 random{7};
    page_allocator mixed{2};
    std::vector<page_run> held;
    for (int32 step = 0; step < 4000; ++step) {
        if (held.empty() || random() % 5 < 3) {
            held.push_back(mixed.allocate(1 + (random() % 9)));
        } else {
            const auto at = random() % held.size();
            mixed.release(held[at]);
            held.erase(held.begin() + static_cast<std::ptrdiff_t>(at));
        }
        uint32 used = 0;
        for (const auto& run : held) {
            used += run.count;
        }
        REQUIRE(used + mixed.free_pages() + 2 == mixed.end());
    }
    page_allocator restored{2};
    std::ranges::sort(held, {}, &page_run::first);
    for (std::size_t i = 0; i < held.size(); ++i) {
        REQUIRE((i == 0 || held[i - 1].end() <= held[i].first));
        REQUIRE(restored.reserve(held[i]));
        REQUIRE_FALSE(restored.reserve(held[i]));
    }
    REQUIRE(std::ranges::equal(restored.free_runs(), mixed.free_runs()));
}

TEST_CASE(
    "a tile file round-trips chunks, regions, catalogs and unknown sections", "[storage][tile]"
) {
    auto state = std::make_shared<shared_device::state>();
    region_raster regions;
    regions.set(0, 0, 7);
    regions.set(region_raster_side - 1, region_raster_side - 1, 65000);
    {
        auto file = open_shared(state);
        REQUIRE(file);
        REQUIRE(file->index() == nullptr);
        tile_change change;
        change.put(slot_at(1, 3, 2), frame_of(9000, 5));
        change.put(slot_at(1, 2, 2), frame_of(3, 9));
        for (int32 y = -64; y < 0; ++y) {
            change.put(slot_at(1, y, 2), stone());
        }
        change.set_regions(regions);
        change.put_section({.tag = section_tag("FUTR"), .bytes = {1, 2, 3}});
        REQUIRE(file->commit(change, catalogs()));
    }
    auto file = open_shared(state);
    REQUIRE(file);
    const auto& index = *file->index();
    CHECK(index.generation == 1);
    CHECK(index.catalogs == catalogs());
    CHECK(index.regions == regions);
    REQUIRE(index.other_sections.size() == 1);
    CHECK(index.other_sections.front().bytes == std::vector<uint8>{1, 2, 3});
    CHECK(index.chunk_count() == 66);
    CHECK(index.stored_bytes() == 9003);
    CHECK(index.holds(slot_at(1, 3, 2)));
    CHECK_FALSE(index.holds(slot_at(1, 4, 2)));
    const auto& layout = index.column_of(slot_at(1, 0, 2));
    CHECK(layout.uniform.size() == 1);
    CHECK(layout.frames.front().level == 3);

    const auto column = file->read_column(1, 2);
    REQUIRE(column);
    CHECK(column->find(3) == frame_of(9000, 5));
    CHECK(column->find(2) == frame_of(3, 9));
    CHECK(column->find(-30) == stone());
    CHECK_FALSE(column->find(1));

    tile_change next;
    next.put(slot_at(0, 0, 0), stone());
    const auto kept = file->commit(next, catalogs());
    REQUIRE(kept);
    CHECK((*kept)->regions == regions);
    CHECK((*kept)->other_sections.size() == 1);
}

TEST_CASE(
    "a voxel-only tile editor preserves ACTV and opaque sections when a chunk becomes air",
    "[storage][tile][activity]"
) {
    auto state      = std::make_shared<shared_device::state>();
    const auto slot = slot_at(1, -3, 2);
    std::vector<raw_chunk_section> sections{
        {.tag = section_tag("FUTR"), .bytes = {9, 0, 3, 0}},
        {.tag = section_tag("ACTV"), .bytes = std::vector<uint8>(64, 0)},
        {.tag = section_tag("LIQD"), .bytes = {}},
    };
    sections[1].bytes.front() = 0x81;
    sections[1].bytes.back()  = 0x40;
    {
        auto file = open_shared(state);
        REQUIRE(file);
        auto draft = model_draft::create(vec3i{64}, 16);
        REQUIRE(draft);
        REQUIRE(draft->set_voxel({1, 2, 3}, voxel{color_id{70}, material_id{2}}));
        auto packed = encode_chunk({.voxels = draft->read(), .other_sections = sections});
        REQUIRE(packed);
        tile_change change;
        change.put(slot, std::move(*packed));
        REQUIRE(file->commit(change, catalogs()));
    }
    const auto read = [](const tile_file& file) -> decoded_chunk {
        const auto column = file.read_column(1, 2);
        REQUIRE(column);
        const auto packed = column->find(-3);
        REQUIRE(packed);
        REQUIRE(packed->kind == stored_chunk_kind::data);
        auto decoded = decode_chunk(*packed, 16);
        REQUIRE(decoded);
        return std::move(*decoded);
    };
    {
        auto file = open_shared(state);
        REQUIRE(file);
        auto decoded = read(*file);
        REQUIRE_FALSE(decoded.voxels.read().voxel_at({1, 2, 3}).is_empty());
        REQUIRE(decoded.voxels.fill(voxel{}));
        auto packed = encode_chunk(decoded.source());
        REQUIRE(packed);
        tile_change change;
        change.put(slot, std::move(*packed));
        REQUIRE(file->commit(change, catalogs()));
    }
    const auto file = open_shared(state);
    REQUIRE(file);
    const auto updated = read(*file);
    CHECK(updated.voxels.read().voxel_at({1, 2, 3}).is_empty());
    CHECK(updated.other_sections == sections);
}

TEST_CASE(
    "the tile directory names data and rock", "[storage][tile][directory]"
) {
    auto file = tile_file::open(std::make_unique<memory_tile_device>(), home);
    REQUIRE(file);
    tile_change change;
    change.put(slot_at(4, 2, 5), frame_of(8, 1));
    change.put(slot_at(4, 1, 5), stone());
    auto marked          = stone();
    marked.uniform.state = voxel_state{1};
    change.put(slot_at(4, 11, 5), marked);
    const auto index = file->commit(change, {});
    REQUIRE(index);
    const auto directory = (*index)->directory();
    const auto& column   = directory.column(4, 5);
    CHECK(column.data().has(2));
    CHECK(column.data().has(11));
    CHECK(column.stone_at(1) == stone().uniform.value);
    CHECK(column.air().has(9));
    CHECK(directory.data_count() == 2);
    CHECK(directory.stone_count() == 1);
    CHECK_FALSE(column.data().has(world_chunk_max_y + 1));
}

TEST_CASE(
    "column tops live and die with the voxels they describe", "[storage][tile][tops]"
) {
    auto file = tile_file::open(std::make_unique<memory_tile_device>(), home);
    REQUIRE(file);
    top_map tops{41};
    tops.set(3, 5, top_map::none);
    tops.set(63, 63, -4096);
    tops.set(0, 0, 4095);
    tops.set_unresolved(-7);
    tops.settle();
    const auto packed = encode_top_map(tops);
    REQUIRE(packed);

    tile_change first;
    first.put(slot_at(4, 0, 5), frame_of(5000, 1));
    first.put(slot_at(4, -1, 5), frame_of(300, 2));
    first.put_tops(4, 5, *packed);
    REQUIRE(file->commit(first, {}));
    auto column = file->read_column(4, 5);
    REQUIRE(column);
    REQUIRE(column->tops());
    CHECK(*column->tops() == tops);
    CHECK(column->find(0) == frame_of(5000, 1));
    CHECK(column->find(-1) == frame_of(300, 2));

    tile_change beside;
    beside.put(slot_at(1, 0, 1), frame_of(10, 3));
    REQUIRE(file->commit(beside, {}));
    CHECK(*file->read_column(4, 5)->tops() == tops);

    tile_change voxels_only;
    voxels_only.put(slot_at(4, 0, 5), stone());
    voxels_only.erase(slot_at(4, -1, 5));
    REQUIRE(file->commit(voxels_only, {}));
    column = file->read_column(4, 5);
    REQUIRE(column);
    CHECK(column->top_bytes().empty());
    CHECK(*column->tops() == top_map{63});
    CHECK_FALSE(decode_top_map(std::vector<uint8>{1, 2, 3}));
}

TEST_CASE(
    "a foreign, older or damaged tile file is refused", "[storage][tile]"
) {
    const auto open_bytes = [](std::vector<uint8> bytes) {
        return tile_file::open(std::make_unique<memory_tile_device>(std::move(bytes)), home);
    };
    CHECK(open_bytes({'P', 'N', 'G', 0, 1, 0}).error() == store_error::malformed);
    std::vector<uint8> older{'V', 'W', 'T', 'F', 1, 0, 1, 0};
    older.resize(20000, 3);
    CHECK(open_bytes(older).error() == store_error::foreign_version);

    auto state = std::make_shared<shared_device::state>();
    auto file  = open_shared(state);
    REQUIRE(file);
    tile_change change;
    change.put(slot_at(0, 0, 0), frame_of(500, 1));
    REQUIRE(file->commit(change, catalogs()));
    CHECK(tile_file::open(std::make_unique<shared_device>(state), {0, 0}).error() ==
          store_error::malformed);

    const auto data  = file->index()->columns[0].pages.first;
    const auto index = file->index()->pages.first;
    auto torn        = state->bytes;
    torn[(data * tile_page_size) + 10] ^= 1U;
    const auto damaged = open_bytes(torn);
    REQUIRE(damaged);
    CHECK(damaged->read_column(0, 0).error() == store_error::malformed);
    CHECK(damaged->read_column(1, 0));

    auto lost = state->bytes;
    lost[(index * tile_page_size) + 10] ^= 1U;
    CHECK(open_bytes(lost).error() == store_error::malformed);
    auto cut = state->bytes;
    cut.resize(cut.size() - tile_page_size);
    CHECK(open_bytes(cut).error() == store_error::malformed);
}

TEST_CASE(
    "random writes and erases survive reopening", "[storage][tile]"
) {
    std::mt19937 random{11};
    auto state = std::make_shared<shared_device::state>();
    tile_content expected;
    for (int32 round = 0; round < 60; ++round) {
        auto file = open_shared(state);
        REQUIRE(file);
        for (int32 step = 0; step < 3; ++step) {
            const auto change = random_change(random, 12, 3, 20000);
            REQUIRE(file->commit(change, catalogs()));
            apply(expected, change);
        }
        REQUIRE(content_of(*file) == expected);
        auto reopened = open_shared(state);
        REQUIRE(reopened);
        REQUIRE(content_of(*reopened) == expected);
        REQUIRE(reopened->pages().end() == file->pages().end());
        REQUIRE(reopened->pages().free_pages() == file->pages().free_pages());
        REQUIRE(state->bytes.size() == file->file_bytes());
    }
}

TEST_CASE(
    "a write cut off at any step leaves the previous or the new state whole", "[storage][tile]"
) {
    std::mt19937 random{23};
    auto state = std::make_shared<shared_device::state>();
    tile_content expected;
    int32 kept = 0;
    int32 done = 0;
    for (int32 round = 0; round < 40; ++round) {
        const auto change = random_change(random, 9, 2, 15000);
        auto next         = expected;
        apply(next, change);
        const auto start = state->bytes;
        for (const bool tear : {false, true}) {
            for (int32 allowed = 0;; ++allowed) {
                auto crashed         = std::make_shared<shared_device::state>();
                crashed->bytes       = start;
                crashed->durable     = start;
                crashed->writes_left = allowed;
                crashed->tear        = tear;
                auto file            = open_shared(crashed);
                REQUIRE(file);
                const bool written = file->commit(change, catalogs()).has_value();
                const bool cut     = crashed->operations > allowed;

                crashed->lose_power(random);
                auto reopened = open_shared(crashed);
                INFO("round " << round << ", allowed " << allowed << ", torn " << tear);
                REQUIRE(reopened);
                const auto found = content_of(*reopened);
                REQUIRE((found == expected || found == next));
                if (written) {
                    REQUIRE(found == next);
                }
                (found == next ? done : kept) += 1;

                const auto after = random_change(random, 4, 2, 9000);
                auto follow      = found;
                apply(follow, after);
                REQUIRE(reopened->commit(after, catalogs()));
                auto again = open_shared(crashed);
                REQUIRE(again);
                REQUIRE(content_of(*again) == follow);
                if (!cut) {
                    break;
                }
            }
        }
        auto file = open_shared(state);
        REQUIRE(file);
        REQUIRE(file->commit(change, catalogs()));
        expected = std::move(next);
    }
    CHECK(kept > 40);
    CHECK(done > 40);
}

TEST_CASE(
    "rewriting the same chunks does not grow the file", "[storage][tile]"
) {
    std::mt19937 random{5};
    auto file = tile_file::open(std::make_unique<memory_tile_device>(), home);
    REQUIRE(file);
    tile_change first;
    for (int32 lz = 0; lz < tile_chunks; ++lz) {
        for (int32 lx = 0; lx < tile_chunks; ++lx) {
            for (int32 y = 0; y < 6; ++y) {
                first.put(slot_at(lx, y, lz), frame_of(1500 + (random() % 3000), 1));
            }
        }
    }
    REQUIRE(file->commit(first, catalogs()));

    uint64 peak    = file->file_bytes();
    uint64 working = 0;
    for (int32 checkpoint = 0; checkpoint < 100; ++checkpoint) {
        tile_change change;
        for (int32 i = 0; i < 10; ++i) {
            change.put(
                slot_at(i % 4, i % 6, i / 4),
                frame_of(1500 + (random() % 3000), static_cast<uint8>(checkpoint))
            );
        }
        REQUIRE(file->commit(change, catalogs()));
        uint64 live = tile_head_pages + file->index()->pages.count;
        for (const auto& column : file->index()->columns) {
            live += column.pages.count;
        }
        uint64 rewritten = file->index()->pages.count;
        for (int32 column = 0; column < 10; ++column) {
            rewritten += file->index()->columns[static_cast<std::size_t>(column)].pages.count;
        }
        working = std::max(working, (live + rewritten) * tile_page_size);
        peak    = std::max(peak, file->file_bytes());
    }
    INFO("peak " << peak << ", working " << working);
    REQUIRE(peak <= working + (10 * tile_page_size));
}
