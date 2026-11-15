module;

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

module vw.runtime.jobs;

import std;

namespace vw {

namespace {

auto yield_to_frame_thread() -> void {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#endif
}

}  // namespace

job_group::job_group(
    job_system& jobs, uint32 limit
)
    : jobs_(&jobs), limit_(limit) {
    jobs_->register_(*this);
}

job_group::~job_group() {
    close();
    jobs_->unregister_(*this);
}

auto job_group::wait() -> void {
    jobs_->wait_(*this);
}

auto job_group::close() -> void {
    jobs_->close_(*this);
}

auto job_group::get_stats() const -> job_group_stats {
    return jobs_->get_stats_(*this);
}

auto job_system::default_worker_count_() -> uint32 {
    const auto hardware = std::thread::hardware_concurrency();
    if (hardware <= 1) {
        return 1;
    }
    return std::min(hardware - 1, worker_ceiling_);
}

job_system::job_system(
    int32 workers
) {
    const uint32 count = workers <= 0 ?
        default_worker_count_() :
        std::min(static_cast<uint32>(workers), worker_ceiling_);

    workers_.reserve(count);
    try {
        for (uint32 index = 0; index < count; ++index) {
            workers_.emplace_back(&job_system::worker_, this, index);
        }
    } catch (...) {
        stop_();
        throw;
    }
}

job_system::~job_system() {
    stop_();
}

auto job_system::register_(
    job_group& group
) -> void {
    const std::scoped_lock guard(mutex_);
    group.closed_ = !accepting_;
    groups_.push_back(&group);
}

auto job_system::unregister_(
    job_group& group
) -> void {
    const std::scoped_lock guard(mutex_);
    const auto found = std::ranges::find(groups_, &group);
    const auto at    = static_cast<std::size_t>(found - groups_.begin());
    groups_.erase(found);
    if (at < next_group_) {
        --next_group_;
    }
    if (next_group_ >= groups_.size()) {
        next_group_ = 0;
    }
}

auto job_system::submit(
    job_group& group, job work
) -> std::expected<void, job_error> {
    if (!work) {
        return std::unexpected(job_error::empty_job);
    }
    if (group.jobs_ != this) {
        return std::unexpected(job_error::foreign_group);
    }
    {
        const std::scoped_lock guard(mutex_);
        if (!accepting_) {
            return std::unexpected(job_error::stopped);
        }
        if (group.closed_) {
            return std::unexpected(job_error::closed_group);
        }

        group.queue_.push_back(std::move(work));
        group.peak_ =
            std::max(group.peak_, static_cast<uint32>(group.queue_.size()) + group.running_);
        ++queued_;
        peak_ = std::max(peak_, queued_ + running_);
    }
    ready_.notify_one();
    return {};
}

auto job_system::take_(
    job& taken, job_group*& group
) -> bool {
    std::unique_lock guard(mutex_);

    while (true) {
        for (std::size_t step = 0; step < groups_.size(); ++step) {
            const std::size_t candidate = (next_group_ + step) % groups_.size();
            job_group& source           = *groups_[candidate];
            if (source.queue_.empty()) {
                continue;
            }
            if (source.limit_ != 0 && source.running_ >= source.limit_) {
                continue;
            }

            taken = std::move(source.queue_.front());
            source.queue_.pop_front();
            ++source.running_;
            --queued_;
            ++running_;

            next_group_ = (candidate + 1) % groups_.size();
            group       = &source;
            return true;
        }

        if (!accepting_) {
            return false;
        }

        ready_.wait(guard);
    }
}

auto job_system::worker_(
    uint32 index
) -> void {
    yield_to_frame_thread();

    while (true) {
        job work;
        job_group* group = nullptr;
        if (!take_(work, group)) {
            return;
        }

        work(index);
        work = nullptr;

        {
            const std::scoped_lock guard(mutex_);
            --group->running_;
            --running_;
        }
        ready_.notify_all();
        idle_.notify_all();
    }
}

auto job_system::wait_(
    const job_group& group
) -> void {
    std::unique_lock guard(mutex_);
    idle_.wait(guard, [&group] { return group.queue_.empty() && group.running_ == 0; });
}

auto job_system::close_(
    job_group& group
) -> void {
    std::unique_lock guard(mutex_);
    group.closed_ = true;
    idle_.wait(guard, [&group] { return group.queue_.empty() && group.running_ == 0; });
}

auto job_system::stop_() -> void {
    {
        const std::scoped_lock guard(mutex_);
        accepting_ = false;
    }
    ready_.notify_all();

    for (auto& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

auto job_system::get_stats_(
    const job_group& group
) const -> job_group_stats {
    const std::scoped_lock guard(mutex_);
    return {
        .queued  = static_cast<uint32>(group.queue_.size()),
        .running = group.running_,
        .peak    = group.peak_,
    };
}

auto job_system::get_stats() const -> job_system_stats {
    const std::scoped_lock guard(mutex_);
    return {
        .workers = static_cast<uint32>(workers_.size()),
        .queued  = queued_,
        .running = running_,
        .peak    = peak_,
    };
}

}  // namespace vw
