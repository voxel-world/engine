export module vw.world:storage.chunk_metadata;
import :grid.cell_activity;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

class chunk_metadata {
public:
    cell_activity activity{};

    [[nodiscard]] static auto from_sections(std::vector<::vw::content::raw_chunk_section> sections)
        -> std::expected<chunk_metadata, ::vw::content::store_error>;
    [[nodiscard]] auto sections() const -> std::vector<::vw::content::raw_chunk_section>;

    [[nodiscard]] auto empty() const -> bool {
        return activity.none() && !other_;
    }

private:
    std::shared_ptr<const std::vector<::vw::content::raw_chunk_section>> other_;
};

}  // namespace vw::ecs
