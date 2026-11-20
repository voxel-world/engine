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
import :terrain;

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

    [[nodiscard]] auto read(entity ent) const -> ::vw::content::content_read_view;
    [[nodiscard]] auto resource(entity ent) const -> ::vw::content::model_resource;
    [[nodiscard]] auto store() -> ::vw::content::model_store& {
        return store_;
    }
    auto publish_static(::vw::content::model_builder&& builder)
        -> std::expected<::vw::content::model_resource, ::vw::content::model_error>;
    auto bind(entity ent, ::vw::content::model_resource resource)
        -> std::expected<void, ::vw::content::model_error>;
    auto bind(
        entity ent, ::vw::content::model_resource resource, const ::vw::content::asset_ref& source
    ) -> std::expected<void, ::vw::content::model_error>;
    auto assign_static(
        entity ent,
        ::vw::content::model_resource resource,
        const ::vw::content::asset_ref& source = {}
    ) -> std::expected<void, ::vw::content::model_error>;
    auto adopt(
        entity ent,
        ::vw::content::model_store& store,
        ::vw::content::dynamic_model_owner&& owner,
        const ::vw::content::asset_ref& source = {}
    ) -> std::expected<void, ::vw::content::model_error>;
    [[nodiscard]] auto reference(entity ent) const -> ::vw::content::model_ref;
    [[nodiscard]] auto capture(entity ent) const
        -> std::expected<::vw::content::model_read_lease, ::vw::content::model_error>;
    auto assign_copy(
        entity ent,
        const ::vw::content::model_resource& resource,
        const ::vw::content::asset_ref& source = {}
    ) -> std::expected<void, ::vw::content::model_error>;
    auto replace_content(entity ent, ::vw::content::content_read_view content)
        -> std::expected<void, ::vw::content::model_error>;
    auto restore(entity ent, const ::vw::content::model_read_lease& version)
        -> std::expected<void, ::vw::content::model_error>;
    auto restore(
        entity ent,
        const ::vw::content::model_read_lease& version,
        const ::vw::content::asset_ref& source
    ) -> std::expected<void, ::vw::content::model_error>;
    auto remove(entity ent) -> void;
    auto begin_transaction_edit(entity ent)
        -> std::expected<::vw::content::model_edit_session, ::vw::content::model_error>;
    template <typename F>
    auto edit(
        entity ent, F&& operation
    ) -> std::expected<void, ::vw::content::model_error> {
        auto access = begin_edit_(ent);
        if (!access) {
            return std::unexpected(access.error());
        }
        std::invoke(std::forward<F>(operation), *access);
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
        ::vw::content::model_store& store,
        ::vw::content::dynamic_model_owner&& owner,
        const ::vw::content::asset_ref& source,
        bool mark_edit
    ) -> std::expected<void, ::vw::content::model_error>;
    struct seen_model final {
        entity ent;
        uint64 key = 0;
        ::vw::content::model_identity identity;
        vec3f pivot{0.0F, 0.0F, 0.0F};
        vec3i size{};
        bool visible = true;
    };

    struct model_user final {
        entity ent;
        uint64 key    = 0;
        uint32 bucket = ::vw::content::model_identity::invalid_index;
        uint32 slot   = 0;
    };

    struct model_users final {
        uint64 key = 0;
        std::vector<entity> entities;
        uint32 invalidation_stamp = 0;
    };

    struct owned_model final {
        entity ent;
        ::vw::content::model_store* store = nullptr;
        ::vw::content::dynamic_model_owner owner;
    };

    auto begin_edit_(entity ent)
        -> std::expected<::vw::content::model_edit_access, ::vw::content::model_error>;
    auto replace_(entity ent, ::vw::content::model_resource resource)
        -> std::expected<void, ::vw::content::model_error>;
    auto release_owner_(entity ent) -> void;
    auto owner_(entity ent) -> owned_model*;
    auto owner_(entity ent) const -> const owned_model*;
    auto validate_replacement_(entity ent) const -> std::expected<void, ::vw::content::model_error>;
    auto publish_content_(
        entity ent,
        ::vw::content::model_builder&& content,
        const ::vw::content::asset_ref& source,
        bool preserve_owner
    ) -> std::expected<void, ::vw::content::model_error>;
    auto edited_(entity ent) -> void;
    auto update_bounds_() -> void;
    auto bind_user_(entity ent, const model_component& model) -> void;
    auto unbind_user_(entity ent) -> void;
    auto invalidate_users_(entity ent, uint64 key) -> void;
    auto find_bucket_(uint64 key) const -> uint32;
    auto make_bucket_(uint64 key) -> uint32;
    auto erase_bucket_(uint32 bucket) -> void;
    auto rehash_buckets_(std::size_t capacity) -> void;

    world* world_;
    ::vw::content::model_store store_;
    ::vw::content::resource_scope scope_;
    std::vector<owned_model> owners_;
    std::vector<uint32> owner_slots_;
    std::vector<seen_model> seen_;
    std::vector<uint32> seen_stamps_;
    std::vector<model_user> users_;
    std::vector<model_users> model_users_;
    std::vector<uint32> bucket_slots_;
    std::vector<uint32> free_buckets_;
    std::vector<entity> shared_users_;
    uint32 stamp_ = 1;
};

}  // namespace vw::ecs
