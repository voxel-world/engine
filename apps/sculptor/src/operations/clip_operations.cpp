module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

namespace {

auto volume_of(
    gfx::engine& engine, app_state& state, const std::string& name
) -> vw::content::model_resource {
    const auto it = state.scene.name_to_entity.find(name);
    if (it == state.scene.name_to_entity.end()) {
        return {};
    }

    auto& world = engine.get_world();
    if (!world.has<ecs::model_component>(it->second)) {
        return {};
    }

    return world.system<ecs::model_system>().resource(it->second);
}

auto put_volume(
    gfx::engine& engine,
    app_state& state,
    const std::string& name,
    vw::content::model_resource volume
) -> void {
    const auto found = state.scene.name_to_entity.find(name);
    if (found != state.scene.name_to_entity.end()) {
        static_cast<void>(replace_volume(engine, found->second, volume));
    }
    state.file.has_unsaved_changes = true;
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
    const auto size   = previous_.view().size();
    const auto edited = engine_->get_world().system<ecs::model_system>().edit(ent, [&](auto& edit) {
        for (int32 z = std::max(0, params_.region.min.z);
             z <= std::min(size.z - 1, params_.region.max.z);
             ++z) {
            for (int32 y = std::max(0, params_.region.min.y);
                 y <= std::min(size.y - 1, params_.region.max.y);
                 ++y) {
                for (int32 x = std::max(0, params_.region.min.x);
                     x <= std::min(size.x - 1, params_.region.max.x);
                     ++x) {
                    edit.set_voxel(x, y, z, matter{});
                    edit.set_state(x, y, z, voxel_state{});
                }
            }
        }
    });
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

fill_voxels_operation::fill_voxels_operation(
    engine_type& eng, app_state& st, const fill_voxels_params& params
)
    : engine_(&eng), state_(&st), params_(params) {}

auto fill_voxels_operation::execute() -> void {
    const auto ent = state_->scene.name_to_entity.at(params_.name);
    previous_      = capture_volume(*engine_, ent);
    if (!previous_.valid()) {
        return;
    }
    const auto before = previous_.view();
    const auto size   = before.size();
    const auto edited = engine_->get_world().system<ecs::model_system>().edit(ent, [&](auto& edit) {
        for (int32 z = std::max(0, params_.region.min.z);
             z <= std::min(size.z - 1, params_.region.max.z);
             ++z) {
            for (int32 y = std::max(0, params_.region.min.y);
                 y <= std::min(size.y - 1, params_.region.max.y);
                 ++y) {
                for (int32 x = std::max(0, params_.region.min.x);
                     x <= std::min(size.x - 1, params_.region.max.x);
                     ++x) {
                    const auto old = before.get_matter(x, y, z);
                    if (params_.scope == vw::content::fill_scope::solid_only && old.is_empty()) {
                        continue;
                    }
                    edit.set_voxel(
                        x,
                        y,
                        z,
                        params_.scope == vw::content::fill_scope::solid_only ?
                            matter{params_.value.color, old.made_of} :
                            params_.value
                    );
                }
            }
        }
    });
    if (edited) {
        state_->file.has_unsaved_changes = true;
    }
}

auto fill_voxels_operation::undo() -> void {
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
    if (!model) {
        return;
    }

    auto& model_reg = engine_->get_world().resource<vw::content::model_registry>();

    previous_ = capture_volume(*engine_, state_->scene.name_to_entity.at(params_.name));
    put_volume(
        *engine_,
        *state_,
        params_.name,
        vw::content::pasted(model, params_.clip, params_.origin, params_.mode, model_reg)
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
    const auto edited =
        engine_->get_world().system<ecs::model_system>().edit(ent, [&](auto& access) {
            for (const auto& edit : params_.edits) {
                access.set_voxel(edit.position, edit.value);
            }
        });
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
    if (!model) {
        return;
    }

    auto& model_reg = engine_->get_world().resource<vw::content::model_registry>();

    auto next = vw::content::resized(model, params_.grown_at_min, params_.grown_at_max, model_reg);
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
