export module vw.world:components.transform;

import std;

import vw.core;
import vw.ecs;
import :spatial;

export namespace vw::ecs {

class hierarchy_system;
class transform_system;

struct shown_transform final {};

// см. docs/architecture/world-systems.md#системы-мира
struct transform_component final : transform {
    using transform::operator=;
};

struct world_transform_component final {
    using written_by = transform_system;

    mat4f local          = math::identity_matrix();
    mat4f world          = math::identity_matrix();
    bool local_dirty     = true;
    bool world_dirty     = true;
    bool model_present   = false;
    uint32 subtree_stamp = 0;
};

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
struct moving_transform_component final {
    using written_by = transform_system;

    transform prior;
    uint64 prior_tick  = 0;
    uint64 snap_tick   = 0;
    mat4f shown        = math::identity_matrix();
    uint32 shown_stamp = 0;
    bool model_present = false;
};

struct hierarchy_component final {
    using written_by = hierarchy_system;

    [[nodiscard]] auto has_parent() const -> bool {
        return parent.is_valid();
    }

    [[nodiscard]] auto has_child(
        entity child
    ) const -> bool {
        return std::ranges::contains(children, child);
    }

    entity parent;
    std::vector<entity> children;
};

}  // namespace vw::ecs
