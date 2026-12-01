import std;

import vw.core;

using namespace vw;

namespace {

using bench_clock = std::chrono::steady_clock;

template <typename Value>
auto checked(
    std::expected<Value, vw::content::model_error> result
) -> Value {
    if (!result) {
        throw std::runtime_error("model store benchmark operation failed");
    }
    return std::move(*result);
}

auto checked(
    std::expected<void, vw::content::model_error> result
) -> void {
    if (!result) {
        throw std::runtime_error("model store benchmark operation failed");
    }
}

template <typename Operation>
auto timed(
    uint32 count, Operation operation
) -> float64 {
    const auto start = bench_clock::now();
    for (uint32 i = 0; i < count; ++i) {
        operation(i);
    }
    return std::chrono::duration<float64, std::micro>(bench_clock::now() - start).count() /
        static_cast<float64>(count);
}

auto run(
    int32 side
) -> void {
    vw::content::model_store store;
    auto builder = checked(vw::content::model_draft::create({side, side, side}, 16));
    for (int32 z = 0; z < side; ++z) {
        for (int32 y = 0; y < side; ++y) {
            for (int32 x = 0; x < side; ++x) {
                const uint8 alternate = static_cast<uint8>((x + y + z) % 2);
                const voxel value{
                    color_id{static_cast<uint8>(3 + alternate)},
                    material_id{static_cast<uint8>(4 + alternate)}
                };
                const voxel_state state{static_cast<uint8>(1 + alternate)};
                checked(builder.set_voxel({x, y, z}, value));
                checked(builder.set_state({x, y, z}, state));
            }
        }
    }
    auto owner                = checked(store.create_dynamic(std::move(builder)));
    const auto handle         = owner.handle();
    uint64 checksum           = 0;
    const float64 acquire_us  = timed(10000, [&](uint32) {
        auto view = checked(handle.read());
        checksum += view.state_at({0, 0, 0}).bits;
    });
    const float64 snapshot_us = timed(128, [&](uint32) {
        auto snapshot = checked(handle.snapshot());
        checksum += snapshot.read().state_at({0, 0, 0}).bits;
    });
    const float64 clone_us    = timed(128, [&](uint32) {
        auto copy = checked(vw::content::copy_draft(checked(handle.read())));
        checksum += static_cast<uint64>(copy.read().size().x);
    });
    const float64 abort_us    = timed(1000, [&](uint32) { auto edit = checked(owner.edit()); });
    std::vector<vw::content::model_snapshot> retained;
    retained.reserve(129);
    retained.push_back(checked(handle.snapshot()));
    const float64 commit_us = timed(128, [&](uint32 i) {
        auto edit             = checked(owner.edit());
        const uint8 alternate = static_cast<uint8>(i % 2);
        checked(edit.set_voxel(
            {0, 0, 0},
            {color_id{static_cast<uint8>(9 + alternate)},
             material_id{static_cast<uint8>(10 + alternate)}}
        ));
        checked(edit.set_state({0, 0, 0}, voxel_state{static_cast<uint8>(12 + alternate)}));
        checksum += checked(edit.commit());
        retained.push_back(checked(handle.snapshot()));
    });
    const auto pinned       = ::vw::content::model_diagnostics::inspect(store);
    retained.clear();
    const auto released = ::vw::content::model_diagnostics::inspect(store);
    std::println(
        "side={} read_us={:.3f} snapshot_us={:.3f} copy_draft_us={:.3f} "
        "begin_abort_us={:.3f} cow_edit_publish_pin_us={:.3f}",
        side,
        acquire_us,
        snapshot_us,
        clone_us,
        abort_us,
        commit_us
    );
    std::println(
        "retained_roots={} released_roots={} color_pages={}/{} material_pages={}/{} "
        "state_pages={}/{} copied_pages={},{},{} root_directory_bytes={} checksum={}",
        pinned.live_roots,
        released.live_roots,
        pinned.unique_dense_pages[0],
        released.unique_dense_pages[0],
        pinned.unique_dense_pages[1],
        released.unique_dense_pages[1],
        pinned.unique_dense_pages[2],
        released.unique_dense_pages[2],
        pinned.copied_pages[0],
        pinned.copied_pages[1],
        pinned.copied_pages[2],
        pinned.root_directory_bytes,
        checksum
    );
}

}  // namespace

auto main() -> int {
    for (const int32 side : {8, 32, 64}) {
        run(side);
    }
    return 0;
}
