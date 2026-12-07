module vw.gfx;

import std;
import vw.core;

namespace vw::gfx {
namespace {

auto sign_of(
    float32 value
) -> float32 {
    return value >= 0.0F ? 1.0F : -1.0F;
}

auto cells_of(
    uint32 size_class
) -> uint32 {
    return 1U << (2U * size_class);
}

auto class_columns(
    uint32 size_class
) -> int32 {
    return shadow_cells_x >> size_class;
}

auto class_rows(
    uint32 size_class
) -> int32 {
    return shadow_cells_y >> size_class;
}

auto sphere_touches(
    vec3f centre, float32 radius, const vec3f& low, const vec3f& high
) -> bool {
    const vec3f nearest{
        std::clamp(centre.x, low.x, high.x),
        std::clamp(centre.y, low.y, high.y),
        std::clamp(centre.z, low.z, high.z),
    };
    const vec3f apart = centre - nearest;
    return math::dot(apart, apart) <= radius * radius;
}

auto shadow_moved(
    const gpu_light_source& before, const gpu_light_source& after
) -> bool {
    return before.centre != after.centre || before.low != after.low || before.high != after.high ||
        before.reach != after.reach;
}

auto mix_pose(
    uint64 value
) -> uint64 {
    value += 0x9E3779B97F4A7C15ULL;
    value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31U);
}

}  // namespace

auto octahedral_encode(
    vec3f direction
) -> vec2f {
    const float32 sum = std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z);
    const vec2f flat{direction.x / sum, direction.y / sum};
    if (direction.z >= 0.0F) {
        return flat;
    }
    return {
        (1.0F - std::abs(flat.y)) * sign_of(flat.x),
        (1.0F - std::abs(flat.x)) * sign_of(flat.y),
    };
}

auto octahedral_decode(
    vec2f point
) -> vec3f {
    vec3f direction{point.x, point.y, 1.0F - std::abs(point.x) - std::abs(point.y)};
    const float32 fold = std::max(-direction.z, 0.0F);
    direction.x += direction.x >= 0.0F ? -fold : fold;
    direction.y += direction.y >= 0.0F ? -fold : fold;
    return math::normalize(direction);
}

auto shadow_texel_direction(
    int32 side, vec2i texel
) -> vec3f {
    const auto size = static_cast<float32>(side);
    return octahedral_decode({
        (((static_cast<float32>(texel.x) + 0.5F) / size) * 2.0F) - 1.0F,
        (((static_cast<float32>(texel.y) + 0.5F) / size) * 2.0F) - 1.0F,
    });
}

auto shadow_texel_of(
    int32 side, vec3f direction
) -> vec2i {
    const vec2f point = octahedral_encode(direction);
    const auto size   = static_cast<float32>(side);
    return {
        std::clamp(static_cast<int32>(std::floor(((point.x * 0.5F) + 0.5F) * size)), 0, side - 1),
        std::clamp(static_cast<int32>(std::floor(((point.y * 0.5F) + 0.5F) * size)), 0, side - 1),
    };
}

auto shadow_wrap_texel(
    int32 side, vec2i texel
) -> vec2i {
    if (texel.x < 0) {
        texel = {-1 - texel.x, side - 1 - texel.y};
    } else if (texel.x >= side) {
        texel = {(2 * side) - 1 - texel.x, side - 1 - texel.y};
    }
    if (texel.y < 0) {
        texel = {side - 1 - texel.x, -1 - texel.y};
    } else if (texel.y >= side) {
        texel = {side - 1 - texel.x, (2 * side) - 1 - texel.y};
    }
    return {std::clamp(texel.x, 0, side - 1), std::clamp(texel.y, 0, side - 1)};
}

auto shadow_range_of(
    const gpu_light_source& source
) -> float32 {
    float32 farthest = 0.0F;
    for (uint32 corner = 0; corner < 8; ++corner) {
        const vec3f at{
            (corner & 1U) != 0 ? source.high.x : source.low.x,
            (corner & 2U) != 0 ? source.high.y : source.low.y,
            (corner & 4U) != 0 ? source.high.z : source.low.z,
        };
        farthest = std::max(farthest, math::length(at - source.centre));
    }
    return source.reach + farthest;
}

auto shadow_class_for(
    float32 distance, std::optional<uint32> current, const shadow_settings& settings
) -> uint32 {
    const auto& bounds = settings.class_distance;
    const auto lower   = [&](uint32 size_class) -> float32 {
        const uint32 below = shadow_size_classes - 1 - size_class;
        return below == 0 ? 0.0F : bounds[below - 1];
    };
    const auto upper = [&](uint32 size_class) -> float32 {
        const uint32 below = shadow_size_classes - 1 - size_class;
        return below == bounds.size() ? std::numeric_limits<float32>::infinity() : bounds[below];
    };

    if (current.has_value()) {
        const float32 low  = lower(*current) * (1.0F - settings.hysteresis);
        const float32 high = upper(*current) * (1.0F + settings.hysteresis);
        if (distance >= low && distance < high) {
            return *current;
        }
    }

    for (uint32 size_class = shadow_size_classes; size_class-- > 0;) {
        if (distance < upper(size_class)) {
            return size_class;
        }
    }
    return 0;
}

shadow_tile_allocator::shadow_tile_allocator() {
    constexpr uint32 top = shadow_size_classes - 1;
    const int32 count    = class_columns(top) * class_rows(top);
    for (int32 index = 0; index < count; ++index) {
        free_[top].insert(static_cast<uint32>(index));
    }
    free_cells_ = static_cast<uint32>(count) * cells_of(top);
}

auto shadow_tile_allocator::index_of_(
    shadow_place place
) -> uint32 {
    const int32 step = 1 << place.size_class;
    return static_cast<uint32>(
        (place.x / step) + ((place.y / step) * class_columns(place.size_class))
    );
}

auto shadow_tile_allocator::place_of_(
    uint32 index, uint32 size_class
) -> shadow_place {
    const int32 step    = 1 << size_class;
    const int32 columns = class_columns(size_class);
    const auto at       = static_cast<int32>(index);
    return {.x = (at % columns) * step, .y = (at / columns) * step, .size_class = size_class};
}

auto shadow_tile_allocator::take(
    uint32 size_class
) -> std::optional<shadow_place> {
    auto& spare = free_[size_class];
    if (!spare.empty()) {
        const uint32 index = *spare.begin();
        spare.erase(spare.begin());
        free_cells_ -= cells_of(size_class);
        return place_of_(index, size_class);
    }

    if (size_class + 1 >= shadow_size_classes) {
        return std::nullopt;
    }
    const std::optional<shadow_place> parent = take(size_class + 1);
    if (!parent.has_value()) {
        return std::nullopt;
    }

    const int32 step = 1 << size_class;
    for (int32 child = 1; child < 4; ++child) {
        const shadow_place part{
            .x          = parent->x + ((child & 1) * step),
            .y          = parent->y + ((child >> 1) * step),
            .size_class = size_class,
        };
        spare.insert(index_of_(part));
        free_cells_ += cells_of(size_class);
    }
    return shadow_place{.x = parent->x, .y = parent->y, .size_class = size_class};
}

auto shadow_tile_allocator::give_back(
    shadow_place place
) -> void {
    auto& spare = free_[place.size_class];
    spare.insert(index_of_(place));
    free_cells_ += cells_of(place.size_class);

    if (place.size_class + 1 >= shadow_size_classes) {
        return;
    }

    const int32 wide = 1 << (place.size_class + 1);
    const int32 step = 1 << place.size_class;
    const shadow_place parent{
        .x          = (place.x / wide) * wide,
        .y          = (place.y / wide) * wide,
        .size_class = place.size_class + 1,
    };

    std::array<uint32, 4> siblings{};
    for (int32 child = 0; child < 4; ++child) {
        siblings[static_cast<std::size_t>(child)] = index_of_({
            .x          = parent.x + ((child & 1) * step),
            .y          = parent.y + ((child >> 1) * step),
            .size_class = place.size_class,
        });
        if (!spare.contains(siblings[static_cast<std::size_t>(child)])) {
            return;
        }
    }

    for (const uint32 sibling : siblings) {
        spare.erase(sibling);
    }
    free_cells_ -= 4 * cells_of(place.size_class);
    give_back(parent);
}

auto shadow_tile_planner::release_(
    slot& held
) -> void {
    if (held.place.has_value()) {
        allocator_.give_back(*held.place);
        held.place.reset();
    }
    held.world_ready   = false;
    held.objects_ready = false;
    held.world_dirty   = true;
    held.objects_dirty = true;
}

auto shadow_tile_planner::place_of(
    uint32 record
) const -> std::optional<shadow_place> {
    return record < slots_.size() ? slots_[record].place : std::nullopt;
}

auto shadow_tile_planner::plan(
    std::span<const gpu_light_source> records,
    vec3f eye,
    std::span<const shadow_box> changed,
    std::span<const shadow_object> objects,
    const shadow_settings& settings
) -> void {
    stats_ = {};
    jobs_.clear();

    for (std::size_t index = records.size(); index < slots_.size(); ++index) {
        release_(slots_[index]);
    }
    slots_.resize(records.size());

    order_.clear();
    for (uint32 index = 0; index < records.size(); ++index) {
        slot& held                     = slots_[index];
        const gpu_light_source& source = records[index];

        const float32 range    = source.reach > 0.0F ? shadow_range_of(source) : 0.0F;
        const float32 distance = math::length(source.centre - eye);
        if (source.reach <= 0.0F || distance - range >= settings.reach) {
            release_(held);
            held = slot{};
            continue;
        }

        if (!held.wanted || shadow_moved(held.source, source)) {
            held.world_ready   = false;
            held.objects_ready = false;
            held.world_dirty   = true;
            held.objects_dirty = true;
        }
        held.source   = source;
        held.range    = range;
        held.distance = distance;
        held.wanted   = true;
        order_.push_back(index);
    }
    stats_.wanted = static_cast<uint32>(order_.size());

    for (const uint32 index : order_) {
        slot& held = slots_[index];
        for (const shadow_box& box : changed) {
            if (sphere_touches(held.source.centre, held.range, box.low, box.high)) {
                held.world_dirty = true;
                break;
            }
        }

        uint64 pose = 0;
        bool near   = false;
        for (const shadow_object& object : objects) {
            if (sphere_touches(held.source.centre, held.range, object.low, object.high)) {
                near = true;
                pose += mix_pose(object.pose);
            }
        }
        if (pose != held.pose || near != held.has_objects) {
            held.objects_dirty = true;
            if (!near) {
                held.objects_ready = false;
            }
        }
        held.pose        = pose;
        held.has_objects = near;
    }

    std::ranges::sort(order_, [&](uint32 a, uint32 b) {
        return slots_[a].distance < slots_[b].distance;
    });

    std::size_t victim = order_.size();
    for (std::size_t at = 0; at < victim; ++at) {
        slot& held = slots_[order_[at]];
        const std::optional<uint32> current =
            held.place.has_value() ? std::optional{held.place->size_class} : std::nullopt;
        const uint32 wanted = shadow_class_for(held.distance, current, settings);
        if (held.place.has_value() && held.place->size_class == wanted) {
            continue;
        }
        release_(held);

        uint32 size_class = wanted;
        std::optional<shadow_place> got;
        while (!got.has_value()) {
            got = allocator_.take(size_class);
            if (got.has_value()) {
                break;
            }

            bool freed = false;
            while (victim > at + 1 && !freed) {
                --victim;
                slot& far = slots_[order_[victim]];
                if (far.place.has_value()) {
                    release_(far);
                    ++stats_.evicted;
                    freed = true;
                }
            }
            if (!freed) {
                if (size_class == 0) {
                    break;
                }
                --size_class;
            }
        }
        held.place = got;
    }

    const auto texels_of = [](const slot& held) -> uint64 {
        const auto side = static_cast<uint64>(shadow_tile_side(held.place->size_class));
        return side * side;
    };
    const uint64 budget = settings.texel_budget;
    const auto try_add  = [&](uint32 index, uint32 layer) -> bool {
        const uint64 texels = texels_of(slots_[index]);
        if (!jobs_.empty() && stats_.texels_traced + texels > budget) {
            return false;
        }
        jobs_.push_back({.record = index, .layer = layer});
        stats_.texels_traced += texels;
        ++(layer == shadow_layer::world ? stats_.world_jobs : stats_.objects_jobs);
        return true;
    };
    const auto trace = [&](uint32 index, bool fresh) {
        slot& held = slots_[index];
        if (!held.place.has_value()) {
            return;
        }
        const bool world = fresh ? !held.world_ready : held.world_ready && held.world_dirty;
        if (world && try_add(index, shadow_layer::world)) {
            held.world_ready = true;
            held.world_dirty = false;
        }
        const bool models = held.world_ready && held.has_objects &&
            (fresh ? !held.objects_ready : held.objects_dirty);
        if (models && try_add(index, shadow_layer::objects)) {
            held.objects_ready = true;
            held.objects_dirty = false;
        }
    };
    for (const uint32 index : order_) {
        trace(index, true);
    }
    for (const uint32 index : order_) {
        trace(index, false);
    }

    tiles_.assign(records.size(), gpu_shadow_tile{});
    for (const uint32 index : order_) {
        const slot& held = slots_[index];
        if (!held.place.has_value()) {
            ++stats_.unplaced;
            continue;
        }
        ++stats_.placed;
        ++stats_.by_class[held.place->size_class];
        if (held.has_objects) {
            ++stats_.with_objects;
        }
        const bool behind = !held.world_ready || held.world_dirty ||
            (held.has_objects && (!held.objects_ready || held.objects_dirty));
        if (behind) {
            ++stats_.waiting;
        }
        if (!held.world_ready) {
            continue;
        }
        tiles_[index] = gpu_shadow_tile{
            .origin = held.source.centre,
            .range  = held.range,
            .place  = pack_shadow_place(*held.place),
            .flags  = shadow_tile_flag::world |
                (held.has_objects && held.objects_ready ? shadow_tile_flag::objects : 0U),
        };
    }
    stats_.free_cells = allocator_.free_cells();
}

}  // namespace vw::gfx
