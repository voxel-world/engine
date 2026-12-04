export module vw.testing:prefabs;

import std;

import vw.core;
import vw.world.content;

export namespace vw::testing {

class prefab_shelf final {
public:
    [[nodiscard]] auto parser() -> content::vox_parser& {
        return parser_;
    }

    auto load(content::asset_storage& assets, std::string_view name, const content::asset_ref& ref)
        -> void;

    [[nodiscard]] auto disk_reads() const -> uint32 {
        return parser_.disk_reads() + model_reads_;
    }

private:
    class remembering_parser final : public content::vox_parser {
    public:
        auto parse(const std::filesystem::path& filepath)
            -> std::expected<content::vox_prefab_data, error_type> override;

        [[nodiscard]] auto disk_reads() const -> uint32 {
            return disk_reads_;
        }

    private:
        content::vox_parser_plain plain_;
        std::unordered_map<std::string, std::expected<content::vox_prefab_data, error_type>>
            parsed_;
        uint32 disk_reads_ = 0;
    };

    remembering_parser parser_;
    std::unordered_map<content::asset_ref, content::model_draft> models_;
    uint32 model_reads_ = 0;
};

[[nodiscard]] auto shelf() -> prefab_shelf&;

}  // namespace vw::testing
