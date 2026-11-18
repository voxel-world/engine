export module vw.core:runtime.context;

import std;
import :types;
import :runtime.jobs;

export namespace vw::runtime {

struct config {
    int32 workers = 0;
};

class context final {
public:
    explicit context(config settings = {});
    ~context();

    context(const context&)                    = delete;
    auto operator=(const context&) -> context& = delete;
    context(context&&)                         = delete;
    auto operator=(context&&) -> context&      = delete;

    [[nodiscard]] auto get_jobs() const -> job_system& {
        return *jobs_;
    }

    auto request_stop() noexcept -> void {
        stopped_.store(true, std::memory_order_relaxed);
    }
    [[nodiscard]] auto stop_requested() const noexcept -> bool {
        return stopped_.load(std::memory_order_relaxed);
    }

private:
    std::unique_ptr<job_system> jobs_;
    std::atomic_bool stopped_{false};
};

}  // namespace vw::runtime
