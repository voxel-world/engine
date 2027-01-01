module vw.gfx;

import std;

import vw.core;
import vw.world.content;
import vw.world;

namespace vw::gfx {
namespace {

constexpr int32 chunks_across     = 5;
constexpr int32 chunks_up         = 3;
constexpr int32 surface_body_most = 64;

auto distance_to(
    const gpu_surface_emitter& emitter, vec3f eye
) -> float32 {
    const vec3f apart = emitter.position - eye;
    return math::dot(apart, apart);
}

auto mixed(
    uint64 held, uint64 next
) -> uint64 {
    uint64 value = (held ^ next) * 0x9E3779B97F4A7C15ULL;
    value ^= value >> 32U;
    value *= 0xD6E8FEB86659FD93ULL;
    return value ^ (value >> 32U);
}

auto version_of(
    const ::vw::content::chunk_volume& volume
) -> uint64 {
    const auto view = volume.read_voxels();
    if (!view.valid()) {
        return 0;
    }
    const auto owner = std::hash<::vw::content::model_id>{}(volume.voxel_resource().id());
    return mixed(owner, view.revision()) | 1U;
}

auto revisions_around(
    const ecs::world_grid& grid, vec3i chunk
) -> uint64 {
    uint64 held = 1;
    for (int32 z = -1; z <= 1; ++z) {
        for (int32 y = -1; y <= 1; ++y) {
            for (int32 x = -1; x <= 1; ++x) {
                const auto* placed = grid.find_chunk(chunk + vec3i{x, y, z});
                uint64 revision    = 0;
                if (placed != nullptr && placed->get_volume() != nullptr) {
                    revision = version_of(*placed->get_volume());
                }
                held = mixed(held, revision);
            }
        }
    }
    return held;
}

template <int32 Side>
auto tile_apart(
    int32 tile, float32 centre, float32 half
) -> float32 {
    const auto low  = static_cast<float32>(tile * Side);
    const auto high = low + static_cast<float32>(Side);
    return std::max(std::max(low - (centre + half), (centre - half) - high), 0.0F);
}

auto near_tile_of(
    vec3f voxel
) -> vec3i {
    return math::floor_to_int(voxel / static_cast<float32>(surface_near_lights::side));
}

auto near_window_low(
    vec3f eye
) -> vec3i {
    return near_tile_of(eye) - (surface_near_lights::across / 2);
}

}  // namespace

auto surface_emitter_seal(
    const gpu_surface_emitter& emitter, uint64 around
) -> uint32 {
    uint64 held = around;
    for (const float32 part :
         {emitter.position.x,
          emitter.position.y,
          emitter.position.z,
          emitter.half_size.x,
          emitter.half_size.y,
          emitter.half_size.z}) {
        held = mixed(held, std::bit_cast<uint32>(part));
    }
    return static_cast<uint32>(held % 0xFFFFU) + 1U;
}

auto surface_emitter_power(
    vec3i size
) -> float32 {
    const int32 faces = (size.x * size.y) + (size.y * size.z) + (size.z * size.x);
    return static_cast<float32>(faces) / 3.0F;
}

surface_lit_tiles::surface_lit_tiles()
    : words_(static_cast<std::size_t>(across.x / 32) * across.y * across.z) {}

auto surface_lit_tiles::build(
    std::span<const gpu_surface_emitter> emitters, vec3f eye, bool everywhere
) -> void {
    const auto tile_of = [](float32 at) -> int32 {
        return static_cast<int32>(std::floor(at / static_cast<float32>(side)));
    };
    low_        = tile_of_(eye) - (across / 2);
    everywhere_ = everywhere;
    std::ranges::fill(words_, everywhere ? ~0U : 0U);
    if (everywhere) {
        return;
    }
    for (const gpu_surface_emitter& each : emitters) {
        const float32 reach = each.range + margin;
        const vec3f whole   = each.half_size + vec3f{reach};
        const vec3f from    = each.position - whole;
        const vec3f to      = each.position + whole;
        for (int32 z = std::max(tile_of(from.z), low_.z);
             z <= std::min(tile_of(to.z), low_.z + across.z - 1);
             ++z) {
            const float32 off_z = tile_apart<side>(z, each.position.z, each.half_size.z);
            for (int32 y = std::max(tile_of(from.y), low_.y);
                 y <= std::min(tile_of(to.y), low_.y + across.y - 1);
                 ++y) {
                const float32 off_y = tile_apart<side>(y, each.position.y, each.half_size.y);
                const float32 left  = (reach * reach) - (off_y * off_y) - (off_z * off_z);
                if (left <= 0.0F) {
                    continue;
                }
                const float32 wide = each.half_size.x + std::sqrt(left);
                const int32 first  = std::max(tile_of(each.position.x - wide) - low_.x, 0);
                const int32 last = std::min(tile_of(each.position.x + wide) - low_.x, across.x - 1);
                const auto row = static_cast<std::size_t>(((z - low_.z) * across.y) + y - low_.y) *
                    static_cast<std::size_t>(across.x / 32);
                for (int32 x = first; x <= last; ++x) {
                    words_[row + static_cast<std::size_t>(x >> 5)] |= 1U << (x & 31);
                }
            }
        }
    }
}

auto surface_lit_tiles::tile_of_(
    vec3f voxel
) -> vec3i {
    return math::floor_to_int(voxel / static_cast<float32>(side));
}

auto surface_lit_tiles::holds(
    vec3f eye, bool everywhere
) const -> bool {
    return everywhere == everywhere_ && low_ == tile_of_(eye) - (across / 2);
}

auto surface_lit_tiles::lit(
    vec3f voxel
) const -> bool {
    const vec3i at = tile_of_(voxel) - low_;
    if (at.x < 0 || at.y < 0 || at.z < 0 || at.x >= across.x || at.y >= across.y ||
        at.z >= across.z) {
        return true;
    }
    const auto row = static_cast<std::size_t>((at.z * across.y) + at.y) *
        static_cast<std::size_t>(across.x / 32);
    return ((words_[row + static_cast<std::size_t>(at.x >> 5)] >> (at.x & 31)) & 1U) != 0U;
}

auto surface_lit_tiles::get_header() const -> header {
    return {.low = {low_.x, low_.y, low_.z, 0}, .across = {across.x, across.y, across.z, 0}};
}

surface_near_lights::surface_near_lights() : words_(starts) {}

auto surface_near_lights::holds(
    vec3f eye
) const -> bool {
    return low_ == near_window_low(eye);
}

auto surface_near_lights::get_header() const -> header {
    return {
        .low    = {low_.x, low_.y, low_.z, fits_ ? 1 : 0},
        .across = {across.x, across.y, across.z, static_cast<int32>(starts)},
    };
}

auto surface_near_lights::near(
    vec3f voxel
) const -> std::optional<std::span<const uint32>> {
    const vec3i at = near_tile_of(voxel) - low_;
    if (!fits_ || at.x < 0 || at.y < 0 || at.z < 0 || at.x >= across.x || at.y >= across.y ||
        at.z >= across.z) {
        return std::nullopt;
    }
    const auto tile = static_cast<std::size_t>((((at.z * across.y) + at.y) * across.x) + at.x);
    return std::span{words_}.subspan(starts + words_[tile], words_[tile + 1] - words_[tile]);
}

auto surface_near_lights::build(
    std::span<const gpu_surface_emitter> emitters, vec3f eye
) -> void {
    low_ = near_window_low(eye);
    words_.assign(starts, 0);
    const auto each_tile = [&](const gpu_surface_emitter& light, auto&& visit) -> void {
        const vec3f reach = light.half_size + vec3f{light.range + margin};
        const vec3i low   = near_tile_of(light.position - reach) - low_;
        const vec3i high  = near_tile_of(light.position + reach) - low_;
        const float32 far = (light.range + margin) * (light.range + margin);
        const auto apart  = [](int32 tile, float32 centre, float32 half) -> float32 {
            const float32 off = tile_apart<side>(tile, centre, half);
            return off * off;
        };
        for (int32 z = std::max(low.z, 0); z <= std::min(high.z, across.z - 1); ++z) {
            const float32 off_z = apart(z + low_.z, light.position.z, light.half_size.z);
            for (int32 y = std::max(low.y, 0); y <= std::min(high.y, across.y - 1); ++y) {
                const float32 off_y = apart(y + low_.y, light.position.y, light.half_size.y);
                for (int32 x = std::max(low.x, 0); x <= std::min(high.x, across.x - 1); ++x) {
                    if (off_z + off_y + apart(x + low_.x, light.position.x, light.half_size.x) >=
                        far) {
                        continue;
                    }
                    visit(static_cast<std::size_t>((((z * across.y) + y) * across.x) + x));
                }
            }
        }
    };

    uint64 total = 0;
    for (const gpu_surface_emitter& light : emitters) {
        each_tile(light, [&](std::size_t tile) {
            ++words_[tile];
            ++total;
        });
    }
    fits_ = total <= most;
    if (!fits_) {
        return;
    }
    uint32 past = 0;
    for (std::size_t tile = 0; tile < starts; ++tile) {
        past += words_[tile];
        words_[tile] = past;
    }
    words_.resize(starts + static_cast<std::size_t>(total));
    for (std::size_t index = emitters.size(); index-- > 0;) {
        each_tile(emitters[index], [&](std::size_t tile) {
            words_[starts + --words_[tile]] = static_cast<uint32>(index);
        });
    }
}

auto surface_emitter_changes(
    std::span<const gpu_surface_emitter> before, std::span<const gpu_surface_emitter> now
) -> surface_emitter_change {
    surface_emitter_change out;
    const auto cover = [&](const gpu_surface_emitter& each) -> void {
        const vec3f reach = each.half_size + vec3f{each.range + 1.0F};
        const vec3f low   = each.position - reach;
        const vec3f high  = each.position + reach;
        if (out.empty()) {
            out = {.low = low, .high = high};
            return;
        }
        out.low  = math::min(out.low, low);
        out.high = math::max(out.high, high);
    };
    for (std::size_t i = 0; i < std::max(before.size(), now.size()); ++i) {
        if (i < before.size() && i < now.size() && before[i] == now[i]) {
            continue;
        }
        if (i < before.size()) {
            cover(before[i]);
        }
        if (i < now.size()) {
            cover(now[i]);
        }
    }
    return out;
}

auto join_touching_emitters(
    std::span<gpu_surface_emitter* const> emitters
) -> uint32 {
    struct placed {
        vec3i low;
        vec3i high;
    };
    const auto whole = [](vec3f at) -> vec3i {
        return {
            static_cast<int32>(std::lround(at.x)),
            static_cast<int32>(std::lround(at.y)),
            static_cast<int32>(std::lround(at.z)),
        };
    };
    constexpr int32 tile_shift = std::countr_zero(static_cast<uint32>(surface_emitter_side));
    const auto tile_of         = [](vec3i at) -> vec3i {
        return {at.x >> tile_shift, at.y >> tile_shift, at.z >> tile_shift};
    };
    std::vector<placed> boxes;
    std::vector<uint32> root(emitters.size());
    std::unordered_map<vec3i, std::vector<uint32>> tiles;
    boxes.reserve(emitters.size());
    for (uint32 i = 0; i < emitters.size(); ++i) {
        const gpu_surface_emitter& each = *emitters[i];
        boxes.push_back(
            {whole(each.position - each.half_size), whole(each.position + each.half_size)}
        );
        root[i] = i;
        tiles[tile_of(boxes[i].low)].push_back(i);
    }
    const auto root_of = [&](uint32 at) -> uint32 {
        while (root[at] != at) {
            root[at] = root[root[at]];
            at       = root[at];
        }
        return at;
    };
    const auto touch = [&](const placed& a, const placed& b) -> bool {
        const vec3i shared{
            std::min(a.high.x, b.high.x) - std::max(a.low.x, b.low.x),
            std::min(a.high.y, b.high.y) - std::max(a.low.y, b.low.y),
            std::min(a.high.z, b.high.z) - std::max(a.low.z, b.low.z),
        };
        const int32 open = (shared.x > 0 ? 1 : 0) + (shared.y > 0 ? 1 : 0) + (shared.z > 0 ? 1 : 0);
        return open >= 2 && shared.x >= 0 && shared.y >= 0 && shared.z >= 0;
    };
    constexpr std::array<vec3i, 4> beside{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    for (const auto& [tile, held] : tiles) {
        for (const vec3i& step : beside) {
            const auto other = tiles.find(tile + step);
            if (other == tiles.end()) {
                continue;
            }
            for (const uint32 a : held) {
                for (const uint32 b : other->second) {
                    if (a != b && touch(boxes[a], boxes[b])) {
                        root[root_of(a)] = root_of(b);
                    }
                }
            }
        }
    }

    std::unordered_map<uint32, uint32> numbers;
    std::vector<placed> spans;
    std::vector<uint32> number(emitters.size());
    for (uint32 i = 0; i < emitters.size(); ++i) {
        const auto [found, fresh] =
            numbers.try_emplace(root_of(i), static_cast<uint32>(spans.size()));
        number[i] = found->second;
        if (fresh) {
            spans.push_back(boxes[i]);
            continue;
        }
        placed& span = spans[number[i]];
        span.low     = math::min(span.low, boxes[i].low);
        span.high    = math::max(span.high, boxes[i].high);
    }
    for (uint32 i = 0; i < emitters.size(); ++i) {
        const vec3i size   = spans[number[i]].high - spans[number[i]].low;
        const int32 beyond = std::min(size.x + size.y + size.z - 3, surface_body_most);
        emitters[i]->body  = ((number[i] % 0xFFFFU) + 1U) | (static_cast<uint32>(beyond) << 16U);
    }
    return static_cast<uint32>(spans.size());
}

auto merge_emitting_voxels(
    std::span<const ::vw::content::emitting_voxel> voxels,
    vec3i origin,
    std::vector<gpu_surface_emitter>& out
) -> void {
    constexpr int32 side = surface_emitter_side;
    std::unordered_map<vec3i, uint8> left;
    left.reserve(voxels.size());
    for (const auto& each : voxels) {
        left.emplace(vec3i{each.x, each.y, each.z}, each.level);
    }

    for (const auto& each : voxels) {
        const vec3i low{each.x, each.y, each.z};
        if (!left.contains(low)) {
            continue;
        }
        vec3i size{1, 1, 1};
        const auto filled = [&](vec3i from, vec3i extent) -> bool {
            for (int32 z = 0; z < extent.z; ++z) {
                for (int32 y = 0; y < extent.y; ++y) {
                    for (int32 x = 0; x < extent.x; ++x) {
                        const auto held = left.find(from + vec3i{x, y, z});
                        if (held == left.end() || held->second != each.level) {
                            return false;
                        }
                    }
                }
            }
            return true;
        };
        while (size.x < side - (low.x % side) &&
               filled(low + vec3i{size.x, 0, 0}, {1, size.y, size.z})) {
            ++size.x;
        }
        while (size.z < side - (low.z % side) &&
               filled(low + vec3i{0, 0, size.z}, {size.x, size.y, 1})) {
            ++size.z;
        }
        while (size.y < side - (low.y % side) &&
               filled(low + vec3i{0, size.y, 0}, {size.x, 1, size.z})) {
            ++size.y;
        }
        for (int32 z = 0; z < size.z; ++z) {
            for (int32 y = 0; y < size.y; ++y) {
                for (int32 x = 0; x < size.x; ++x) {
                    left.erase(low + vec3i{x, y, z});
                }
            }
        }
        const vec3f half = vec3f{size} * 0.5F;
        out.push_back({
            .position  = vec3f{origin + low} + half,
            .range     = static_cast<float32>(each.level),
            .half_size = half,
            .power     = surface_emitter_power(size),
        });
    }
}

auto surface_emitters::update(
    ecs::world& world, const surface_emitter_request& request
) -> void {
    auto& system                = world.system<ecs::world_grid_system>();
    const ecs::world_grid* grid = system.grid();
    records_.clear();
    scanned_chunks_ = 0;
    if (grid != nullptr) {
        const auto serial = grid->edit_serial();
        if (emission_ != request.emission) {
            emission_ = request.emission;
            chunks_.clear();
        } else if (edit_cursor_ != serial && !chunks_.empty() &&
                   emission_ == world.catalog().materials.emission()) {
            advance_revisions_(*grid);
        }
        edit_cursor_ = serial;
        collect_world_(*grid, request.eye);
    } else {
        chunks_.clear();
    }
    trim_world_(request.carried.size(), request.eye);
    collect_carried_(request.carried);
    for (gpu_surface_emitter& each : records_) {
        each.power *= request.strength;
    }
    if (grid != nullptr) {
        seal_(*grid);
    }
    change_ = surface_emitter_changes(before_, records_);
    before_ = records_;
    if (!records_.empty()) {
        list_areas_(request.eye, request.everywhere);
    }
}

auto surface_emitters::advance_revisions_(
    const ecs::world_grid& grid
) -> void {
    const auto edits = grid.edits_since(edit_cursor_);
    if (!edits) {
        return;
    }
    for (const auto& batch : *edits) {
        for (const auto& change : batch.chunks) {
            if (change.emission || change.after_revision <= change.before_revision) {
                continue;
            }
            const auto cached = chunks_.find(change.coord);
            if (cached != chunks_.end() && cached->second.model == change.model &&
                cached->second.revision == change.before_revision) {
                cached->second.revision = change.after_revision;
            }
        }
    }
}

auto surface_emitters::collect_world_(
    const ecs::world_grid& grid, vec3f eye
) -> void {
    ++turn_;
    constexpr int32 side = ::vw::content::voxel_occupancy::side;
    bool reshaped        = false;
    const vec3i centre   = math::floor_to_int(eye / static_cast<float32>(side));
    for (int32 z = -chunks_across; z <= chunks_across; ++z) {
        for (int32 x = -chunks_across; x <= chunks_across; ++x) {
            for (int32 y = -chunks_up; y <= chunks_up; ++y) {
                const vec3i at     = centre + vec3i{x, y, z};
                const auto* placed = grid.find_chunk(at);
                if (placed == nullptr || placed->get_volume() == nullptr) {
                    continue;
                }
                const auto view = placed->get_volume()->read_voxels();
                if (!view.valid()) {
                    continue;
                }
                const auto& model   = placed->get_volume()->voxel_resource();
                auto [entry, fresh] = chunks_.try_emplace(at);
                held_chunk& held    = entry->second;
                held.seen           = turn_;
                if (fresh || held.model != model.id() || held.revision != view.revision()) {
                    held.model    = model.id();
                    held.revision = view.revision();
                    reshaped      = true;
                    held.emitters.clear();
                    found_.clear();
                    ++scanned_chunks_;
                    ::vw::content::collect_emitters(view, emission_, found_);
                    merge_emitting_voxels(found_, at * side, held.emitters);
                }
            }
        }
    }
    reshaped |=
        std::erase_if(chunks_, [&](const auto& each) { return each.second.seen != turn_; }) > 0;
    if (reshaped) {
        joined_.clear();
        for (auto& [at, held] : chunks_) {
            for (gpu_surface_emitter& each : held.emitters) {
                joined_.push_back(&each);
            }
        }
        join_touching_emitters(joined_);
    }
    for (const auto& [at, held] : chunks_) {
        records_.append_range(held.emitters);
    }
}

auto surface_emitters::trim_world_(
    std::size_t reserved, vec3f eye
) -> void {
    const std::size_t room = surface_emitter_capacity - reserved;
    dropped_               = static_cast<uint32>(records_.size() - std::min(records_.size(), room));
    if (dropped_ > 0) {
        std::ranges::nth_element(
            records_, records_.begin() + static_cast<std::ptrdiff_t>(room), {}, [&](const auto& e) {
                return distance_to(e, eye);
            }
        );
        records_.resize(room);
    }
}

auto surface_emitters::collect_carried_(
    std::span<const point_light_record> carried
) -> void {
    for (std::size_t i = 0; i < carried.size(); ++i) {
        records_.push_back({
            .position  = carried[i].position,
            .range     = carried[i].range,
            .half_size = carried[i].half_size,
            .power     = carried[i].weight,
            .kind      = surface_emitter_kind::carried,
            .light     = static_cast<uint32>(i),
        });
    }
}

auto surface_emitters::seal_(
    const ecs::world_grid& grid
) -> void {
    around_.clear();
    constexpr auto side = static_cast<float32>(::vw::content::voxel_occupancy::side);
    for (gpu_surface_emitter& each : records_) {
        const vec3i chunk         = math::floor_to_int(each.position / side);
        const auto [known, fresh] = around_.try_emplace(chunk, 0);
        if (fresh) {
            known->second = revisions_around(grid, chunk);
        }
        each.seal = surface_emitter_seal(each, known->second);
    }
}

auto surface_emitters::list_areas_(
    vec3f eye, bool everywhere
) -> void {
    if (lit_turn_ == 0 || !change_.empty() || !lit_.holds(eye, everywhere)) {
        lit_.build(records_, eye, everywhere);
        ++lit_turn_;
    }
    if (near_turn_ == 0 || !change_.empty() || !near_.holds(eye)) {
        near_.build(records_, eye);
        ++near_turn_;
    }
}

}  // namespace vw::gfx
