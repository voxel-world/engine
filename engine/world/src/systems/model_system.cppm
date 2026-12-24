export module vw.world:systems.model;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :systems.scheduler;
import :components;
import :grid;
import :spatial;
import :light;
import :generation;

export namespace vw::ecs {

class world;

class model_system {
public:
    static constexpr std::string_view system_name = "model";
    using observed_components =
        component_list<model_component, transform_component, world_grid_component>;

    explicit model_system(world& w);

    auto show(float32) -> void;
    auto settle_edits() -> void;
    auto refresh_bounds() -> void;

    [[nodiscard]] auto read(entity ent) const -> ::vw::content::model_view;
    [[nodiscard]] auto resource(entity ent) const -> ::vw::content::model;
    [[nodiscard]] auto store() -> ::vw::content::model_store& {
        return store_;
    }
    auto publish_static(::vw::content::model_draft&& draft)
        -> std::expected<::vw::content::model, ::vw::content::model_error>;
    auto clear(entity ent) -> std::expected<void, ::vw::content::model_error>;
    auto assign_static(
        entity ent, ::vw::content::model handle, const ::vw::content::asset_ref& source = {}
    ) -> std::expected<void, ::vw::content::model_error>;
    auto adopt(
        entity ent, ::vw::content::model_owner&& owner, const ::vw::content::asset_ref& source = {}
    ) -> std::expected<void, ::vw::content::model_error>;
    [[nodiscard]] auto capture(entity ent) const
        -> std::expected<::vw::content::model_snapshot, ::vw::content::model_error>;
    auto assign_copy(
        entity ent, ::vw::content::model handle, const ::vw::content::asset_ref& source = {}
    ) -> std::expected<void, ::vw::content::model_error>;
    auto replace_content(entity ent, ::vw::content::model_draft&& draft)
        -> std::expected<void, ::vw::content::model_error>;
    auto restore(entity ent, const ::vw::content::model_snapshot& version)
        -> std::expected<void, ::vw::content::model_error>;
    auto restore(
        entity ent,
        const ::vw::content::model_snapshot& version,
        const ::vw::content::asset_ref& source
    ) -> std::expected<void, ::vw::content::model_error>;
    auto remove(entity ent) -> void;
    auto begin_transaction_edit(entity ent)
        -> std::expected<::vw::content::model_edit, ::vw::content::model_error>;
    template <typename F>
    auto edit(
        entity ent, F&& operation
    ) -> std::expected<void, ::vw::content::model_error> {
        auto access = begin_transaction_edit(ent);
        if (!access) {
            return std::unexpected(access.error());
        }
        if constexpr (std::same_as<
                          std::invoke_result_t<F, ::vw::content::model_edit&>,
                          std::expected<void, ::vw::content::model_error>>) {
            auto result = std::invoke(std::forward<F>(operation), *access);
            if (!result) {
                return result;
            }
        } else {
            std::invoke(std::forward<F>(operation), *access);
        }
        const auto committed = access->commit();
        if (!committed) {
            return std::unexpected(committed.error());
        }
        return {};
    }

    auto flash(entity e, color_id color, float32 strength) -> void;
    auto update(float32 dt) -> void;

    template <typename C>
        requires(
            std::same_as<C, model_component> || std::same_as<C, transform_component> ||
            std::same_as<C, world_grid_component>
        )
    auto on_add(entity e) -> void;

    template <typename C>
        requires(
            std::same_as<C, model_component> || std::same_as<C, transform_component> ||
            std::same_as<C, world_grid_component>
        )
    auto on_remove(entity e) -> void;

private:
    friend class world;
    auto suspend_(std::span<const entity> members) -> void;
    auto resume_(std::span<const entity> members) -> void;
    friend struct world_edit_storage;
    auto adopt_(
        entity ent,
        ::vw::content::model_owner&& owner,
        const ::vw::content::asset_ref& source,
        bool mark_edit
    ) -> std::expected<void, ::vw::content::model_error>;
    struct seen_model final {
        entity ent;
        ::vw::content::model_id id;
        ::vw::content::model_revision revision = 0;
        vec3f pivot{0.0F, 0.0F, 0.0F};
        bool visible = true;
    };

    struct owned_model final {
        entity ent;
        ::vw::content::model_owner owner;
    };

    auto replace_(entity ent, ::vw::content::model handle, const ::vw::content::asset_ref& source)
        -> std::expected<void, ::vw::content::model_error>;
    auto release_owner_(entity ent) -> void;
    auto owner_(entity ent) -> owned_model*;
    auto owner_(entity ent) const -> const owned_model*;
    auto validate_replacement_(entity ent) const -> std::expected<void, ::vw::content::model_error>;
    auto edited_(entity ent) -> void;
    auto update_bounds_() -> void;

    world* world_;
    ::vw::content::model_store store_;
    ::vw::content::model_scope scope_;
    std::vector<owned_model> owners_;
    std::vector<uint32> owner_slots_;
    std::vector<seen_model> seen_;
    std::vector<uint32> seen_stamps_;
    uint32 stamp_ = 1;
};

}  // namespace vw::ecs
