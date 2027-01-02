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
    [[nodiscard]] auto active_cells(std::size_t page) const -> const cell_activity*;
    auto set_active_cells(std::size_t page, const cell_activity& cells) -> bool;
    auto set_activity(const cell_activity& pages) -> void;

    [[nodiscard]] auto empty() const -> bool {
        return activity.none() && !other_;
    }

private:
    auto write_pages_() -> std::vector<page_activity>&;
    std::shared_ptr<std::vector<page_activity>> pages_;
    std::shared_ptr<const std::vector<::vw::content::raw_chunk_section>> other_;
};

}  // namespace vw::ecs
