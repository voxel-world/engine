export module vw.gfx:resource.motion_ledger;

import std;

import vw.core;

export namespace vw::gfx {

template <typename Key>
class motion_ledger final {
public:
    [[nodiscard]] auto moves(
        const Key& key
    ) -> bool {
        auto [found, fresh] = moved_in_.try_emplace(key, frame_);
        if (!fresh && found->second == frame_) {
            return false;
        }
        found->second = frame_;
        now_.push_back(key);
        return true;
    }

    [[nodiscard]] auto settle() -> std::vector<Key> {
        std::vector<Key> resting;
        for (const Key& key : before_) {
            const auto found = moved_in_.find(key);
            if (found == moved_in_.end() || found->second == frame_) {
                continue;
            }
            moved_in_.erase(found);
            resting.push_back(key);
        }
        before_ = std::exchange(now_, {});
        ++frame_;
        return resting;
    }

    auto keep(
        std::span<const Key> unsettled
    ) -> void {
        for (const Key& key : unsettled) {
            moved_in_.try_emplace(key, frame_ - 1);
            before_.push_back(key);
        }
    }

    auto forget(
        const Key& key
    ) -> void {
        moved_in_.erase(key);
    }

    [[nodiscard]] auto moving() const -> std::size_t {
        return moved_in_.size();
    }

private:
    uint64 frame_ = 1;
    std::unordered_map<Key, uint64> moved_in_;
    std::vector<Key> now_;
    std::vector<Key> before_;
};

}  // namespace vw::gfx
