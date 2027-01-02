module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::raw_chunk_section;
using ::vw::content::store_error;

namespace {

constexpr auto activity_tag          = static_cast<uint32>(::vw::content::chunk_section::activity);
constexpr auto cells_tag             = ::vw::content::section_tag("ACEL");
constexpr std::size_t activity_bytes = cell_activity{}.size() / 8;

auto read_mask(
    std::span<const uint8> bytes
) -> cell_activity {
    cell_activity cells;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        cells[i] = (bytes[i / 8] & (1U << (i % 8))) != 0;
    }
    return cells;
}

auto write_mask(
    std::span<uint8> bytes, const cell_activity& cells
) -> void {
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (cells[i]) {
            bytes[i / 8] |= static_cast<uint8>(1U << (i % 8));
        }
    }
}

}  // namespace

auto chunk_metadata::from_sections(
    std::vector<raw_chunk_section> sections
) -> std::expected<chunk_metadata, store_error> {
    chunk_metadata result;
    const raw_chunk_section* pages = nullptr;
    const raw_chunk_section* cells = nullptr;
    for (const auto& section : sections) {
        if (section.tag == activity_tag) {
            if (pages || section.bytes.size() != activity_bytes) {
                return std::unexpected(store_error::malformed);
            }
            pages           = &section;
            result.activity = read_mask(section.bytes);
        } else if (section.tag == cells_tag) {
            if (cells) {
                return std::unexpected(store_error::malformed);
            }
            cells = &section;
        }
    }
    if (cells) {
        const auto count = result.activity.count();
        if (count == 0 || cells->bytes.size() != count * activity_bytes) {
            return std::unexpected(store_error::malformed);
        }
        auto bytes = std::span{cells->bytes};
        for (std::size_t i = 0; i < result.activity.size(); ++i) {
            if (!result.activity[i]) {
                continue;
            }
            const auto mask = read_mask(bytes.first(activity_bytes));
            bytes           = bytes.subspan(activity_bytes);
            if (mask.any()) {
                if (!result.pages_) {
                    result.write_pages_().reserve(count);
                }
                result.pages_->push_back({static_cast<uint16>(i), mask});
            }
        }
    }
    std::erase_if(sections, [](const raw_chunk_section& section) {
        return section.tag == activity_tag || section.tag == cells_tag;
    });
    if (!sections.empty()) {
        result.other_ = std::make_shared<const std::vector<raw_chunk_section>>(std::move(sections));
    }
    return result;
}

auto chunk_metadata::sections() const -> std::vector<raw_chunk_section> {
    std::vector<raw_chunk_section> result;
    if (other_) {
        result = *other_;
    }
    if (activity.any()) {
        auto& section = result.emplace_back();
        section.tag   = activity_tag;
        section.bytes.resize(activity_bytes);
        write_mask(section.bytes, activity);
        if (pages_ && !pages_->empty()) {
            auto& detail = result.emplace_back();
            detail.tag   = cells_tag;
            detail.bytes.resize(activity.count() * activity_bytes);
            auto bytes = std::span{detail.bytes};
            for (std::size_t i = 0; i < activity.size(); ++i) {
                if (!activity[i]) {
                    continue;
                }
                if (const auto* cells = active_cells(i)) {
                    write_mask(bytes.first(activity_bytes), *cells);
                }
                bytes = bytes.subspan(activity_bytes);
            }
        }
    }
    return result;
}

auto chunk_metadata::write_pages_() -> std::vector<page_activity>& {
    if (!pages_) {
        pages_ = std::make_shared<std::vector<page_activity>>();
    } else if (pages_.use_count() > 1) {
        pages_ = std::make_shared<std::vector<page_activity>>(*pages_);
    }
    return *pages_;
}

auto chunk_metadata::active_cells(
    std::size_t page
) const -> const cell_activity* {
    if (!pages_ || page >= activity.size() || !activity[page]) {
        return nullptr;
    }
    const auto found = std::ranges::lower_bound(*pages_, page, {}, &page_activity::page);
    return found != pages_->end() && found->page == page ? &found->cells : nullptr;
}

auto chunk_metadata::set_active_cells(
    std::size_t page, const cell_activity& cells
) -> bool {
    if (page >= activity.size()) {
        return false;
    }
    const bool active = cells.any();
    if (!active && !activity[page]) {
        return false;
    }
    if (const auto* old = active_cells(page); old && *old == cells) {
        return false;
    }
    activity[page] = active;
    if (!active && !pages_) {
        return true;
    }
    if (!active && activity.none()) {
        pages_.reset();
        return true;
    }
    auto& pages      = write_pages_();
    const auto found = std::ranges::lower_bound(pages, page, {}, &page_activity::page);
    if (found != pages.end() && found->page == page) {
        if (active) {
            found->cells = cells;
        } else {
            pages.erase(found);
        }
    } else if (active) {
        pages.insert(found, page_activity{static_cast<uint16>(page), cells});
    }
    return true;
}

auto chunk_metadata::set_activity(
    const cell_activity& pages
) -> void {
    if (pages.none()) {
        pages_.reset();
    } else if (pages_ && (activity & ~pages).any()) {
        std::erase_if(write_pages_(), [&](const page_activity& item) { return !pages[item.page]; });
    }
    activity = pages;
}

}  // namespace vw::ecs
