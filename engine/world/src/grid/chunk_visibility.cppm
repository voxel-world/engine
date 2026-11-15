export module vw.world:grid.visibility;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :light;

export namespace vw::ecs {

class world;

// см. docs/architecture/world.md#мировая-сетка
struct cell_lookup {
    const ::vw::content::cell_links* links = nullptr;
    bool placed                            = false;

    cell_lookup() = default;

    cell_lookup(
        const ::vw::content::cell_links* placed_links
    )
        : links{placed_links}, placed{placed_links != nullptr} {}

    [[nodiscard]] static auto placed_without_links() -> cell_lookup {
        cell_lookup lookup;
        lookup.placed = true;
        return lookup;
    }

    [[nodiscard]] static auto nothing_placed() -> cell_lookup {
        return cell_lookup{};
    }
};

// см. docs/architecture/world.md#мировая-сетка
struct chunk_walk_scratch {
    std::vector<uint64> queued;
    std::vector<std::pair<vec3i, int32>> pending;
    std::vector<cell_lookup> cells;
    std::vector<uint8> cell_known;
};

template <typename LinksAt, typename IsSky, typename StartsIn, typename Visit>
auto walk_visible_chunks(
    chunk_walk_scratch& scratch,
    vec3i origin,
    vec3i lo,
    vec3i hi,
    LinksAt&& links_at,
    IsSky&& is_sky,
    StartsIn&& starts_in,
    Visit&& visit
) -> void {
    static const ::vw::content::chunk_pocket open_pocket = ::vw::content::chunk_pocket::wide_open();

    constexpr uint64 seen_bit = uint64{1} << 63;

    const vec3i span_lo{
        std::min(lo.x, origin.x), std::min(lo.y, origin.y), std::min(lo.z, origin.z)
    };
    const vec3i span_hi{
        std::max(hi.x, origin.x), std::max(hi.y, origin.y), std::max(hi.z, origin.z)
    };

    const auto width  = static_cast<std::size_t>(span_hi.x - span_lo.x + 1);
    const auto height = static_cast<std::size_t>(span_hi.y - span_lo.y + 1);
    const auto depth  = static_cast<std::size_t>(span_hi.z - span_lo.z + 1);

    auto& queued  = scratch.queued;
    auto& pending = scratch.pending;

    const auto cell_count = width * height * depth;
    queued.assign(cell_count, 0);
    scratch.cells.assign(cell_count, cell_lookup{});
    scratch.cell_known.assign(cell_count, 0);
    pending.clear();

    const auto slot_of = [&](vec3i cell) -> std::size_t {
        return ((static_cast<std::size_t>(cell.y - span_lo.y) * depth) +
                static_cast<std::size_t>(cell.z - span_lo.z)) *
            width +
            static_cast<std::size_t>(cell.x - span_lo.x);
    };

    const auto lookup_at = [&](vec3i cell) -> const cell_lookup& {
        const auto slot = slot_of(cell);
        if (scratch.cell_known[slot] == 0) {
            scratch.cells[slot]      = links_at(cell);
            scratch.cell_known[slot] = 1;
        }
        return scratch.cells[slot];
    };

    const auto pockets_of =
        [&](const cell_lookup& cell) -> std::span<const ::vw::content::chunk_pocket> {
        if (cell.links == nullptr) {
            return {&open_pocket, 1};
        }
        return cell.links->pockets;
    };

    {
        const cell_lookup& origin_cell = lookup_at(origin);
        const auto pockets             = pockets_of(origin_cell);
        uint64 mask                    = seen_bit;

        bool found = false;
        for (std::size_t i = 0; i < pockets.size(); ++i) {
            if (!starts_in(pockets[i])) {
                continue;
            }
            found = true;
            mask |= uint64{1} << i;
            pending.emplace_back(origin, static_cast<int32>(i));
        }

        if (!found) {
            for (std::size_t i = 0; i < pockets.size(); ++i) {
                mask |= uint64{1} << i;
                pending.emplace_back(origin, static_cast<int32>(i));
            }
        }

        queued[slot_of(origin)] = mask;
        visit(origin);
    }

    while (!pending.empty()) {
        const auto [coord, pocket_index] = pending.back();
        pending.pop_back();

        const auto pockets = pockets_of(lookup_at(coord));
        if (static_cast<std::size_t>(pocket_index) >= pockets.size()) {
            continue;
        }
        const auto& pocket = pockets[static_cast<std::size_t>(pocket_index)];

        for (const spatial::cube::face face : spatial::cube::faces) {
            if (!pocket.touches(face)) {
                continue;
            }

            const vec3i next = coord + spatial::cube::normal_offset(face);
            if (next.x < lo.x || next.y < lo.y || next.z < lo.z || next.x > hi.x || next.y > hi.y ||
                next.z > hi.z) {
                continue;
            }

            const cell_lookup& next_cell = lookup_at(next);
            if (next_cell.links == nullptr && !next_cell.placed && !is_sky(next)) {
                continue;
            }

            const auto next_pockets = pockets_of(next_cell);

            auto& mask = queued[slot_of(next)];
            if ((mask & seen_bit) == 0) {
                mask |= seen_bit;
                visit(next);
            }

            for (std::size_t i = 0; i < next_pockets.size(); ++i) {
                if (!pocket.meets(next_pockets[i], face)) {
                    continue;
                }
                if ((mask & (uint64{1} << i)) != 0) {
                    continue;
                }
                mask |= uint64{1} << i;
                pending.emplace_back(next, static_cast<int32>(i));
            }
        }
    }
}

template <typename LinksAt, typename Visit>
auto walk_visible_chunks(
    vec3i origin, int32 radius, LinksAt&& links_at, Visit&& visit
) -> void {
    const vec3i extent{radius, radius, radius};
    chunk_walk_scratch scratch;
    walk_visible_chunks(
        scratch,
        origin,
        origin - extent,
        origin + extent,
        std::forward<LinksAt>(links_at),
        [](vec3i) { return true; },
        [](const ::vw::content::chunk_pocket&) { return true; },
        std::forward<Visit>(visit)
    );
}

}  // namespace vw::ecs
