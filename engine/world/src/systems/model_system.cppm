export module vw.world:systems.model;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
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
    // см. docs/architecture/assets-animation.md#модели-и-анимация
    auto settle_edits() -> void;
    auto refresh_bounds() -> void;

    auto flash(entity e, voxel color, float32 strength) -> void;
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
    struct seen_model final {
        entity ent;
        const asset::model* model = nullptr;
        asset::model_identity identity;
        vec3f pivot{0.0F, 0.0F, 0.0F};
        vec3i size{};
        bool visible = true;
    };

    struct model_user final {
        entity ent;
        const asset::model* model = nullptr;
        uint32 bucket             = asset::model_identity::invalid_index;
        uint32 slot               = 0;
    };

    struct model_users final {
        const asset::model* model = nullptr;
        std::vector<entity> entities;
        uint32 invalidation_stamp = 0;
    };

    auto edited_(entity ent) -> void;
    auto update_bounds_() -> void;
    auto bind_user_(entity ent, const model_component& model) -> void;
    auto unbind_user_(entity ent) -> void;
    auto invalidate_users_(entity ent, const asset::model* model) -> void;
    auto find_bucket_(const asset::model* model) const -> uint32;
    auto make_bucket_(const asset::model* model) -> uint32;
    auto erase_bucket_(uint32 bucket) -> void;
    auto rehash_buckets_(std::size_t capacity) -> void;

    world* world_;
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
