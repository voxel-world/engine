export module vw.world.runtime:runtime.engine;

import std;
import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::runtime {

struct config {
    int32 workers = 0;
};

class engine final {
public:
    explicit engine(config settings = {});
    ~engine();

    engine(const engine&)                    = delete;
    auto operator=(const engine&) -> engine& = delete;
    engine(engine&&)                         = delete;
    auto operator=(engine&&) -> engine&      = delete;

    [[nodiscard]] auto get_jobs() const -> job_system& {
        return *jobs_;
    }
    [[nodiscard]] auto get_world() const -> ecs::world& {
        return *world_;
    }
    [[nodiscard]] auto get_voxel_registry() const -> const voxel_registry& {
        return voxel_registry_;
    }

    auto update(float32 delta_time) -> void;
    auto step() -> void;

    template <typename F>
        requires std::invocable<F, ecs::world&>
    auto consume_changes(
        F&& consume
    ) -> void {
        std::invoke(std::forward<F>(consume), *world_);
        world_->clear_changed();
    }

    auto request_stop() noexcept -> void {
        stopped_.store(true, std::memory_order_relaxed);
    }
    [[nodiscard]] auto stop_requested() const noexcept -> bool {
        return stopped_.load(std::memory_order_relaxed);
    }

private:
    std::unique_ptr<job_system> jobs_;
    voxel_registry voxel_registry_;
    std::unique_ptr<ecs::world> world_;
    std::atomic_bool stopped_{false};
};

}  // namespace vw::runtime
