export module vw.testbed:probes.streaming;

import std;

import vw.core;
import vw.world;
import vw.game.worldgen;
import vw.gfx;

export namespace vw::testbed {

struct streaming_holes {
    uint32 missing_columns  = 0;
    uint32 unwritten_chunks = 0;
    uint32 unplaced_chunks  = 0;
    uint32 near_holes       = 0;
    std::optional<float32> nearest_columns;
};

// см. docs/architecture/world.md#мировая-сетка
class streaming_probe {
public:
    explicit streaming_probe(
        bool wanted
    )
        : wanted_{wanted} {}

    [[nodiscard]] auto wanted() const -> bool {
        return wanted_;
    }

    auto set_wanted(
        bool wanted
    ) -> void {
        wanted_ = wanted;
    }

    [[nodiscard]] auto last() const -> const streaming_holes& {
        return last_;
    }

    auto observe(
        const gfx::renderer& renderer,
        ecs::world& world,
        const gfx::camera& camera,
        const game::relief_noise& terrain,
        uint32 view_distance
    ) -> void;

    auto record(const gfx::renderer& renderer, const gfx::camera& camera, bool waiting) -> void;

    auto collect_report(gfx::report& out) const -> void;

private:
    struct tally {
        uint64 sum  = 0;
        uint64 peak = 0;

        auto add(
            uint64 value
        ) -> void {
            sum += value;
            peak = std::max(peak, value);
        }
    };

    [[nodiscard]] auto look_(
        const gfx::renderer& renderer,
        const ecs::world_grid& grid,
        const ecs::residency_planner& planner,
        const gfx::camera& camera,
        const game::relief_noise& terrain,
        uint32 view_distance
    ) -> streaming_holes;

    bool wanted_ = false;
    streaming_holes last_;
    std::vector<ecs::entity> queued_;

    uint64 frames_                         = 0;
    uint64 frames_holed_                   = 0;
    uint64 frames_waiting_                 = 0;
    uint64 frames_holed_without_wait_      = 0;
    uint64 frames_near_holed_without_wait_ = 0;
    std::optional<float32> nearest_without_wait_;
    tally missing_columns_;
    tally unwritten_chunks_;
    tally unplaced_chunks_;
    std::optional<float32> nearest_columns_;
    float64 nearest_sum_ = 0.0;

    uint64 meshes_written_peak_ = 0;
    uint64 meshes_placed_       = 0;
    uint64 meshes_rewritten_    = 0;
    uint64 first_placed_        = 0;
    uint64 first_rewritten_     = 0;
    float64 write_ms_           = 0.0;

    std::optional<vec3f> last_eye_;
    std::optional<std::chrono::steady_clock::time_point> first_frame_;
    std::chrono::steady_clock::time_point last_frame_;
    float64 travelled_ = 0.0;
};

}  // namespace vw::testbed
