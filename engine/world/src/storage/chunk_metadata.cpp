module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::raw_chunk_section;
using ::vw::content::store_error;

namespace {

constexpr auto activity_tag          = static_cast<uint32>(::vw::content::chunk_section::activity);
constexpr std::size_t activity_bytes = cell_activity{}.size() / 8;

}  // namespace

auto chunk_metadata::from_sections(
    std::vector<raw_chunk_section> sections
) -> std::expected<chunk_metadata, store_error> {
    chunk_metadata result;
    const auto found = std::ranges::find(sections, activity_tag, &raw_chunk_section::tag);
    if (found != sections.end()) {
        if (found->bytes.size() != activity_bytes ||
            std::ranges::contains(
                found + 1, sections.end(), activity_tag, &raw_chunk_section::tag
            )) {
            return std::unexpected(store_error::malformed);
        }
        for (std::size_t i = 0; i < result.activity.size(); ++i) {
            result.activity[i] = (found->bytes[i / 8] & (1U << (i % 8))) != 0;
        }
        sections.erase(found);
    }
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
        for (std::size_t i = 0; i < activity.size(); ++i) {
            if (activity[i]) {
                section.bytes[i / 8] |= static_cast<uint8>(1U << (i % 8));
            }
        }
    }
    return result;
}

}  // namespace vw::ecs
