module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::chunk_slot;
using ::vw::content::decode_chunk;
using ::vw::content::tile_of_chunk;

namespace {

constexpr log::log_category lc_reader{"chunk_reader"};

}  // namespace

auto decode_stored_chunk(
    const ::vw::content::tile_image& image, vec3i chunk, int32 world_units_per_voxel
) -> std::expected<std::optional<terrain_chunk_draft>, ::vw::content::store_error> {
    const auto slot = chunk_slot(chunk);
    if (!slot) {
        return std::optional<terrain_chunk_draft>{};
    }
    const auto* stored = image.find(*slot);
    if (stored == nullptr) {
        return std::optional<terrain_chunk_draft>{};
    }
    auto decoded = decode_chunk(stored->chunk, world_units_per_voxel);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    return std::optional<terrain_chunk_draft>{terrain_chunk_draft{
        .coord    = chunk,
        .voxels   = std::move(decoded->voxels),
        .cover    = std::move(decoded->cover),
        .sky      = std::move(decoded->sky),
        .fixtures = std::move(decoded->fixtures),
    }};
}

chunk_reader::chunk_reader(
    std::shared_ptr<::vw::content::world_store> store,
    task_executor& jobs,
    int32 world_units_per_voxel
)
    : store_{std::move(store)}
    , units_{world_units_per_voxel}
    , jobs_{jobs, [this](uint32, vec3i chunk) { read_(chunk); }} {}

chunk_reader::~chunk_reader() {
    {
        const std::scoped_lock lock{gate_->mutex};
        gate_->open = false;
    }
    jobs_.close();
    jobs_.wait();
}

auto chunk_reader::request(
    vec3i chunk
) -> bool {
    {
        const std::scoped_lock lock{mutex_};
        if (!pending_.insert(chunk).second) {
            return false;
        }
    }
    if (!jobs_.submit(chunk)) {
        const std::scoped_lock lock{mutex_};
        pending_.erase(chunk);
        return false;
    }
    return true;
}

auto chunk_reader::wait_idle() -> void {
    for (;;) {
        jobs_.wait();
        const std::scoped_lock lock{mutex_};
        if (pending_.size() == completed_.size()) {
            return;
        }
        bool parked = true;
        for (const vec3i chunk : pending_) {
            if (std::ranges::none_of(completed_, [&](const chunk_arrival& done) {
                    return done.coord == chunk;
                })) {
                parked = parked && store_->is_held(tile_of_chunk(chunk));
            }
        }
        if (parked) {
            return;
        }
    }
}

auto chunk_reader::try_pop() -> std::optional<chunk_arrival> {
    const std::scoped_lock lock{mutex_};
    if (completed_.empty()) {
        return std::nullopt;
    }
    auto arrival = std::move(completed_.front());
    completed_.pop_front();
    pending_.erase(arrival.coord);
    return arrival;
}

auto chunk_reader::is_pending(
    vec3i chunk
) const -> bool {
    const std::scoped_lock lock{mutex_};
    return pending_.contains(chunk);
}

auto chunk_reader::pending_count() const -> uint32 {
    const std::scoped_lock lock{mutex_};
    return static_cast<uint32>(pending_.size());
}

auto chunk_reader::stats() const -> chunk_reader_stats {
    const std::scoped_lock lock{mutex_};
    auto copy    = stats_;
    copy.pending = static_cast<uint32>(pending_.size());
    return copy;
}

auto chunk_reader::finish_(
    chunk_arrival arrival
) -> void {
    const std::scoped_lock lock{mutex_};
    if (arrival.failed) {
        ++stats_.failures;
    } else if (arrival.chunk) {
        ++stats_.chunks_read;
    } else {
        ++stats_.known_air;
    }
    completed_.push_back(std::move(arrival));
}

auto chunk_reader::read_(
    vec3i chunk
) -> void {
    const auto tile = tile_of_chunk(chunk);
    if (store_->defer_while_held(tile, [this, gate = gate_, chunk] {
            const std::scoped_lock lock{gate->mutex};
            if (gate->open) {
                static_cast<void>(jobs_.submit(chunk));
            }
        })) {
        const std::scoped_lock lock{mutex_};
        ++stats_.deferred;
        return;
    }

    const auto started = std::chrono::steady_clock::now();
    auto stored        = store_->load_tile(tile);
    if (!stored) {
        log::error(
            lc_reader,
            "tile {}.{} cannot be read: {}",
            tile.x,
            tile.y,
            ::vw::content::describe(stored.error())
        );
        finish_({.coord = chunk, .chunk = std::nullopt, .failed = true});
        return;
    }
    if (!*stored) {
        finish_({.coord = chunk, .chunk = std::nullopt, .failed = false});
        return;
    }
    auto decoded = decode_stored_chunk(**stored, chunk, units_);
    if (!decoded) {
        log::error(
            lc_reader,
            "chunk {} {} {} is damaged: {}",
            chunk.x,
            chunk.y,
            chunk.z,
            ::vw::content::describe(decoded.error())
        );
        finish_({.coord = chunk, .chunk = std::nullopt, .failed = true});
        return;
    }
    {
        const std::scoped_lock lock{mutex_};
        stats_.last_read_us =
            std::chrono::duration<float32, std::micro>(std::chrono::steady_clock::now() - started)
                .count();
    }
    finish_({.coord = chunk, .chunk = std::move(*decoded), .failed = false});
}

}  // namespace vw::ecs
