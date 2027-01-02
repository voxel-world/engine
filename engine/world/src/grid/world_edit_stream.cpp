module vw.world;

import std;
import vw.core;

namespace vw::ecs {
namespace {
auto entry_count(
    const world_edit_batch& batch
) -> std::size_t {
    auto entries = batch.cells.size() + batch.moves.size() + batch.cover.size() +
        batch.fixtures.size() + batch.chunks.size();
    for (const auto& chunk : batch.chunks) {
        entries += chunk.active_cells.size() + chunk.surface_cells.size();
    }
    return entries;
}
}  // namespace

auto world_edit_stream::since(
    uint64 position
) const -> std::optional<std::span<const world_edit_batch>> {
    if (position < first_ || position > serial()) {
        return std::nullopt;
    }
    return std::span{batches_}.subspan(static_cast<std::size_t>(position - first_));
}

auto world_edit_stream::publish(
    world_edit_batch& batch
) -> void {
    constexpr std::size_t max_entries = 65536;
    constexpr std::size_t max_batches = 512;
    const auto incoming               = entry_count(batch);
    if (!incoming) {
        return;
    }
    if (batches_.size() >= max_batches || entries_ + incoming > max_entries) {
        std::size_t gone = 0;
        while (
            gone < batches_.size() &&
            (batches_.size() - gone > max_batches / 2 || entries_ + incoming > max_entries / 2)
        ) {
            entries_ -= entry_count(batches_[gone++]);
        }
        first_ += gone;
        batches_.erase(batches_.begin(), batches_.begin() + static_cast<std::ptrdiff_t>(gone));
    }
    entries_ += incoming;
    batches_.push_back(std::move(batch));
    batch = {};
}
}  // namespace vw::ecs
