export module vw.world.content:storage.pages;

import std;

import vw.core;

export namespace vw::content {

struct page_run {
    uint32 first = 0;
    uint32 count = 0;

    [[nodiscard]] constexpr auto end() const -> uint32 {
        return first + count;
    }

    auto operator==(const page_run&) const -> bool = default;
};

// см. docs/architecture/world.md#файл-тайла
class page_allocator {
public:
    explicit page_allocator(uint32 head_pages = 0);

    [[nodiscard]] auto allocate(uint32 count) -> page_run;
    [[nodiscard]] auto reserve(page_run run) -> bool;
    auto release(page_run run) -> void;

    [[nodiscard]] auto end() const -> uint32 {
        return end_;
    }

    [[nodiscard]] auto free_runs() const -> std::span<const page_run> {
        return free_;
    }

    [[nodiscard]] auto free_pages() const -> uint32;

private:
    std::vector<page_run> free_;
    uint32 end_ = 0;
};

}  // namespace vw::content
