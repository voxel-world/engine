module vw.world;

import std;
import vw.core;
import vw.ecs;

namespace vw::ecs {

namespace {

class ground_probe final {
public:
    explicit ground_probe(const world_grid* grid)
        : grid_(grid)
        , units_(grid != nullptr ? grid->world_units_per_voxel() : 1) {}

    [[nodiscard]] auto is_solid(const vec3f& at) -> bool {
        if (grid_ == nullptr) {
            return false;
        }
        const vec3i world_pos{
            static_cast<int32>(std::floor(at.x)), static_cast<int32>(std::floor(at.y)),
            static_cast<int32>(std::floor(at.z))
        };
        const vec3i coord = grid_->world_to_chunk_coord(world_pos);
        if (!held_known_ || coord != held_coord_) {
            held_       = grid_->find_chunk(coord);
            held_coord_ = coord;
            held_known_ = true;
        }
        return held_ != nullptr && !held_->get_voxel(grid_->world_to_local_coord(world_pos) / units_).is_empty();
    }

private:
    const world_grid* grid_;
    int32 units_;
    const chunk* held_ = nullptr;
    vec3i held_coord_{0, 0, 0};
    bool held_known_ = false;
};

}  // namespace

particle_pool::particle_pool(
    uint32 capacity
) {
    resize(capacity);
}

auto particle_pool::resize(
    uint32 capacity
) -> void {
    position_.assign(capacity, vec3f{0.0f, 0.0f, 0.0f});
    velocity_.assign(capacity, vec3f{0.0f, 0.0f, 0.0f});
    anchor_.assign(capacity, vec3f{0.0f, 0.0f, 0.0f});
    age_.assign(capacity, 0.0f);
    kind_.assign(capacity, 0);
    look_.assign(capacity, voxel{});
    state_.assign(capacity, dead);
    clear();
}

auto particle_pool::clear() -> void {
    std::ranges::fill(state_, dead);
    next_         = 0;
    used_         = 0;
    alive_        = 0;
    asleep_count_ = 0;
}

auto particle_pool::add_recipe(
    const particle_recipe& recipe
) -> particle_kind {
    recipes_.push_back(recipe);
    return {.index = static_cast<uint16>(recipes_.size() - 1)};
}

auto particle_pool::retire_(
    uint32 slot
) -> void {
    if (state_[slot] == asleep) {
        --asleep_count_;
    }
    if (state_[slot] != dead) {
        --alive_;
    }
    state_[slot] = dead;
}

// см. docs/ENGINE.md#частицы
auto particle_pool::spawn(
    particle_kind kind, const particle_seed& seed
) -> void {
    if (state_.empty() || kind.index >= recipes_.size()) {
        return;
    }
    const uint32 slot = next_;
    next_             = (next_ + 1) % static_cast<uint32>(state_.size());
    used_             = std::max(used_, slot + 1);

    retire_(slot);
    position_[slot] = seed.position;
    velocity_[slot] = seed.velocity;
    anchor_[slot]   = seed.anchor;
    age_[slot]      = std::max(seed.age, 0.0f);
    kind_[slot]     = kind.index;
    look_[slot]     = seed.look;
    state_[slot]    = flying;
    ++alive_;
}

auto particle_pool::step(
    float32 delta_time, float32 gravity, const world_grid* grid
) -> void {
    ground_probe ground{grid};
    constexpr float32 rest_speed_squared = rest_speed * rest_speed;

    for (uint32 slot = 0; slot < used_; ++slot) {
        if (state_[slot] == dead) {
            continue;
        }
        const particle_recipe& made = recipes_[kind_[slot]];
        age_[slot] += delta_time;
        if (age_[slot] >= made.seconds) {
            retire_(slot);
            continue;
        }
        if (state_[slot] == asleep) {
            continue;
        }

        vec3f speed = velocity_[slot];
        speed.y += gravity * made.gravity_scale * delta_time;
        speed = speed * (1.0f / (1.0f + (made.drag_per_second * delta_time)));

        const vec3f from = position_[slot];
        vec3f into       = from + (speed * delta_time);
        if (made.spin_degrees_per_second != 0.0f) {
            const vec3f& axis   = anchor_[slot];
            const float32 turn  = math::radians(made.spin_degrees_per_second) * delta_time;
            const float32 out_x = from.x - axis.x;
            const float32 out_z = from.z - axis.z;
            const float32 reach = std::sqrt((out_x * out_x) + (out_z * out_z));
            const float32 wider = reach > math::epsilon ? (reach + (made.widen_per_second * delta_time)) / reach : 1.0f;
            const float32 cosine = std::cos(turn);
            const float32 sine   = std::sin(turn);
            into.x = axis.x + (((out_x * cosine) - (out_z * sine)) * wider);
            into.z = axis.z + (((out_x * sine) + (out_z * cosine)) * wider);
        }
        const float32 half = made.size * 0.5f;
        const auto leading = [&](float32 moving) { return moving < 0.0f ? -half : half; };
        if (made.collides &&
            ground.is_solid(into + vec3f{leading(speed.x), leading(speed.y), leading(speed.z)})) {
            vec3f moved   = from;
            bool grounded = false;
            const auto along = [&](float32 vec3f::* axis) {
                vec3f tried  = moved;
                tried.*axis  = into.*axis;
                vec3f face   = tried;
                face.*axis  += leading(speed.*axis);
                if (ground.is_solid(face)) {
                    grounded     = grounded || (axis == &vec3f::y && speed.y < 0.0f);
                    speed.*axis  = -(speed.*axis) * made.bounce;
                } else {
                    moved = tried;
                }
            };
            along(&vec3f::y);
            along(&vec3f::x);
            along(&vec3f::z);
            if (grounded) {
                speed.x *= made.slide;
                speed.z *= made.slide;
                if (math::dot(speed, speed) < rest_speed_squared) {
                    speed        = {0.0f, 0.0f, 0.0f};
                    state_[slot] = asleep;
                    ++asleep_count_;
                }
            }
            into = moved;
        }
        position_[slot] = into;
        velocity_[slot] = speed;
    }
}

particle_system::particle_system(
    world& w
)
    : world_(&w) {}

auto particle_system::update(
    float32 dt
) -> void {
    if (pool_.stats().alive == 0) {
        return;
    }
    pool_.step(dt, world_->system<physics_system>().get_gravity(), world_->system<world_grid_system>().grid());
}

}  // namespace vw::ecs
