module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::light_field;
using ::vw::content::model_view;
using ::vw::content::voxel_occupancy;

namespace {

constexpr int32 side        = voxel_occupancy::side;
constexpr int32 page        = ::vw::content::voxel_page_size;
constexpr int32 pages       = side / page;
constexpr int32 skirt_pages = std::min((light_column::apron + page - 1) / page, pages);
constexpr uint8 open_sky    = light_field::max_level;

constexpr std::array<vec3i, 6> steps{{
    {1, 0, 0},
    {-1, 0, 0},
    {0, 1, 0},
    {0, -1, 0},
    {0, 0, 1},
    {0, 0, -1},
}};

constexpr int32 step_down = 3;

auto chunk_of(
    vec3i voxel
) -> vec3i {
    return {voxel.x >> 6, voxel.y >> 6, voxel.z >> 6};
}

auto local_of(
    vec3i voxel
) -> vec3i {
    return {voxel.x & (side - 1), voxel.y & (side - 1), voxel.z & (side - 1)};
}

auto carried(
    uint8 level, int32 step
) -> uint8 {
    return light_column::carried(level, step == step_down);
}

}  // namespace

auto bake_sky_stacks(
    const std::array<std::vector<model_view>, 9>& stacks, sky_bake_scratch& space
) -> std::vector<light_field> {
    light_column::neighbourhood around{};
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const auto slot  = static_cast<std::size_t>(((dz + 1) * 3) + (dx + 1));
            const auto& from = stacks[slot];

            const int32 px0 = dx < 0 ? pages - skirt_pages : 0;
            const int32 px1 = dx > 0 ? skirt_pages : pages;
            const int32 pz0 = dz < 0 ? pages - skirt_pages : 0;
            const int32 pz1 = dz > 0 ? skirt_pages : pages;

            space.held[slot].resize(from.size());
            space.pointers[slot].clear();
            for (std::size_t i = 0; i < from.size(); ++i) {
                if (from[i].valid()) {
                    if (!::vw::content::build_x_rows(
                            from[i], space.held[slot][i], px0, px1, pz0, pz1
                        )) {
                        space.held[slot][i].clear();
                    }
                    space.pointers[slot].push_back(&space.held[slot][i]);
                } else {
                    space.pointers[slot].push_back(nullptr);
                }
            }
            around[slot] = space.pointers[slot];
        }
    }

    light_column light{around, std::move(space.flood)};

    const auto& middle = stacks[4];
    std::vector<light_field> fields;
    fields.reserve(middle.size());
    for (std::size_t i = 0; i < middle.size(); ++i) {
        const int32 y_base = static_cast<int32>(i) * side;
        fields.push_back(middle[i].valid() ? light.bake(y_base) : light_field{});
    }
    space.flood = std::move(light).release();
    return fields;
}

auto sky_backlog::note(
    vec3i chunk
) -> void {
    if (chunks_.size() < kept_chunks) {
        chunks_.insert(chunk);
    }
}

auto sky_backlog::erase(
    vec3i chunk
) -> void {
    chunks_.erase(chunk);
}

auto sky_backlog::clear() -> void {
    chunks_.clear();
}

auto light_relight::note_cell(
    vec3i voxel
) -> void {
    scans_.push_back({
        .low    = voxel - vec3i{1, 1, 1},
        .high   = voxel + vec3i{1, 1, 1},
        .cursor = voxel - vec3i{1, 1, 1},
    });
}

auto light_relight::note_box(
    vec3i low, vec3i high
) -> void {
    scans_.push_back({.low = low, .high = high, .cursor = low});
}

auto light_relight::set_materializer(
    materializer may_create
) -> void {
    may_create_ = std::move(may_create);
}

auto light_relight::clear() -> void {
    scans_.clear();
    dimming_.clear();
    brightening_.clear();
    touched_.clear();
    cached_ = {};
}

auto light_relight::backlog() const -> uint32 {
    return static_cast<uint32>(scans_.size() + dimming_.size() + brightening_.size());
}

auto light_relight::place_of_(
    world_grid& grid, vec3i voxel
) -> const place& {
    const vec3i chunk = chunk_of(voxel);
    if (chunk == cached_.chunk) {
        return cached_;
    }

    cached_       = {};
    cached_.chunk = chunk;
    if (auto* held = grid.get_chunk(chunk); held != nullptr) {
        const auto& volume = held->get_volume();
        if (volume && volume->light() != nullptr) {
            cached_.loaded = true;
            cached_.voxels = volume->read_voxels();
            cached_.field  = volume->light();
        }
    } else if (grid.chunk_kind(chunk) == world_chunk_kind::air) {
        cached_.loaded     = true;
        cached_.open_air   = true;
        cached_.open_level = grid.absent_sky(chunk);
    } else if (const auto stone = grid.absent_voxel(chunk); !stone.is_empty()) {
        cached_.loaded = true;
        cached_.stone  = stone;
    }
    return cached_;
}

auto light_relight::level_(
    world_grid& grid, vec3i voxel
) -> std::optional<uint8> {
    const place& at = place_of_(grid, voxel);
    if (!at.loaded) {
        return std::nullopt;
    }
    if (at.field == nullptr) {
        return at.open_level;
    }
    return at.field->level_at(local_of(voxel));
}

auto light_relight::voxel_(
    world_grid& grid, vec3i at
) -> voxel {
    const place& found = place_of_(grid, at);
    return found.voxels.valid() ? found.voxels.voxel_at(local_of(at)) : found.stone;
}

auto light_relight::put_(
    world_grid& grid, vec3i voxel, uint8 level
) -> bool {
    auto* field = place_of_(grid, voxel).field;
    if (field == nullptr && cached_.open_air && cached_.open_level == 0) {
        return false;
    }
    if (field == nullptr && cached_.open_air) {
        const vec3i chunk = cached_.chunk;
        if (may_create_ && may_create_(chunk) && grid.ensure_chunk(chunk) != nullptr) {
            cached_ = {};
            field   = place_of_(grid, voxel).field;
        } else {
            waiting_.note(chunk);
        }
    }
    if (field == nullptr) {
        return false;
    }
    if (field->is_uniform() || touched_.empty() || touched_.back() != field) {
        touched_.push_back(field);
    }
    field->set(local_of(voxel), level);
    return true;
}

auto light_relight::check_(
    world_grid& grid, vec3i at
) -> void {
    const auto stored = level_(grid, at);
    if (!stored) {
        return;
    }

    if (!voxel_(grid, at).is_empty()) {
        if (*stored > 0 && put_(grid, at, 0)) {
            dimming_.push_back({.at = at, .level = *stored});
        }
        return;
    }

    uint8 wanted = 0;
    for (int32 step = 0; step < 6; ++step) {
        const vec3i from = at - steps[static_cast<std::size_t>(step)];
        if (const auto there = level_(grid, from)) {
            wanted = std::max(wanted, carried(*there, step));
        }
    }

    if (wanted > *stored) {
        if (put_(grid, at, wanted)) {
            brightening_.push_back(at);
        }
    } else if (wanted < *stored) {
        if (put_(grid, at, 0)) {
            dimming_.push_back({.at = at, .level = *stored});
        }
    }
}

auto light_relight::dim_(
    world_grid& grid, uint32& consumed, uint32 budget
) -> void {
    while (!dimming_.empty() && consumed < budget) {
        ++consumed;
        const dimming gone = dimming_.front();
        dimming_.pop_front();

        for (int32 step = 0; step < 6; ++step) {
            const vec3i next  = gone.at + steps[static_cast<std::size_t>(step)];
            const auto stored = level_(grid, next);
            if (!stored || *stored == 0) {
                continue;
            }

            if (!voxel_(grid, next).is_empty()) {
                brightening_.push_back(next);
                continue;
            }

            const bool fed = *stored < gone.level ||
                (step == step_down && gone.level == open_sky && *stored == open_sky);
            if (fed) {
                if (put_(grid, next, 0)) {
                    dimming_.push_back({.at = next, .level = *stored});
                }
            } else {
                brightening_.push_back(next);
            }
        }
    }
}

auto light_relight::brighten_(
    world_grid& grid, uint32& consumed, uint32 budget
) -> void {
    if (!dimming_.empty()) {
        return;
    }
    while (!brightening_.empty() && consumed < budget) {
        ++consumed;
        const vec3i from = brightening_.front();
        brightening_.pop_front();

        const auto level = level_(grid, from);
        if (!level || *level == 0) {
            continue;
        }

        for (int32 step = 0; step < 6; ++step) {
            const vec3i next  = from + steps[static_cast<std::size_t>(step)];
            const uint8 child = carried(*level, step);
            if (child == 0) {
                continue;
            }
            const auto stored = level_(grid, next);
            if (!stored || child <= *stored || !voxel_(grid, next).is_empty()) {
                continue;
            }

            if (put_(grid, next, child)) {
                brightening_.push_back(next);
            }
        }
    }
}

auto light_relight::settle_touched_() -> void {
    std::ranges::sort(touched_);
    const auto [first, last] = std::ranges::unique(touched_);
    touched_.erase(first, last);
    for (::vw::content::light_field* field : touched_) {
        field->settle();
    }
    touched_.clear();
}

auto light_relight::run(
    world_grid& grid, const light_settings& settings
) -> uint32 {
    cached_             = {};
    const uint32 budget = settings.voxels_per_tick;
    uint32 consumed     = 0;

    while (!scans_.empty() && dimming_.empty() && brightening_.empty() && consumed < budget) {
        scan& current = scans_.front();
        while (consumed < budget) {
            ++consumed;
            check_(grid, current.cursor);

            ++current.cursor.x;
            if (current.cursor.x > current.high.x) {
                current.cursor.x = current.low.x;
                ++current.cursor.y;
            }
            if (current.cursor.y > current.high.y) {
                current.cursor.y = current.low.y;
                ++current.cursor.z;
            }
            if (current.cursor.z > current.high.z) {
                break;
            }
        }
        if (current.cursor.z > current.high.z) {
            scans_.pop_front();
        }
    }

    dim_(grid, consumed, budget);
    brighten_(grid, consumed, budget);

    settle_touched_();
    return consumed;
}

namespace {

struct seam_side {
    model_view voxels;
    const light_field* field = nullptr;
    bool open_air            = false;
    bool stone               = false;
    uint8 open_level         = open_sky;

    [[nodiscard]] auto empty_at(
        vec3i local
    ) const -> bool {
        if (stone) {
            return false;
        }
        return open_air || !voxels.valid() || voxels.voxel_at(local).is_empty();
    }

    [[nodiscard]] auto level_at(
        vec3i local
    ) const -> uint8 {
        return open_air || stone ? open_level : field->level_at(local);
    }

    struct uniform_block {
        bool empty  = true;
        uint8 level = 0;
    };

    [[nodiscard]] auto block_of(
        vec3i local
    ) const -> std::optional<uniform_block> {
        if (open_air) {
            return uniform_block{.empty = true, .level = open_level};
        }
        if (stone) {
            return uniform_block{.empty = false, .level = 0};
        }
        const uint16 entry = field->page_entry(light_field::page_of(local.x, local.y, local.z));
        if (light_field::is_mixed(entry)) {
            return std::nullopt;
        }
        bool empty = true;
        if (voxels.valid()) {
            const auto colors =
                voxels.page_at({local.x / page, local.y / page, local.z / page}).colors;
            if (!colors.is_uniform()) {
                return std::nullopt;
            }
            empty = colors.uniform.is_empty();
        }
        return uniform_block{.empty = empty, .level = static_cast<uint8>(entry >> 1)};
    }
};

enum class face_fill : uint8 { empty, solid, mixed };

auto face_fill_of(
    const seam_side& at, int32 axis, int32 layer
) -> face_fill {
    if (at.stone) {
        return face_fill::solid;
    }
    if (at.open_air || !at.voxels.valid()) {
        return face_fill::empty;
    }
    const int32 page_layer = layer / page;
    bool any_empty         = false;
    bool any_solid         = false;
    for (int32 v = 0; v < pages; ++v) {
        for (int32 u = 0; u < pages; ++u) {
            vec3i at_page{};
            at_page[axis]           = page_layer;
            at_page[(axis + 1) % 3] = u;
            at_page[(axis + 2) % 3] = v;
            const auto colors       = at.voxels.page_at(at_page).colors;
            if (!colors.is_uniform()) {
                return face_fill::mixed;
            }
            (colors.uniform.is_empty() ? any_empty : any_solid) = true;
            if (any_empty && any_solid) {
                return face_fill::mixed;
            }
        }
    }
    return any_solid ? face_fill::solid : face_fill::empty;
}

auto uniform_level_of(
    const seam_side& at
) -> std::optional<uint8> {
    if (at.open_air || at.stone) {
        return at.open_level;
    }
    return at.field->is_uniform() ? std::optional{at.field->uniform_level()} : std::nullopt;
}

auto seam_side_of(
    world_grid& grid, vec3i chunk
) -> std::optional<seam_side> {
    if (auto* held = grid.get_chunk(chunk); held != nullptr) {
        const auto& volume = held->get_volume();
        if (volume == nullptr || volume->light() == nullptr) {
            return std::nullopt;
        }
        return seam_side{
            .voxels     = volume->read_voxels(),
            .field      = volume->light(),
            .open_air   = false,
            .open_level = 0
        };
    }
    if (grid.chunk_kind(chunk) == world_chunk_kind::air) {
        return seam_side{
            .voxels = {}, .field = nullptr, .open_air = true, .open_level = grid.absent_sky(chunk)
        };
    }
    if (grid.chunk_kind(chunk) == world_chunk_kind::stone) {
        return seam_side{.voxels = {}, .field = nullptr, .stone = true, .open_level = 0};
    }
    return std::nullopt;
}

}  // namespace

auto sky_seam_check(
    world_grid& grid, vec3i chunk, light_relight& relight
) -> bool {
    const auto own = seam_side_of(grid, chunk);
    if (!own || own->open_air) {
        return false;
    }
    bool noted = false;
    for (int32 step = 0; step < 6; ++step) {
        const vec3i out   = steps[static_cast<std::size_t>(step)];
        const auto beside = seam_side_of(grid, chunk + out);
        if (!beside || (beside->open_air && beside->open_level == 0)) {
            continue;
        }
        const int32 axis  = out.x != 0 ? 0 : (out.y != 0 ? 1 : 2);
        const int32 layer = (out.x + out.y + out.z) > 0 ? side - 1 : 0;
        const int32 other = side - 1 - layer;
        const bool upward = out.y > 0;
        const bool below  = out.y < 0;

        const auto own_fill    = face_fill_of(*own, axis, layer);
        const auto beside_fill = face_fill_of(*beside, axis, other);
        if (own_fill == face_fill::solid && beside_fill == face_fill::solid) {
            continue;
        }
        const auto own_level    = uniform_level_of(*own);
        const auto beside_level = uniform_level_of(*beside);
        if (own_level && beside_level && *own_level == *beside_level) {
            continue;
        }
        if (!upward && !below &&
            (own_fill == face_fill::solid || beside_fill == face_fill::solid)) {
            continue;
        }

        vec3i low{std::numeric_limits<int32>::max()};
        vec3i high{std::numeric_limits<int32>::lowest()};
        bool found       = false;
        const auto broke = [&](bool near_empty, bool far_empty, uint8 near_level, uint8 far_level) {
            if (near_empty && far_empty &&
                (near_level < light_column::carried(far_level, upward) ||
                 far_level < light_column::carried(near_level, below))) {
                return true;
            }
            if (upward && near_empty && near_level == open_sky &&
                (!far_empty || far_level < open_sky)) {
                return true;
            }
            return below && far_empty && far_level == open_sky &&
                (!near_empty || near_level < open_sky);
        };
        const auto mark = [&](vec3i from, vec3i to) {
            const vec3i a = (chunk * side) + from;
            const vec3i b = (chunk * side) + to;
            low           = vec3i{std::min(low.x, a.x), std::min(low.y, a.y), std::min(low.z, a.z)};
            high  = vec3i{std::max(high.x, b.x), std::max(high.y, b.y), std::max(high.z, b.z)};
            found = true;
        };
        constexpr int32 block = light_field::page;
        for (int32 bv = 0; bv < side; bv += block) {
            for (int32 bu = 0; bu < side; bu += block) {
                vec3i near{};
                vec3i far{};
                near[axis]            = layer;
                far[axis]             = other;
                near[(axis + 1) % 3]  = bu;
                far[(axis + 1) % 3]   = bu;
                near[(axis + 2) % 3]  = bv;
                far[(axis + 2) % 3]   = bv;
                const auto near_block = own->block_of(near);
                const auto far_block  = beside->block_of(far);
                if (near_block && far_block) {
                    if (broke(
                            near_block->empty,
                            far_block->empty,
                            near_block->empty ? near_block->level : uint8{0},
                            far_block->empty ? far_block->level : uint8{0}
                        )) {
                        vec3i to = near;
                        to[(axis + 1) % 3] += block - 1;
                        to[(axis + 2) % 3] += block - 1;
                        mark(near, to);
                    }
                    continue;
                }
                for (int32 v = bv; v < bv + block; ++v) {
                    for (int32 u = bu; u < bu + block; ++u) {
                        near[(axis + 1) % 3]   = u;
                        far[(axis + 1) % 3]    = u;
                        near[(axis + 2) % 3]   = v;
                        far[(axis + 2) % 3]    = v;
                        const bool near_empty  = own->empty_at(near);
                        const bool far_empty   = beside->empty_at(far);
                        const uint8 near_level = near_empty ? own->level_at(near) : uint8{0};
                        const uint8 far_level  = far_empty ? beside->level_at(far) : uint8{0};
                        if (broke(near_empty, far_empty, near_level, far_level)) {
                            mark(near, near);
                        }
                    }
                }
            }
        }
        if (found) {
            relight.note_box(low - vec3i{1, 1, 1}, high + vec3i{1, 1, 1});
            noted = true;
        }
    }
    return noted;
}

}  // namespace vw::ecs
