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
    using observed_components = component_list<model_component>;

    explicit model_system(world& w);

    auto show(float32) -> void;
    // см. docs/architecture/assets-animation.md#модели-и-анимация
    auto settle_edits() -> void;

    auto flash(entity e, voxel color, float32 strength) -> void;
    auto update(float32 dt) -> void;

    template <typename C>
        requires std::same_as<C, model_component>
    auto on_add(entity e) -> void;

    template <typename C>
        requires std::same_as<C, model_component>
    auto on_remove(entity e) -> void;

private:
    struct seen_model final {
        entity ent;
        const asset::model* model = nullptr;
        const asset::chunk_volume* chunk = nullptr;
        asset::model_identity identity;
        vec3f pivot{0.0F, 0.0F, 0.0F};
        bool visible = true;
    };

    auto edited_(entity ent) -> void;

    world* world_;
    std::vector<seen_model> seen_;
    std::vector<uint32> seen_stamps_;
    uint32 stamp_ = 1;
};

}  // namespace vw::ecs
