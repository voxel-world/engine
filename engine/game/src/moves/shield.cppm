export module vw.game:moves.shield;

import std;

import vw.core;
import vw.ecs;
import vw.world;

export namespace vw::game {

class shield_moves_system;

struct shield_moves_component final {
    [[nodiscard]] auto is_guarding() const -> bool {
        return guarding_;
    }

    [[nodiscard]] auto get_blocked_hits() const -> uint32 {
        return blocked_hits_;
    }

    [[nodiscard]] auto get_guard_breaks() const -> uint32 {
        return guard_breaks_;
    }

private:
    friend class shield_moves_system;

    uint32 blocked_hits_ = 0;
    uint32 guard_breaks_ = 0;
    bool guarding_       = false;
};

class shield_moves_system final {
public:
    static constexpr std::string_view system_name = "shield_moves";

    explicit shield_moves_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter) -> void;
    auto revoke(ecs::entity fighter) -> void;

    auto take_hit(ecs::entity fighter) -> bool;
    auto break_guard(ecs::entity fighter) -> bool;

private:
    ecs::world* world_;
};

}  // namespace vw::game
