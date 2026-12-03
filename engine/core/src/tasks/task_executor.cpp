module;

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

module vw.core;

import std;

namespace vw {

namespace {

auto yield_to_frame_thread() -> void {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#endif
}

}  // namespace

task_queue::task_queue(
    task_executor& executor, uint32 limit
)
    : executor_(&executor), limit_(limit) {}

auto task_queue::join_() -> void {
    executor_->register_(*this);
}

auto task_queue::leave_() -> void {
    close();
    executor_->unregister_(*this);
}

auto task_queue::open_() -> std::expected<std::unique_lock<std::mutex>, task_error> {
    return executor_->open_(*this);
}

auto task_queue::accept_(
    std::unique_lock<std::mutex> guard
) -> void {
    executor_->accept_(*this, std::move(guard));
}

auto task_queue::wait() -> void {
    executor_->wait_(*this);
}

auto task_queue::close() -> void {
    executor_->close_(*this);
}

auto task_queue::get_stats() const -> task_group_stats {
    return executor_->get_stats_(*this);
}

auto task_executor::default_worker_count_() -> uint32 {
    const auto hardware = std::thread::hardware_concurrency();
    if (hardware <= 1) {
        return 1;
    }
    return std::min(hardware - 1, worker_ceiling_);
}

task_executor::task_executor(
    int32 workers
) {
    const uint32 count = workers <= 0 ?
        default_worker_count_() :
        std::min(static_cast<uint32>(workers), worker_ceiling_);

    workers_.reserve(count);
    try {
        for (uint32 index = 0; index < count; ++index) {
            workers_.emplace_back(&task_executor::worker_, this, index);
        }
    } catch (...) {
        stop_();
        throw;
    }
}

task_executor::~task_executor() {
    stop_();
}

auto task_executor::register_(
    task_queue& group
) -> void {
    const std::scoped_lock guard(mutex_);
    group.closed_ = !accepting_;
    groups_.push_back(&group);
}

auto task_executor::unregister_(
    task_queue& group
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

auto task_executor::open_(
    const task_queue& group
) -> std::expected<std::unique_lock<std::mutex>, task_error> {
    std::unique_lock guard(mutex_);
    if (!accepting_) {
        return std::unexpected(task_error::stopped);
    }
    if (group.closed_) {
        return std::unexpected(task_error::closed_group);
    }
    return guard;
}

auto task_executor::accept_(
    task_queue& group, std::unique_lock<std::mutex> guard
) -> void {
    ++group.queued_;
    group.peak_ = std::max(group.peak_, group.queued_ + group.running_);
    ++queued_;
    peak_ = std::max(peak_, queued_ + running_);
    guard.unlock();
    ready_.notify_one();
}

auto task_executor::take_(
    std::unique_lock<std::mutex>& guard
) -> task_queue* {
    while (true) {
        for (std::size_t step = 0; step < groups_.size(); ++step) {
            const std::size_t candidate = (next_group_ + step) % groups_.size();
            task_queue& source          = *groups_[candidate];
            if (source.queued_ == 0) {
                continue;
            }
            if (source.limit_ != 0 && source.running_ >= source.limit_) {
                continue;
            }

            --source.queued_;
            ++source.running_;
            --queued_;
            ++running_;

            next_group_ = (candidate + 1) % groups_.size();
            return &source;
        }

        if (!accepting_) {
            return nullptr;
        }

        ready_.wait(guard);
    }
}

auto task_executor::worker_(
    uint32 index
) -> void {
    yield_to_frame_thread();

    while (true) {
        std::unique_lock guard(mutex_);
        task_queue* const group = take_(guard);
        if (group == nullptr) {
            return;
        }

        group->run_front_(guard, index);

        guard.lock();
        --group->running_;
        --running_;
        guard.unlock();
        ready_.notify_all();
        idle_.notify_all();
    }
}

auto task_executor::wait_(
    const task_queue& group
) -> void {
    std::unique_lock guard(mutex_);
    idle_.wait(guard, [&group] { return group.queued_ == 0 && group.running_ == 0; });
}

auto task_executor::close_(
    task_queue& group
) -> void {
    std::unique_lock guard(mutex_);
    group.closed_ = true;
    idle_.wait(guard, [&group] { return group.queued_ == 0 && group.running_ == 0; });
}

auto task_executor::stop_() -> void {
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

auto task_executor::get_stats_(
    const task_queue& group
) const -> task_group_stats {
    const std::scoped_lock guard(mutex_);
    return {
        .queued  = group.queued_,
        .running = group.running_,
        .peak    = group.peak_,
    };
}

auto task_executor::get_stats() const -> task_executor_stats {
    const std::scoped_lock guard(mutex_);
    return {
        .workers = static_cast<uint32>(workers_.size()),
        .queued  = queued_,
        .running = running_,
        .peak    = peak_,
    };
}

}  // namespace vw
