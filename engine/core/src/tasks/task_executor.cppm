export module vw.core:tasks.executor;

import std;

import :types;

export namespace vw {

class task final {
public:
    task() = default;

    template <typename Work>
        requires(!std::same_as<std::remove_cvref_t<Work>, task>) &&
        std::invocable<std::remove_cvref_t<Work>&, uint32>
    task(
        Work&& work
    ) {
        if constexpr (std::is_pointer_v<std::remove_cvref_t<Work>>) {
            if (work == nullptr) {
                throw std::invalid_argument("a task needs a function, not a null pointer");
            }
        }
        held_ = std::make_unique<holder<std::remove_cvref_t<Work>>>(std::forward<Work>(work));
    }

    task(task&&) noexcept                    = default;
    auto operator=(task&&) noexcept -> task& = default;
    task(const task&)                        = delete;
    auto operator=(const task&) -> task&     = delete;
    ~task()                                  = default;

    auto operator()(
        uint32 worker
    ) -> void {
        held_->run(worker);
    }

    [[nodiscard]] explicit operator bool() const {
        return held_ != nullptr;
    }

private:
    struct base {
        base()                                  = default;
        base(const base&)                       = delete;
        auto operator=(const base&) -> base&    = delete;
        virtual ~base()                         = default;
        virtual auto run(uint32 worker) -> void = 0;
    };

    template <typename Work>
    struct holder final : base {
        template <typename Given>
        explicit holder(
            Given&& given
        )
            : work{std::forward<Given>(given)} {}

        auto run(
            uint32 worker
        ) -> void override {
            work(worker);
        }

        Work work;
    };

    std::unique_ptr<base> held_;
};

enum class task_error : uint8 {
    empty_task,
    foreign_group,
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

class task_group final {
public:
    explicit task_group(task_executor& executor, uint32 limit = 0);
    ~task_group();

    task_group(const task_group&)                    = delete;
    auto operator=(const task_group&) -> task_group& = delete;
    task_group(task_group&&)                         = delete;
    auto operator=(task_group&&) -> task_group&      = delete;

    auto wait() -> void;
    auto close() -> void;
    [[nodiscard]] auto get_stats() const -> task_group_stats;

private:
    friend task_executor;

    task_executor* executor_;
    std::deque<task> queue_;
    uint32 running_ = 0;
    uint32 peak_    = 0;
    uint32 limit_   = 0;
    bool closed_    = false;
};

class task_executor final {
public:
    explicit task_executor(int32 workers = 0);
    ~task_executor();

    task_executor(const task_executor&)                    = delete;
    auto operator=(const task_executor&) -> task_executor& = delete;
    task_executor(task_executor&&)                         = delete;
    auto operator=(task_executor&&) -> task_executor&      = delete;

    [[nodiscard]] auto submit(task_group& group, task work) -> std::expected<void, task_error>;
    [[nodiscard]] auto get_stats() const -> task_executor_stats;

private:
    friend task_group;

    static constexpr uint32 worker_ceiling_ = 32;

    [[nodiscard]] static auto default_worker_count_() -> uint32;
    auto register_(task_group& group) -> void;
    auto unregister_(task_group& group) -> void;
    auto wait_(const task_group& group) -> void;
    auto close_(task_group& group) -> void;
    [[nodiscard]] auto get_stats_(const task_group& group) const -> task_group_stats;
    auto worker_(uint32 index) -> void;
    [[nodiscard]] auto take_(task& taken, task_group*& group) -> bool;
    auto stop_() -> void;

    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::condition_variable idle_;
    std::vector<task_group*> groups_;
    std::size_t next_group_ = 0;
    uint32 queued_          = 0;
    uint32 running_         = 0;
    uint32 peak_            = 0;
    bool accepting_         = true;
    std::vector<std::thread> workers_;
};

}  // namespace vw
