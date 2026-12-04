module vw.testing;

import std;

import vw.core;
import vw.world.content;

namespace vw::testing {

auto prefab_shelf::remembering_parser::parse(
    const std::filesystem::path& filepath
) -> std::expected<content::vox_prefab_data, error_type> {
    const std::string key = filepath.generic_string();
    auto kept             = parsed_.find(key);
    if (kept == parsed_.end()) {
        ++disk_reads_;
        kept = parsed_.emplace(key, plain_.parse(filepath)).first;
    }
    return kept->second;
}

auto prefab_shelf::load(
    content::asset_storage& assets, std::string_view name, const content::asset_ref& ref
) -> void {
    auto& library     = assets.library();
    const auto parsed = parser_.parse(library.path_of(ref));
    if (parsed) {
        for (const auto& ent : parsed->entities) {
            const auto source = ent.value_of("model");
            if (source.empty()) {
                continue;
            }
            const content::asset_ref model{source};
            if (library.find(model).valid()) {
                continue;
            }
            auto kept = models_.find(model);
            if (kept == models_.end()) {
                ++model_reads_;
                auto draft = library.load_content(model);
                if (!draft) {
                    continue;
                }
                kept = models_.emplace(model, std::move(*draft)).first;
            }
            if (auto copy = content::copy_draft(kept->second.read())) {
                static_cast<void>(library.adopt(model, std::move(*copy)));
            }
        }
    }
    assets.load_prefab(name, ref);
}

auto shelf() -> prefab_shelf& {
    static prefab_shelf kept;
    return kept;
}

}  // namespace vw::testing
