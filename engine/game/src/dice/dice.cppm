export module vw.game:dice;

import std;

import vw.core;
import vw.world;

// см. docs/architecture/game-combat.md#игра-и-бой
export namespace vw::game {

enum class dice_stream : uint8 {
    combat,
    projectile,
    loot,
    drops,
    app,
};

inline constexpr std::size_t dice_stream_count = std::to_underlying(dice_stream::app) + 1;

class dice final {
public:
    dice(uint64 seed, dice_stream stream);

    [[nodiscard]] auto unit() -> float32;
    [[nodiscard]] auto within(float32 low, float32 high) -> float32;
    [[nodiscard]] auto whole(uint32 least, uint32 most) -> uint32;
    [[nodiscard]] auto chance(float32 share) -> bool;
    [[nodiscard]] auto weighted(std::span<const float32> weights) -> std::size_t;

private:
    friend class dice_system;

    [[nodiscard]] auto next_() -> uint64;

    const ecs::world* clock_ = nullptr;
    uint64 seed_;
    uint64 stream_;
    uint64 tick_   = 0;
    uint64 thrown_ = 0;
};

class dice_system final {
public:
    static constexpr std::string_view system_name = "dice";

    explicit dice_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto set_seed(uint64 seed) -> void;
    [[nodiscard]] auto get_seed() const -> uint64;

    [[nodiscard]] auto dice_for(dice_stream stream) -> dice&;

private:
    uint64 seed_ = 0;
    std::vector<dice> streams_;
};

}  // namespace vw::game
