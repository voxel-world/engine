module vw.world;

import std;
import vw.core;
import vw.asset;
import vw.physics;

namespace vw::ecs {

grid_voxels::grid_voxels(
    const world_grid& grid
)
    : grid_{&grid}, context_{grid} {}

auto grid_voxels::cell_units() const -> float32 {
    return static_cast<float32>(grid_->world_units_per_voxel());
}

auto grid_voxels::chunk_of_(
    const vec3i& cell
) const -> const chunk* {
    static_assert(std::has_single_bit(static_cast<uint32>(chunk::size)));
    constexpr int32 shift = std::countr_zero(static_cast<uint32>(chunk::size));
    const vec3i coord{cell.x >> shift, cell.y >> shift, cell.z >> shift};
    return context_.find_chunk(coord);
}

// см. docs/architecture/physics.md#физика
auto grid_voxels::filled_(
    const chunk& held, const vec3i& local
) const -> bool {
    switch (held.get_fill()) {
        case asset::model_fill::air:
            return false;
        case asset::model_fill::solid:
            return true;
        default:
            return !held.get_model().read().get_voxel(local).is_empty();
    }
}

auto grid_voxels::column_loaded_(
    const vec3i& cell
) const -> bool {
    constexpr int32 shift = std::countr_zero(static_cast<uint32>(chunk::size));
    const vec2i column{cell.x >> shift, cell.z >> shift};
    return context_.has_column(column);
}

auto grid_voxels::solid_at(
    const vec3i& cell
) const -> bool {
    constexpr int32 mask = chunk::size - 1;
    const chunk* held    = chunk_of_(cell);
    return held != nullptr && filled_(*held, {cell.x & mask, cell.y & mask, cell.z & mask});
}

// см. docs/architecture/world.md#мировая-сетка
auto grid_voxels::holds_fixture(
    const vec3i& cell
) const -> bool {
    return grid_->fixture_at(cell).is_valid();
}

// см. docs/architecture/particles.md#система-воксельных-частиц
auto grid_voxels::probe(
    const vec3i& cell
) const -> physics::cell_probe {
    const auto fixture = grid_->fixture_probe(cell);
    auto terrain       = terrain_probe_(cell);
    if (fixture.owner.is_valid()) {
        terrain.fixture   = true;
        terrain.open_side = 0;
    } else if (!terrain.solid) {
        terrain.open_side = std::min(terrain.open_side, fixture.open_side);
    }
    return terrain;
}

auto grid_voxels::terrain_probe_(
    const vec3i& cell
) const -> physics::cell_probe {
    constexpr int32 mask      = chunk::size - 1;
    constexpr int32 page      = asset::voxel_page_size;
    constexpr int32 page_mask = page - 1;
    constexpr int32 to_page   = std::countr_zero(static_cast<uint32>(page));
    const chunk* held         = chunk_of_(cell);
    if (held == nullptr) {
        return {.open_side = chunk::size};
    }
    const vec3i local{cell.x & mask, cell.y & mask, cell.z & mask};
    switch (held->get_fill()) {
        case asset::model_fill::air:
            return {.open_side = chunk::size};
        case asset::model_fill::solid:
            return {.solid = true};
        default:
            break;
    }
    const vec3i at_page{local.x >> to_page, local.y >> to_page, local.z >> to_page};
    const auto voxels = held->get_model().read();
    switch (voxels.get_page_mode(at_page.x, at_page.y, at_page.z)) {
        case asset::page_mode::empty:
            return {.open_side = page};
        case asset::page_mode::uniform:
            return voxels.get_page_fill(at_page.x, at_page.y, at_page.z).is_empty() ?
                physics::cell_probe{.open_side = page} :
                physics::cell_probe{.solid = true};
        default:
            break;
    }
    const bool filled =
        !voxels.get_page(at_page.x, at_page.y, at_page.z)
             .voxel_at(local.x & page_mask, local.y & page_mask, local.z & page_mask)
             .is_empty();
    return filled ? physics::cell_probe{.solid = true} : physics::cell_probe{.open_side = 1};
}

// см. docs/architecture/physics.md#физика
auto grid_voxels::cube_at(
    const vec3i& cell
) const -> physics::cell_cube {
    constexpr int32 mask      = chunk::size - 1;
    constexpr int32 page      = asset::voxel_page_size;
    constexpr int32 page_mask = page - 1;
    constexpr int32 to_page   = std::countr_zero(static_cast<uint32>(page));
    if (!column_loaded_(cell)) {
        return {};
    }
    const chunk* held = chunk_of_(cell);
    if (held == nullptr || held->get_fill() == asset::model_fill::air) {
        return {.kind = physics::cell_kind::open, .side = chunk::size};
    }
    if (held->get_fill() == asset::model_fill::solid) {
        return {.kind = physics::cell_kind::solid};
    }
    const auto voxels = held->get_model().read();
    const vec3i local{cell.x & mask, cell.y & mask, cell.z & mask};
    const vec3i at_page{local.x >> to_page, local.y >> to_page, local.z >> to_page};
    switch (voxels.get_page_mode(at_page.x, at_page.y, at_page.z)) {
        case asset::page_mode::empty:
            return {.kind = physics::cell_kind::open, .side = page};
        case asset::page_mode::uniform:
            return voxels.get_page_fill(at_page.x, at_page.y, at_page.z).is_empty() ?
                physics::cell_cube{.kind = physics::cell_kind::open, .side = page} :
                physics::cell_cube{.kind = physics::cell_kind::solid};
        default:
            break;
    }
    const bool filled =
        !voxels.get_page(at_page.x, at_page.y, at_page.z)
             .voxel_at(local.x & page_mask, local.y & page_mask, local.z & page_mask)
             .is_empty();
    return {.kind = filled ? physics::cell_kind::solid : physics::cell_kind::open};
}

// см. docs/architecture/physics.md#физика
auto grid_voxels::read(
    const physics::cell_box& region, std::span<uint8> solid
) const -> bool {
    constexpr int32 shift     = std::countr_zero(static_cast<uint32>(chunk::size));
    constexpr int32 mask      = chunk::size - 1;
    constexpr int32 page      = asset::voxel_page_size;
    constexpr int32 page_mask = page - 1;
    constexpr int32 to_page   = std::countr_zero(static_cast<uint32>(page));
    for (int32 cx = region.low.x >> shift; cx <= region.high.x >> shift; ++cx) {
        for (int32 cz = region.low.z >> shift; cz <= region.high.z >> shift; ++cz) {
            if (!context_.has_column({cx, cz})) {
                return false;
            }
        }
    }
    std::ranges::fill(solid, uint8{0});

    const auto wide   = static_cast<std::size_t>(region.high.x - region.low.x + 1);
    const auto deep   = static_cast<std::size_t>(region.high.z - region.low.z + 1);
    const auto row_of = [&](int32 y, int32 z) {
        return solid.data() +
            ((static_cast<std::size_t>(y - region.low.y) * deep +
              static_cast<std::size_t>(z - region.low.z)) *
             wide);
    };
    const auto mark = [&](int32 x0, int32 x1, int32 y, int32 z, uint32 bits, int32 bits_from) {
        uint8* row = row_of(y, z);
        for (int32 x = x0; x <= x1; ++x) {
            row[x - region.low.x] = static_cast<uint8>((bits >> (x - bits_from)) & 1U);
        }
    };
    const auto split = [](int32 low, int32 high, int32 side, auto&& each) {
        for (int32 from = low; from <= high;) {
            const int32 to = std::min(high, (from & -side) + side - 1);
            each(from, to);
            from = to + 1;
        }
    };
    const auto fill_rows = [&](int32 x0, int32 x1, int32 y0, int32 y1, int32 z0, int32 z1) {
        for (int32 y = y0; y <= y1; ++y) {
            for (int32 z = z0; z <= z1; ++z) {
                uint8* row = row_of(y, z);
                std::fill(row + (x0 - region.low.x), row + (x1 - region.low.x + 1), uint8{1});
            }
        }
    };

    split(region.low.y, region.high.y, chunk::size, [&](int32 y0, int32 y1) {
        split(region.low.z, region.high.z, chunk::size, [&](int32 z0, int32 z1) {
            split(region.low.x, region.high.x, chunk::size, [&](int32 x0, int32 x1) {
                const auto current = context_.read({x0 >> shift, y0 >> shift, z0 >> shift});
                const chunk* held  = current.held;
                if (held == nullptr || held->get_fill() == asset::model_fill::air) {
                    return;
                }
                if (held->get_fill() == asset::model_fill::solid) {
                    fill_rows(x0, x1, y0, y1, z0, z1);
                    return;
                }
                const auto voxels = current.voxels;
                split(y0, y1, page, [&](int32 py0, int32 py1) {
                    split(z0, z1, page, [&](int32 pz0, int32 pz1) {
                        split(x0, x1, page, [&](int32 px0, int32 px1) {
                            const vec3i at_page{
                                (px0 & mask) >> to_page,
                                (py0 & mask) >> to_page,
                                (pz0 & mask) >> to_page
                            };
                            const asset::page_mode mode =
                                voxels.get_page_mode(at_page.x, at_page.y, at_page.z);
                            if (mode == asset::page_mode::empty) {
                                return;
                            }
                            if (mode == asset::page_mode::uniform) {
                                if (!voxels.get_page_fill(at_page.x, at_page.y, at_page.z)
                                         .is_empty()) {
                                    fill_rows(px0, px1, py0, py1, pz0, pz1);
                                }
                                return;
                            }
                            const asset::page_view view =
                                voxels.get_page(at_page.x, at_page.y, at_page.z);
                            const int32 page_x0 = px0 & -page;
                            for (int32 y = py0; y <= py1; ++y) {
                                for (int32 z = pz0; z <= pz1; ++z) {
                                    mark(
                                        px0,
                                        px1,
                                        y,
                                        z,
                                        view.row_bits(y & page_mask, z & page_mask),
                                        page_x0
                                    );
                                }
                            }
                        });
                    });
                });
            });
        });
    });
    return true;
}

auto grid_voxels::revision() const -> uint64 {
    return grid_->occupancy_serial();
}

// см. docs/architecture/physics.md#физика
auto grid_voxels::changed_since(
    uint64 revision, const physics::cell_box& region
) const -> bool {
    if (revision == grid_->occupancy_serial()) {
        return false;
    }
    const auto changes = grid_->occupancy_changes_since(revision);
    if (!changes) {
        return true;
    }
    constexpr int32 shift = std::countr_zero(static_cast<uint32>(chunk::size));
    const vec3i low{region.low.x >> shift, region.low.y >> shift, region.low.z >> shift};
    const vec3i high{region.high.x >> shift, region.high.y >> shift, region.high.z >> shift};
    for (const occupancy_change& change : *changes) {
        const vec3i& at  = change.chunk;
        const bool level = change.whole_column || (at.y >= low.y && at.y <= high.y);
        if (level && at.x >= low.x && at.x <= high.x && at.z >= low.z && at.z <= high.z) {
            return true;
        }
    }
    return false;
}

}  // namespace vw::ecs
