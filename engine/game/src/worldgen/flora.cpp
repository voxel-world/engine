module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

namespace {

constexpr int32 chunk_side         = 64;
constexpr float32 trunk_gap_voxels = 5.0F;

auto placement_hash(
    uint32 seed, vec2i cell, uint64 salt
) -> uint64 {
    uint64 h = (static_cast<uint64>(seed) * 0xD6E8FEB86659FD93ULL) ^ salt ^
        (static_cast<uint64>(static_cast<uint32>(cell.x)) * 0x9E3779B97F4A7C15ULL) ^
        (static_cast<uint64>(static_cast<uint32>(cell.y)) * 0xC2B2AE3D27D4EB4FULL);
    h ^= h >> 30U;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27U;
    h *= 0x94D049BB133111EBULL;
    return h ^ (h >> 31U);
}

auto unit_of(
    uint64 h, uint32 lane
) -> float64 {
    return static_cast<float64>((h >> (lane * 16U)) & 0xFFFFU) / 65535.0;
}

auto floor_div(
    int32 a, int32 b
) -> int32 {
    return a >= 0 ? a / b : ((a - b) + 1) / b;
}

auto crowded(
    vec2i cell, const auto& candidate, const auto& candidate_at
) -> bool {
    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dz == 0) {
                continue;
            }
            const auto& other = candidate_at(cell.x + dx, cell.y + dz);
            if (!other || other->id < candidate.id) {
                continue;
            }
            const auto ox = static_cast<float32>(other->root.x - candidate.root.x);
            const auto oz = static_cast<float32>(other->root.z - candidate.root.z);
            if (((ox * ox) + (oz * oz)) < trunk_gap_voxels * trunk_gap_voxels) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

flora::flora(
    std::shared_ptr<const relief_noise> relief
)
    : relief_{std::move(relief)} {}

// см. docs/architecture/world.md#мировая-сетка
auto flora::plant_candidate_(
    vec2i cell, ground_patches cleared
) const -> std::optional<plant_candidate> {
    constexpr int32 side = plant_cell_voxels;

    const uint64 h = placement_hash(relief_->settings().seed, cell, 0x7265736964ULL);
    const int32 x  = (cell.x * side) + static_cast<int32>(h % side);
    const int32 z  = (cell.y * side) + static_cast<int32>((h >> 8U) % side);

    const bool taken = std::ranges::any_of(cleared, [&](const auto& patch) {
        return patch.distance_to(x, z) <= static_cast<float32>(patch.blend);
    });
    if (taken) {
        return std::nullopt;
    }

    const column_shape shape = relief_->shape_at(x, z);
    if (shape.is_void()) {
        return std::nullopt;
    }

    const forest& woods = woods_of(relief_->biomes()[shape.biome]);
    const float64 f     = woods.patch_frequency;
    const float64 n     = relief_->noise().fractal(
        (static_cast<float64>(x) * f) + 3301.0, (static_cast<float64>(z) * f) - 3301.0, 2
    );
    const float64 patch = 0.5 + (0.5 * std::tanh(n * 2.5));
    const bool in_woods = patch > 1.0 - static_cast<float64>(woods.density);

    const float64 tree_chance = in_woods ? woods.fill : woods.lone_trees;
    if (unit_of(h, 1) >= tree_chance * static_cast<float64>(relief_->params().tree_density)) {
        return std::nullopt;
    }

    const float32 slope = relief_noise::slope_between(
        relief_->shape_at(x - 1, z).height,
        shape.height,
        relief_->shape_at(x + 1, z).height,
        relief_->shape_at(x, z - 1).height,
        relief_->shape_at(x, z + 1).height
    );
    if (!relief_->paint_at(x, z, shape, slope).fertile) {
        return std::nullopt;
    }

    return plant_candidate{
        .root  = {x, shape.surface + 1, z},
        .id    = (placement_hash(relief_->settings().seed, cell, 0x74726565ULL) | 1U),
        .biome = shape.biome,
        .turns = static_cast<uint8>((h >> 48U) & 3U),
    };
}

auto flora::tree_root(
    vec2i cell, ground_patches cleared
) const -> std::optional<vec3i> {
    if (!relief_->params().plants || relief_->params().tree_density <= 0.0F) {
        return std::nullopt;
    }
    const auto candidate    = plant_candidate_(cell, cleared);
    const auto candidate_at = [&](int32 x, int32 z) { return plant_candidate_({x, z}, cleared); };
    if (!candidate || crowded(cell, *candidate, candidate_at)) {
        return std::nullopt;
    }
    return candidate->root;
}

auto flora::grow_plant_(
    const plant_candidate& candidate
) const -> plant_shape {
    const forest& woods = woods_of(relief_->biomes()[candidate.biome]);

    column_facts facts{
        .noise   = &relief_->noise(),
        .x       = static_cast<float64>(candidate.root.x),
        .z       = static_cast<float64>(candidate.root.z),
        .surface = candidate.root.y - 1,
    };

    return grow_tree(
        woods.tree,
        candidate.id,
        candidate.turns,
        voxel{tone_at(facts, woods.tree.bark, "bark", 991.0), woods.tree.bark.material},
        voxel{tone_at(facts, woods.tree.leaves, "leaves", 997.0), woods.tree.leaves.material}
    );
}

auto flora::reach_of_(
    const plant_candidate& candidate
) const -> int32 {
    const auto& tree = woods_of(relief_->biomes()[candidate.biome]).tree;
    return static_cast<int32>(std::ceil(
               static_cast<float32>(tree.max_height) *
               ((tree.branch_reach * 1.25F) + (tree.crown_share * 1.15F))
           )) +
        4;
}

auto flora::grown_plant_(
    const plant_candidate& candidate
) const -> std::shared_ptr<const plant_shape> {
    constexpr std::size_t kept = 8192;
    {
        std::scoped_lock lock(grown_mutex_);
        if (const auto it = grown_.find(candidate.id); it != grown_.end()) {
            return it->second;
        }
    }
    auto shape = std::make_shared<const plant_shape>(grow_plant_(candidate));
    std::scoped_lock lock(grown_mutex_);
    if (grown_.size() >= kept) {
        grown_.clear();
    }
    grown_.emplace(candidate.id, shape);
    return shape;
}

// см. docs/architecture/world.md#мировая-сетка
auto flora::plants_near(
    int32 cx, int32 cz, ground_patches cleared
) const -> std::vector<placed_plant> {
    if (!relief_->params().plants || relief_->params().tree_density <= 0.0F) {
        return {};
    }
    constexpr int32 s    = chunk_side;
    constexpr int32 side = plant_cell_voxels;

    int32 margin = side;
    for (std::size_t b = 0; b < relief_->biomes().size(); ++b) {
        margin = std::max(margin, reach_of_({.biome = static_cast<uint8>(b)}));
    }

    const int32 gx0   = floor_div((cx * s) - margin, side) - 1;
    const int32 gz0   = floor_div((cz * s) - margin, side) - 1;
    const int32 gx1   = floor_div((cx * s) + s + margin, side) + 1;
    const int32 gz1   = floor_div((cz * s) + s + margin, side) + 1;
    const int32 width = gx1 - gx0 + 1;

    std::vector<std::optional<plant_candidate>> candidates;
    candidates.reserve(static_cast<std::size_t>(width * (gz1 - gz0 + 1)));
    for (int32 gz = gz0; gz <= gz1; ++gz) {
        for (int32 gx = gx0; gx <= gx1; ++gx) {
            candidates.push_back(plant_candidate_({gx, gz}, cleared));
        }
    }
    const auto candidate_at = [&](int32 gx, int32 gz) -> const std::optional<plant_candidate>& {
        return candidates[static_cast<std::size_t>(((gz - gz0) * width) + (gx - gx0))];
    };

    std::vector<placed_plant> out;
    for (int32 gz = gz0 + 1; gz < gz1; ++gz) {
        for (int32 gx = gx0 + 1; gx < gx1; ++gx) {
            const auto& candidate = candidate_at(gx, gz);
            if (!candidate) {
                continue;
            }

            const int32 reach = reach_of_(*candidate);
            if (candidate->root.x + reach < cx * s || candidate->root.x - reach >= (cx * s) + s ||
                candidate->root.z + reach < cz * s || candidate->root.z - reach >= (cz * s) + s) {
                continue;
            }

            if (crowded({gx, gz}, *candidate, candidate_at)) {
                continue;
            }

            auto shape     = grown_plant_(*candidate);
            const vec3i lo = candidate->root + shape->min;
            const vec3i hi = candidate->root + shape->max;
            if (hi.x <= cx * s || lo.x >= (cx * s) + s || hi.z <= cz * s || lo.z >= (cz * s) + s) {
                continue;
            }
            out.push_back(
                {.id = candidate->id, .root = candidate->root, .shape = std::move(shape)}
            );
        }
    }
    std::ranges::sort(out, {}, &placed_plant::id);
    return out;
}

}  // namespace vw::game
