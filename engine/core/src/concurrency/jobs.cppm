export module vw.core:concurrency.jobs;

import std;

import :types;

export namespace vw {

using job = std::move_only_function<void(uint32)>;

enum class job_error : uint8 {
    empty_job,
    foreign_group,
    closed_group,
    stopped,
};

struct job_group_stats {
    uint32 queued  = 0;
    uint32 running = 0;
    uint32 peak    = 0;
};

struct job_system_stats {
    uint32 workers = 0;
    uint32 queued  = 0;
    uint32 running = 0;
    uint32 peak    = 0;
};

class job_system;

class job_group final {
public:
    explicit job_group(job_system& jobs, uint32 limit = 0);
    ~job_group();

    job_group(const job_group&)                    = delete;
    auto operator=(const job_group&) -> job_group& = delete;
    job_group(job_group&&)                         = delete;
    auto operator=(job_group&&) -> job_group&      = delete;

    auto wait() -> void;
    auto close() -> void;
    [[nodiscard]] auto get_stats() const -> job_group_stats;

private:
    friend job_system;

    job_system* jobs_;
    std::deque<job> queue_;
    uint32 running_ = 0;
    uint32 peak_    = 0;
    uint32 limit_   = 0;
    bool closed_    = false;
};

class job_system final {
public:
    explicit job_system(int32 workers = 0);
    ~job_system();

    job_system(const job_system&)                    = delete;
    auto operator=(const job_system&) -> job_system& = delete;
    job_system(job_system&&)                         = delete;
    auto operator=(job_system&&) -> job_system&      = delete;

    [[nodiscard]] auto submit(job_group& group, job work) -> std::expected<void, job_error>;
    [[nodiscard]] auto get_stats() const -> job_system_stats;

private:
    friend job_group;

    static constexpr uint32 worker_ceiling_ = 32;

    [[nodiscard]] static auto default_worker_count_() -> uint32;
    auto register_(job_group& group) -> void;
    auto unregister_(job_group& group) -> void;
    auto wait_(const job_group& group) -> void;
    auto close_(job_group& group) -> void;
    [[nodiscard]] auto get_stats_(const job_group& group) const -> job_group_stats;
    auto worker_(uint32 index) -> void;
    [[nodiscard]] auto take_(job& taken, job_group*& group) -> bool;
    auto stop_() -> void;

    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::condition_variable idle_;
    std::vector<job_group*> groups_;
    std::size_t next_group_ = 0;
    uint32 queued_          = 0;
    uint32 running_         = 0;
    uint32 peak_            = 0;
    bool accepting_         = true;
    std::vector<std::thread> workers_;
};

}  // namespace vw
