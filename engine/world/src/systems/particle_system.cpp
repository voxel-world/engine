module vw.world;

import std;
import vw.core;
import vw.asset;
import vw.ecs;

namespace vw::ecs {

namespace {

constexpr int32 to_chunk = std::countr_zero(static_cast<uint32>(chunk::size));
constexpr int32 to_page  = std::countr_zero(static_cast<uint32>(asset::voxel_page_size));

auto filter_bit(
    const vec3i& at
) -> uint32 {
    const uint64 mixed = (static_cast<uint64>(static_cast<uint32>(at.x)) * 0x9E3779B97F4A7C15ULL) ^
        (static_cast<uint64>(static_cast<uint32>(at.y)) * 0xC2B2AE3D27D4EB4FULL) ^
        (static_cast<uint64>(static_cast<uint32>(at.z)) * 0x165667B19E3779F9ULL);
    return static_cast<uint32>(mixed >> 52);
}

auto mark(
    std::array<uint64, 64>& filter, const vec3i& at
) -> void {
    const uint32 bit = filter_bit(at);
    filter[bit >> 6] |= uint64{1} << (bit & 63U);
}

auto marked(
    const std::array<uint64, 64>& filter, const vec3i& at
) -> bool {
    const uint32 bit = filter_bit(at);
    return ((filter[bit >> 6] >> (bit & 63U)) & 1U) != 0;
}

auto shifted(
    const vec3i& at, int32 shift
) -> vec3i {
    return {at.x >> shift, at.y >> shift, at.z >> shift};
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
    open_low_.assign(capacity, vec3i{0, 0, 0});
    open_side_.assign(capacity, 0);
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

// см. docs/architecture/particles.md#система-воксельных-частиц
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
    position_[slot]  = seed.position;
    velocity_[slot]  = seed.velocity;
    anchor_[slot]    = seed.anchor;
    age_[slot]       = std::max(seed.age, 0.0f);
    kind_[slot]      = kind.index;
    look_[slot]      = seed.look;
    open_side_[slot] = 0;
    state_[slot]     = flying;
    ++alive_;
}

auto particle_pool::step(
    float32 delta_time,
    float32 gravity,
    const physics::voxel_field* voxels,
    const physics::space* bodies
) -> void {
    constexpr float32 rest_speed_squared = rest_speed * rest_speed;
    constexpr float32 lying_slope        = 0.7f;
    const float32 per_unit               = voxels != nullptr ? 1.0f / voxels->cell_units() : 1.0f;
    const auto cell_of                   = [&](const vec3f& at) {
        return vec3i{
            static_cast<int32>(std::floor(at.x * per_unit)),
            static_cast<int32>(std::floor(at.y * per_unit)),
            static_cast<int32>(std::floor(at.z * per_unit))
        };
    };
    const auto solid = [&](const vec3f& at) {
        return voxels != nullptr && voxels->solid_at(cell_of(at));
    };

    const bool forgets = forgets_;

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
            const vec3f& axis    = anchor_[slot];
            const float32 turn   = math::radians(made.spin_degrees_per_second) * delta_time;
            const float32 out_x  = from.x - axis.x;
            const float32 out_z  = from.z - axis.z;
            const float32 reach  = std::sqrt((out_x * out_x) + (out_z * out_z));
            const float32 wider  = reach > math::epsilon ?
                 (reach + (made.widen_per_second * delta_time)) / reach :
                 1.0f;
            const float32 cosine = std::cos(turn);
            const float32 sine   = std::sin(turn);
            into.x               = axis.x + (((out_x * cosine) - (out_z * sine)) * wider);
            into.z               = axis.z + (((out_x * sine) + (out_z * cosine)) * wider);
        }
        const float32 half = made.size * 0.5f;
        const auto leading = [&](float32 moving) { return moving < 0.0f ? -half : half; };
        physics::cell_probe ahead{};
        if (made.collides && voxels != nullptr) {
            const vec3i corner =
                cell_of(into + vec3f{leading(speed.x), leading(speed.y), leading(speed.z)});
            const vec3i inside = corner - open_low_[slot];
            const auto cube    = static_cast<uint32>(open_side_[slot]);
            const bool known =
                (static_cast<uint32>(inside.x) | static_cast<uint32>(inside.y) |
                 static_cast<uint32>(inside.z)) < cube;
            if (!known || (forgets && forgotten_(open_low_[slot], open_side_[slot]))) {
                ahead             = voxels->probe(corner);
                const int32 align = -ahead.open_side;
                open_side_[slot]  = ahead.open_side;
                open_low_[slot]   = {corner.x & align, corner.y & align, corner.z & align};
            }
        }
        if (ahead.solid) {
            vec3f moved      = from;
            bool grounded    = false;
            const auto along = [&](float32 vec3f::* axis) {
                vec3f tried = moved;
                tried.*axis = into.*axis;
                vec3f face  = tried;
                face.*axis += leading(speed.*axis);
                if (solid(face)) {
                    grounded    = grounded || (axis == &vec3f::y && speed.y < 0.0f);
                    speed.*axis = -(speed.*axis) * made.bounce;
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
        // см. docs/architecture/particles.md#система-воксельных-частиц
        if (ahead.fixture && bodies != nullptr && state_[slot] == flying) {
            const vec3f way   = into - from;
            const float32 far = math::length(way);
            if (far > math::epsilon) {
                const auto hit = bodies->cast_ray(
                    nullptr,
                    from,
                    into + (way * (half / far)),
                    static_cast<physics::layer_mask>(spatial_layer::fixture)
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
    clear_forgotten_();
}

// см. docs/architecture/particles.md#система-воксельных-частиц
auto particle_pool::forget_open_cubes(
    std::span<const occupancy_change> changes
) -> void {
    if (alive_ == asleep_count_ || changes.empty()) {
        return;
    }
    forgets_ = true;
    for (const occupancy_change& change : changes) {
        if (change.whole_column) {
            mark(forgotten_columns_, {change.chunk.x, 0, change.chunk.z});
            continue;
        }
        mark(forgotten_chunks_, change.chunk);
        if (change.whole_chunk) {
            mark(forgotten_whole_, change.chunk);
        } else {
            mark(forgotten_pages_, shifted(change.voxel, to_page));
        }
    }
}

auto particle_pool::forget_all_open_cubes() -> void {
    std::ranges::fill(open_side_, 0);
    clear_forgotten_();
}

auto particle_pool::clear_forgotten_() -> void {
    if (forgets_) {
        forgotten_chunks_.fill(0);
        forgotten_columns_.fill(0);
        forgotten_whole_.fill(0);
        forgotten_pages_.fill(0);
        forgets_ = false;
    }
}

auto particle_pool::forgotten_(
    const vec3i& low, int32 side
) const -> bool {
    const vec3i in_chunk = shifted(low, to_chunk);
    if (marked(forgotten_columns_, {in_chunk.x, 0, in_chunk.z})) {
        return true;
    }
    if (side > asset::voxel_page_size) {
        return marked(forgotten_chunks_, in_chunk);
    }
    return marked(forgotten_whole_, in_chunk) || marked(forgotten_pages_, shifted(low, to_page));
}

particle_system::particle_system(
    world& w
)
    : world_(&w) {}

auto particle_system::update(
    float32 dt
) -> void {
    const auto* grid = world_->system<world_grid_system>().grid();
    forget_changed_cubes_(grid);
    if (pool_.stats().alive == 0) {
        return;
    }
    const auto& physics = world_->system<physics_system>();
    if (grid == nullptr) {
        pool_.step(dt, physics.get_gravity(), nullptr, &physics.space());
        return;
    }
    const grid_voxels voxels{*grid};
    pool_.step(dt, physics.get_gravity(), &voxels, &physics.space());
}

// см. docs/architecture/particles.md#система-воксельных-частиц
auto particle_system::forget_changed_cubes_(
    const world_grid* grid
) -> void {
    const uint64 now = grid != nullptr ? grid->occupancy_serial() : 0;
    if (grid == nullptr || grid != seen_grid_) {
        pool_.forget_all_open_cubes();
    } else if (now != seen_serial_) {
        const auto changes = grid->occupancy_changes_since(seen_serial_);
        if (changes) {
            pool_.forget_open_cubes(*changes);
        } else {
            pool_.forget_all_open_cubes();
        }
    }
    seen_grid_   = grid;
    seen_serial_ = now;
}

}  // namespace vw::ecs
