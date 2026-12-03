export module vw.core:tasks.executor;

import std;

import :types;

export namespace vw {

enum class task_error : uint8 {
    closed_group,
    stopped,
};

struct task_group_stats {
    uint32 queued  = 0;
    uint32 running = 0;
    uint32 peak    = 0;
};

struct task_executor_stats {
    uint32 workers = 0;
    uint32 queued  = 0;
    uint32 running = 0;
    uint32 peak    = 0;
};

class task_executor;

class task_queue {
public:
    task_queue(const task_queue&)                    = delete;
    auto operator=(const task_queue&) -> task_queue& = delete;
    task_queue(task_queue&&)                         = delete;
    auto operator=(task_queue&&) -> task_queue&      = delete;

    auto wait() -> void;
    auto close() -> void;
    [[nodiscard]] auto get_stats() const -> task_group_stats;

protected:
    task_queue(task_executor& executor, uint32 limit);
    virtual ~task_queue() = default;

    [[nodiscard]] auto open_() -> std::expected<std::unique_lock<std::mutex>, task_error>;
    auto accept_(std::unique_lock<std::mutex> guard) -> void;
    auto join_() -> void;
    auto leave_() -> void;

private:
    friend task_executor;

    virtual auto run_front_(std::unique_lock<std::mutex>& guard, uint32 worker) -> void = 0;

    task_executor* executor_;
    uint32 queued_  = 0;
    uint32 running_ = 0;
    uint32 peak_    = 0;
    uint32 limit_   = 0;
    bool closed_    = false;
};

template <typename Job>
class task_group final : public task_queue {
public:
    using handler = std::function<void(uint32, Job&)>;

    task_group(task_executor& executor, handler run, uint32 limit = 0);
    ~task_group() override;

    [[nodiscard]] auto submit(Job job) -> std::expected<void, task_error>;

private:
    auto run_front_(std::unique_lock<std::mutex>& guard, uint32 worker) -> void override;

    std::deque<Job> jobs_;
    handler run_;
};

class task_executor final {
public:
    explicit task_executor(int32 workers = 0);
    ~task_executor();

    task_executor(const task_executor&)                    = delete;
    auto operator=(const task_executor&) -> task_executor& = delete;
    task_executor(task_executor&&)                         = delete;
    auto operator=(task_executor&&) -> task_executor&      = delete;

    [[nodiscard]] auto get_stats() const -> task_executor_stats;

private:
    friend task_queue;

    static constexpr uint32 worker_ceiling_ = 32;

    [[nodiscard]] static auto default_worker_count_() -> uint32;
    auto register_(task_queue& group) -> void;
    auto unregister_(task_queue& group) -> void;
    [[nodiscard]] auto open_(const task_queue& group)
        -> std::expected<std::unique_lock<std::mutex>, task_error>;
    auto accept_(task_queue& group, std::unique_lock<std::mutex> guard) -> void;
    auto wait_(const task_queue& group) -> void;
    auto close_(task_queue& group) -> void;
    [[nodiscard]] auto get_stats_(const task_queue& group) const -> task_group_stats;
    auto worker_(uint32 index) -> void;
    [[nodiscard]] auto take_(std::unique_lock<std::mutex>& guard) -> task_queue*;
    auto stop_() -> void;

    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::condition_variable idle_;
    std::vector<task_queue*> groups_;
    std::size_t next_group_ = 0;
    uint32 queued_          = 0;
    uint32 running_         = 0;
    uint32 peak_            = 0;
    bool accepting_         = true;
    std::vector<std::thread> workers_;
};

template <typename Job>
task_group<Job>::task_group(
    task_executor& executor, handler run, uint32 limit
)
    : task_queue(executor, limit), run_(std::move(run)) {
    if (!run_) {
        throw std::invalid_argument("task_group requires a handler");
    }
    join_();
}

template <typename Job>
task_group<Job>::~task_group() {
    leave_();
}

template <typename Job>
auto task_group<Job>::submit(
    Job job
) -> std::expected<void, task_error> {
    auto guard = open_();
    if (!guard) {
        return std::unexpected(guard.error());
    }
    jobs_.push_back(std::move(job));
    accept_(std::move(*guard));
    return {};
}

template <typename Job>
auto task_group<Job>::run_front_(
    std::unique_lock<std::mutex>& guard, uint32 worker
) -> void {
    Job job = std::move(jobs_.front());
    jobs_.pop_front();
    guard.unlock();
    run_(worker, job);
}

}  // namespace vw
