module vw.world.content;

import std;
import vw.core;

namespace vw::content {

page_allocator::page_allocator(
    uint32 head_pages
)
    : end_{head_pages} {}

auto page_allocator::allocate(
    uint32 count
) -> page_run {
    if (count == 0) {
        return {};
    }
    auto best = free_.end();
    for (auto it = free_.begin(); it != free_.end(); ++it) {
        if (it->count >= count && (best == free_.end() || it->count < best->count)) {
            best = it;
        }
    }
    if (best == free_.end()) {
        const page_run grown{.first = end_, .count = count};
        end_ += count;
        return grown;
    }
    const page_run taken{.first = best->first, .count = count};
    best->first += count;
    best->count -= count;
    if (best->count == 0) {
        free_.erase(best);
    }
    return taken;
}

auto page_allocator::reserve(
    page_run run
) -> bool {
    if (run.count == 0) {
        return true;
    }
    if (run.count > std::numeric_limits<uint32>::max() - run.first) {
        return false;
    }
    if (run.first >= end_) {
        if (run.first > end_) {
            free_.push_back({.first = end_, .count = run.first - end_});
        }
        end_ = run.end();
        return true;
    }
    for (auto it = free_.begin(); it != free_.end(); ++it) {
        if (run.first < it->first || run.end() > it->end()) {
            continue;
        }
        const page_run tail{.first = run.end(), .count = it->end() - run.end()};
        it->count = run.first - it->first;
        if (tail.count > 0) {
            it = std::prev(free_.insert(std::next(it), tail));
        }
        if (it->count == 0) {
            free_.erase(it);
        }
        return true;
    }
    return false;
}

auto page_allocator::release(
    page_run run
) -> void {
    if (run.count == 0) {
        return;
    }
    auto next = std::ranges::lower_bound(free_, run.first, {}, &page_run::first);
    if (next != free_.end() && run.end() == next->first) {
        run.count += next->count;
        next = free_.erase(next);
    }
    if (next != free_.begin()) {
        const auto before = std::prev(next);
        if (before->end() == run.first) {
            run  = {.first = before->first, .count = before->count + run.count};
            next = free_.erase(before);
        }
    }
    if (run.end() == end_) {
        end_ = run.first;
        return;
    }
    free_.insert(next, run);
}

auto page_allocator::free_pages() const -> uint32 {
    return std::ranges::fold_left(free_, uint32{0}, [](uint32 total, const page_run& run) {
        return total + run.count;
    });
}

}  // namespace vw::content
