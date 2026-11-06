export module vw.world:systems.particle;

import std;

import vw.core;
import vw.ecs;
import vw.physics;
import :grid;
import :spatial;

// см. docs/architecture/particles.md#система-воксельных-частиц
export namespace vw::ecs {

class world;

struct particle_recipe final {
    float32 seconds                 = 1.0f;
    float32 fade_seconds            = 0.25f;
    float32 size                    = 1.0f;
    float32 gravity_scale           = 1.0f;
    float32 drag_per_second         = 0.0f;
    float32 bounce                  = 0.25f;
    float32 slide                   = 0.6f;
    float32 glow                    = 0.0f;
    bool collides                   = true;
    float32 size_at_end             = 0.0f;
    float32 spin_degrees_per_second = 0.0f;
    float32 widen_per_second        = 0.0f;
};

struct particle_kind final {
    uint16 index = 0;

    [[nodiscard]] auto operator==(const particle_kind&) const -> bool = default;
};

struct particle_seed final {
    vec3f position{0.0f, 0.0f, 0.0f};
    vec3f velocity{0.0f, 0.0f, 0.0f};
    voxel look;
    float32 age = 0.0f;
    vec3f anchor{0.0f, 0.0f, 0.0f};
};

struct particle_stats final {
    uint32 alive    = 0;
    uint32 asleep   = 0;
    uint32 capacity = 0;
};

class particle_pool final {
public:
    static constexpr uint32 default_capacity = 16384;
    static constexpr float32 rest_speed      = 12.0f;

    explicit particle_pool(uint32 capacity = default_capacity);

    auto resize(uint32 capacity) -> void;
    auto clear() -> void;

    [[nodiscard]] auto add_recipe(const particle_recipe& recipe) -> particle_kind;
    [[nodiscard]] auto recipe(
        particle_kind kind
    ) const -> const particle_recipe& {
        return recipes_[kind.index];
    }

    auto spawn(particle_kind kind, const particle_seed& seed) -> void;
    // см. docs/architecture/particles.md#система-воксельных-частиц
    auto step(
        float32 delta_time,
        float32 gravity,
        const physics::voxel_field* voxels,
        const physics::space* bodies
    ) -> void;

    // см. docs/architecture/particles.md#система-воксельных-частиц
    auto forget_open_cubes(std::span<const occupancy_change> changes) -> void;
    auto forget_all_open_cubes() -> void;

    [[nodiscard]] auto slot_count() const -> uint32 {
        return used_;
    }

    [[nodiscard]] auto is_alive(
        uint32 slot
    ) const -> bool {
        return state_[slot] != dead;
    }

    [[nodiscard]] auto is_asleep(
        uint32 slot
    ) const -> bool {
        return state_[slot] == asleep;
    }

    [[nodiscard]] auto position(
        uint32 slot
    ) const -> const vec3f& {
        return position_[slot];
    }

    [[nodiscard]] auto velocity(
        uint32 slot
    ) const -> const vec3f& {
        return velocity_[slot];
    }

    [[nodiscard]] auto look(
        uint32 slot
    ) const -> voxel {
        return look_[slot];
    }

    [[nodiscard]] auto glow(
        uint32 slot
    ) const -> float32 {
        return recipes_[kind_[slot]].glow;
    }

    [[nodiscard]] auto shown_size(
        uint32 slot
    ) const -> float32 {
        const particle_recipe& made = recipes_[kind_[slot]];
        const float32 left          = made.seconds - age_[slot];
        const float32 grown         = made.size_at_end > 0.0f ?
                    made.size + ((made.size_at_end - made.size) * (age_[slot] / made.seconds)) :
                    made.size;
        return made.fade_seconds > 0.0f && left < made.fade_seconds ?
            grown * (left / made.fade_seconds) :
            grown;
    }

    [[nodiscard]] auto stats() const -> particle_stats {
        return {
            .alive = alive_, .asleep = asleep_count_, .capacity = static_cast<uint32>(state_.size())
        };
    }

private:
    static constexpr uint8 dead   = 0;
    static constexpr uint8 flying = 1;
    static constexpr uint8 asleep = 2;

    auto retire_(uint32 slot) -> void;
    auto clear_forgotten_() -> void;
    [[nodiscard]] auto forgotten_(const vec3i& low, int32 side) const -> bool;

    std::vector<particle_recipe> recipes_;
    std::vector<vec3f> position_;
    std::vector<vec3f> velocity_;
    std::vector<vec3f> anchor_;
    std::vector<float32> age_;
    std::vector<uint16> kind_;
    std::vector<voxel> look_;
    std::vector<uint8> state_;
    std::vector<vec3i> open_low_;
    std::vector<int32> open_side_;
    std::array<uint64, 64> forgotten_chunks_{};
    std::array<uint64, 64> forgotten_columns_{};
    std::array<uint64, 64> forgotten_whole_{};
    std::array<uint64, 64> forgotten_pages_{};
    bool forgets_        = false;
    uint32 next_         = 0;
    uint32 used_         = 0;
    uint32 alive_        = 0;
    uint32 asleep_count_ = 0;
};

class particle_system final {
public:
    static constexpr std::string_view system_name = "particle";

    explicit particle_system(world& w);

    auto update(float32 dt) -> void;

    [[nodiscard]] auto pool() -> particle_pool& {
        return pool_;
    }

    [[nodiscard]] auto pool() const -> const particle_pool& {
        return pool_;
    }

private:
    auto forget_changed_cubes_(const world_grid* grid) -> void;

    world* world_;
    particle_pool pool_;
    const world_grid* seen_grid_ = nullptr;
    uint64 seen_serial_          = 0;
};

}  // namespace vw::ecs
