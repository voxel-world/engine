export module vw.world:terrain.column;
import :terrain.generator;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

// см. docs/architecture/world.md#резидентность
struct terrain_column_draft {
    vec2i coord;
    std::vector<terrain_chunk_draft> chunks;
    std::vector<solid_level> solid{};

    [[nodiscard]] auto empty() const -> bool {
        return chunks.empty() && solid.empty();
    }

    [[nodiscard]] auto solid_at(
        int32 y
    ) const -> const solid_level* {
        const auto found = std::ranges::find(solid, y, &solid_level::y);
        return found != solid.end() ? &*found : nullptr;
    }

    auto chunk_at(
        int32 y, int32 world_units_per_voxel
    ) -> terrain_chunk_draft* {
        const auto held = std::ranges::find(chunks, y, [](const terrain_chunk_draft& draft) {
            return draft.coord.y;
        });
        if (held != chunks.end()) {
            return &*held;
        }
        auto made = ::vw::content::model_draft::create(
            vec3i{::vw::content::chunk_volume::side}, world_units_per_voxel
        );
        if (!made) {
            return nullptr;
        }
        if (const auto rock = std::ranges::find(solid, y, &solid_level::y); rock != solid.end()) {
            static_cast<void>(made->fill(rock->value));
            solid.erase(rock);
        }
        chunks.push_back(
            {.coord    = {coord.x, y, coord.y},
             .voxels   = std::move(*made),
             .cover    = {},
             .sky      = {},
             .fixtures = {}}
        );
        return &chunks.back();
    }
};

}  // namespace vw::ecs
