module vw.world;

import std;
import vw.core;
import vw.ecs;

namespace vw::ecs {

namespace {

auto block_of(int32 cell) -> int32 {
    constexpr int32 side = particle_pool::block_cells;
    return cell >= 0 ? cell / side : ((cell + 1) / side) - 1;
}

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

// см. docs/ENGINE.md#частицы
auto particle_pool::is_solid_(
    const physics::voxel_field& voxels, const vec3f& at
) -> bool {
    const float32 units = voxels.cell_units();
    const vec3i cell{
        static_cast<int32>(std::floor(at.x / units)), static_cast<int32>(std::floor(at.y / units)),
        static_cast<int32>(std::floor(at.z / units))
    };
    const vec3i block{block_of(cell.x), block_of(cell.y), block_of(cell.z)};
    uint64 spread = (static_cast<uint64>(static_cast<uint32>(block.x)) * 0x9E3779B97F4A7C15ULL) ^
        (static_cast<uint64>(static_cast<uint32>(block.y)) * 0xC2B2AE3D27D4EB4FULL) ^
        (static_cast<uint64>(static_cast<uint32>(block.z)) * 0x165667B19E3779F9ULL);
    spread ^= spread >> 29U;
    const std::size_t first = static_cast<std::size_t>(spread % (held_blocks / block_ways)) * block_ways;
    const uint64 revision   = voxels.revision();

    held_block* chosen = &blocks_[first];
    for (std::size_t way = 0; way < block_ways; ++way) {
        held_block& one = blocks_[first + way];
        if (one.filled && one.block == block) {
            chosen = &one;
            break;
        }
        if (!one.filled || (chosen->filled && one.used < chosen->used)) {
            chosen = &one;
        }
    }
    if (!chosen->filled || chosen->block != block || chosen->revision != revision) {
        chosen->block    = block;
        chosen->revision = revision;
        chosen->filled   = true;
        const vec3i low  = block * block_cells;
        static_cast<void>(chosen->cells.load(
            voxels, {.low = low, .high = low + vec3i{block_cells - 1, block_cells - 1, block_cells - 1}}
        ));
        ++blocks_read_;
    }
    chosen->used = steps_;
    return chosen->cells.is_solid(cell);
}

auto particle_pool::step(
    float32 delta_time, float32 gravity, const physics::voxel_field* voxels, const physics::space* bodies
) -> void {
    constexpr float32 rest_speed_squared = rest_speed * rest_speed;
    constexpr float32 lying_slope        = 0.7f;
    ++steps_;
    blocks_read_     = 0;
    const auto solid = [&](const vec3f& at) { return voxels != nullptr && is_solid_(*voxels, at); };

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
            solid(into + vec3f{leading(speed.x), leading(speed.y), leading(speed.z)})) {
            vec3f moved   = from;
            bool grounded = false;
            const auto along = [&](float32 vec3f::* axis) {
                vec3f tried  = moved;
                tried.*axis  = into.*axis;
                vec3f face   = tried;
                face.*axis  += leading(speed.*axis);
                if (solid(face)) {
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
        // см. docs/ENGINE.md#частицы-и-тела
        if (made.meets != spatial_layer::none && bodies != nullptr && state_[slot] == flying) {
            const vec3f way   = into - from;
            const float32 far = math::length(way);
            if (far > math::epsilon) {
                const auto hit = bodies->cast_ray(
                    nullptr, from, into + (way * (half / far)), static_cast<physics::layer_mask>(made.meets)
                );
                if (hit && math::dot(hit->normal, hit->normal) > 0.5f) {
                    into                = hit->point + (hit->normal * half);
                    const float32 along = math::dot(speed, hit->normal);
                    if (along < 0.0f) {
                        speed = speed - (hit->normal * (along * (1.0f + made.bounce)));
                    }
                    if (hit->normal.y > lying_slope) {
                        speed.x *= made.slide;
                        speed.z *= made.slide;
                        if (math::dot(speed, speed) < rest_speed_squared) {
                            speed = {0.0f, 0.0f, 0.0f};
                        }
                    }
                }
            }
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
    const auto& physics = world_->system<physics_system>();
    const auto* grid    = world_->system<world_grid_system>().grid();
    if (grid == nullptr) {
        pool_.step(dt, physics.get_gravity(), nullptr, &physics.space());
        return;
    }
    const grid_voxels voxels{*grid};
    pool_.step(dt, physics.get_gravity(), &voxels, &physics.space());
}

}  // namespace vw::ecs
