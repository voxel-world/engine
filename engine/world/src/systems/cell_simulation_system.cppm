export module vw.world:systems.cell_simulation;

import std;
import vw.core;

export namespace vw::ecs {
class world;

struct cell_simulation_settings {
    uint32 pages_per_tick  = 64;
    uint32 moves_per_tick  = 2048;
    bool enabled           = true;
    bool stagger           = true;
    uint32 checks_per_tick = 2048;
    uint32 starts_per_tick = 512;
};

struct cell_simulation_stats {
    uint64 moves          = 0;
    uint64 pages          = 0;
    uint64 jobs           = 0;
    uint64 retries        = 0;
    uint64 checks         = 0;
    uint64 starts         = 0;
    uint64 late_moves     = 0;
    uint32 ready_pages    = 0;
    uint32 deferred_pages = 0;
};

class cell_simulation_system {
public:
    static constexpr std::string_view system_name = "cell_simulation";
    explicit cell_simulation_system(
        world& w
    )
        : world_{&w} {}
    auto update(float32 dt) -> void;
    [[nodiscard]] auto stats() const -> const cell_simulation_stats& {
        return stats_;
    }
    [[nodiscard]] auto settings() -> cell_simulation_settings& {
        return settings_;
    }

private:
    world* world_;
    cell_simulation_settings settings_;
    cell_simulation_stats stats_;
};
}  // namespace vw::ecs
