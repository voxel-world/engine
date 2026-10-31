module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {

namespace {

constexpr auto mixed(uint64 value) -> uint64 {
    value += 0x9E3779B97F4A7C15ULL;
    value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31U);
}

constexpr float32 unit_step = 1.0f / 16777216.0f;

}  // namespace

dice::dice(
    uint64 seed, dice_stream stream
)
    : seed_{seed}
    , stream_{std::to_underlying(stream)} {}

// см. docs/architecture/game-combat.md#игра-и-бой
auto dice::next_() -> uint64 {
    const uint64 tick = clock_ != nullptr ? clock_->tick_count() : 0;
    if (tick != tick_) {
        tick_   = tick;
        thrown_ = 0;
    }
    return mixed(mixed(mixed(mixed(seed_) ^ tick_) ^ stream_) ^ thrown_++);
}

auto dice::unit() -> float32 {
    return static_cast<float32>(next_() >> 40U) * unit_step;
}

auto dice::within(
    float32 low, float32 high
) -> float32 {
    return low + ((high - low) * unit());
}

auto dice::whole(
    uint32 least, uint32 most
) -> uint32 {
    if (most <= least) {
        return least;
    }
    const uint64 count = uint64{most - least} + 1;
    return least + static_cast<uint32>(((next_() >> 32U) * count) >> 32U);
}

auto dice::chance(
    float32 share
) -> bool {
    return unit() < share;
}

auto dice::weighted(
    std::span<const float32> weights
) -> std::size_t {
    float32 total = 0.0f;
    for (const float32 weight : weights) {
        total += std::max(weight, 0.0f);
    }
    if (total <= 0.0f) {
        return 0;
    }
    const float32 target = unit() * total;
    float32 reached      = 0.0f;
    std::size_t last     = 0;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        if (weights[i] <= 0.0f) {
            continue;
        }
        reached += weights[i];
        last     = i;
        if (target < reached) {
            return i;
        }
    }
    return last;
}

dice_system::dice_system(
    ecs::world& w
) {
    streams_.reserve(dice_stream_count);
    for (std::size_t i = 0; i < dice_stream_count; ++i) {
        streams_.emplace_back(seed_, static_cast<dice_stream>(i));
        streams_.back().clock_ = &w;
    }
}

auto dice_system::update(float32) -> void {}

auto dice_system::set_seed(
    uint64 seed
) -> void {
    seed_ = seed;
    for (dice& stream : streams_) {
        stream.seed_   = seed;
        stream.thrown_ = 0;
    }
}

auto dice_system::get_seed() const -> uint64 {
    return seed_;
}

auto dice_system::dice_for(
    dice_stream stream
) -> dice& {
    return streams_[std::to_underlying(stream)];
}

}  // namespace vw::game
