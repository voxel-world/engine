module vw.sculptor;

import std;

import vw.core;
import vw.sculptor.clipboard;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

namespace {

auto volume_of(
    gfx::engine& engine, app_state& state, const std::string& name
) -> vw::content::model {
    const auto it = state.scene.name_to_entity.find(name);
    if (it == state.scene.name_to_entity.end()) {
        return {};
    }

    auto& world = engine.get_world();
    if (!world.has<ecs::model_component>(it->second)) {
        return {};
    }

    return world.get<ecs::model_component>(it->second).handle;
}

auto put_volume(
    gfx::engine& engine,
    app_state& state,
    const std::string& name,
    std::expected<vw::content::model_draft, vw::content::model_error> volume
) -> void {
    const auto found = state.scene.name_to_entity.find(name);
    if (volume && found != state.scene.name_to_entity.end() &&
        replace_volume(engine, found->second, std::move(*volume))) {
        state.file.has_unsaved_changes = true;
    }
}

}  // namespace

erase_voxels_operation::erase_voxels_operation(
    engine_type& eng, app_state& st, const erase_voxels_params& params
)
    : engine_(&eng), state_(&st), params_(params) {}

auto erase_voxels_operation::execute() -> void {
    const auto ent = state_->scene.name_to_entity.at(params_.name);
    previous_      = capture_volume(*engine_, ent);
    if (!previous_.valid()) {
        return;
    }
    const auto size   = previous_.read().size();
    const auto edited = engine_->get_world().system<ecs::model_system>().edit(
        ent, [&](auto& edit) -> std::expected<void, vw::content::model_error> {
            for (int32 z = std::max(0, params_.region.min.z);
                 z <= std::min(size.z - 1, params_.region.max.z);
                 ++z) {
                for (int32 y = std::max(0, params_.region.min.y);
                     y <= std::min(size.y - 1, params_.region.max.y);
                     ++y) {
                    for (int32 x = std::max(0, params_.region.min.x);
                         x <= std::min(size.x - 1, params_.region.max.x);
                         ++x) {
                        if (auto written = edit.set_voxel({x, y, z}, voxel{}); !written)
                            return written;
                    }
                }
            }
            return {};
        }
    );
    if (edited) {
        state_->file.has_unsaved_changes = true;
    }
}

auto erase_voxels_operation::undo() -> void {
    if (!previous_.valid()) {
        return;
    }

    static_cast<void>(
        restore_volume(*engine_, state_->scene.name_to_entity.at(params_.name), previous_)
    );
    state_->file.has_unsaved_changes = true;
}

fill_colors_operation::fill_colors_operation(
    engine_type& eng, app_state& st, const fill_colors_params& params
)
    : engine_(&eng), state_(&st), params_(params) {}

auto fill_colors_operation::execute() -> void {
    const auto ent = state_->scene.name_to_entity.at(params_.name);
    previous_      = capture_volume(*engine_, ent);
    if (!previous_.valid()) {
        return;
    }
    const auto before = previous_.read();
    const auto size   = before.size();
    const auto edited = engine_->get_world().system<ecs::model_system>().edit(
        ent, [&](auto& edit) -> std::expected<void, vw::content::model_error> {
            for (int32 z = std::max(0, params_.region.min.z);
                 z <= std::min(size.z - 1, params_.region.max.z);
                 ++z) {
                for (int32 y = std::max(0, params_.region.min.y);
                     y <= std::min(size.y - 1, params_.region.max.y);
                     ++y) {
                    for (int32 x = std::max(0, params_.region.min.x);
                         x <= std::min(size.x - 1, params_.region.max.x);
                         ++x) {
                        const auto old = before.voxel_at({x, y, z});
                        if (params_.scope == vw::sculptor::fill_scope::solid_only &&
                            old.is_empty()) {
                            continue;
                        }
                        auto written = edit.set_voxel(
                            {x, y, z},
                            params_.scope == vw::sculptor::fill_scope::solid_only ?
                                voxel{params_.value.color, old.material} :
                                params_.value
                        );
                        if (!written)
                            return written;
                    }
                }
            }
            return {};
        }
    );
    if (edited) {
        state_->file.has_unsaved_changes = true;
    }
}

auto fill_colors_operation::undo() -> void {
    if (!previous_.valid()) {
        return;
    }

    static_cast<void>(
        restore_volume(*engine_, state_->scene.name_to_entity.at(params_.name), previous_)
    );
    state_->file.has_unsaved_changes = true;
}

paste_voxels_operation::paste_voxels_operation(
    engine_type& eng, app_state& st, paste_voxels_params params
)
    : engine_(&eng), state_(&st), params_(std::move(params)) {}

auto paste_voxels_operation::execute() -> void {
    const auto model = volume_of(*engine_, *state_, params_.name);
    if (!model.valid()) {
        return;
    }

    previous_ = capture_volume(*engine_, state_->scene.name_to_entity.at(params_.name));
    put_volume(
        *engine_,
        *state_,
        params_.name,
        vw::sculptor::pasted(*model.read(), params_.clip, params_.origin, params_.mode)
    );
}

auto paste_voxels_operation::undo() -> void {
    if (!previous_.valid()) {
        return;
    }

    static_cast<void>(
        restore_volume(*engine_, state_->scene.name_to_entity.at(params_.name), previous_)
    );
    state_->file.has_unsaved_changes = true;
}

edit_voxels_operation::edit_voxels_operation(
    engine_type& eng, app_state& st, edit_voxels_params params
)
    : engine_(&eng), state_(&st), params_(std::move(params)) {}

auto edit_voxels_operation::execute() -> void {
    const auto ent = state_->scene.name_to_entity.at(params_.name);
    previous_      = capture_volume(*engine_, ent);
    if (!previous_.valid()) {
        return;
    }
    const auto edited = engine_->get_world().system<ecs::model_system>().edit(
        ent, [&](auto& access) -> std::expected<void, vw::content::model_error> {
            for (const auto& edit : params_.edits) {
                if (auto written = access.set_voxel(edit.position, edit.value); !written)
                    return written;
            }
            return {};
        }
    );
    if (edited) {
        state_->file.has_unsaved_changes = true;
    }
}

auto edit_voxels_operation::undo() -> void {
    if (!previous_.valid()) {
        return;
    }

    static_cast<void>(
        restore_volume(*engine_, state_->scene.name_to_entity.at(params_.name), previous_)
    );
    state_->file.has_unsaved_changes = true;
}

resize_volume_operation::resize_volume_operation(
    engine_type& eng, app_state& st, const resize_volume_params& params
)
    : engine_(&eng), state_(&st), params_(params) {}

auto resize_volume_operation::execute() -> void {
    previous_ = {};

    const auto model = volume_of(*engine_, *state_, params_.name);
    if (!model.valid()) {
        return;
    }

    auto next = vw::content::resized(*model.read(), params_.grown_at_min, params_.grown_at_max);
    if (!next) {
        return;
    }

    previous_ = capture_volume(*engine_, state_->scene.name_to_entity.at(params_.name));
    put_volume(*engine_, *state_, params_.name, std::move(next));
    state_->volume.selection.reset();
}

auto resize_volume_operation::undo() -> void {
    if (!previous_.valid()) {
        return;
    }

    static_cast<void>(
        restore_volume(*engine_, state_->scene.name_to_entity.at(params_.name), previous_)
    );
    state_->file.has_unsaved_changes = true;
    state_->volume.selection.reset();
}

}  // namespace vw::sculptor
