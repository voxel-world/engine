module vw.world.content:storage.bytes;

import std;

import vw.core;

namespace vw::content::detail {

[[nodiscard]] constexpr auto checksum_of(
    std::span<const uint8> bytes
) -> uint64 {
    uint64 held = 0xCBF2'9CE4'8422'2325ULL;
    for (const uint8 byte : bytes) {
        held = (held ^ byte) * 0x0000'0100'0000'01B3ULL;
    }
    return held;
}

class byte_writer {
public:
    auto put_u8(
        uint8 value
    ) -> void {
        bytes_.push_back(value);
    }

    auto put_u16(
        uint16 value
    ) -> void {
        put_le_(value, 2);
    }

    auto put_u32(
        uint32 value
    ) -> void {
        put_le_(value, 4);
    }

    auto put_u64(
        uint64 value
    ) -> void {
        put_u32(static_cast<uint32>(value));
        put_u32(static_cast<uint32>(value >> 32U));
    }

    auto put_i32(
        int32 value
    ) -> void {
        put_le_(static_cast<uint32>(value), 4);
    }

    auto put_bytes(
        std::span<const uint8> values
    ) -> void {
        bytes_.insert(bytes_.end(), values.begin(), values.end());
    }

    template <typename T>
        requires(sizeof(T) == 1 && std::is_trivially_copyable_v<T>)
    auto put_cells(
        std::span<const T> values
    ) -> void {
        const auto* first = reinterpret_cast<const uint8*>(values.data());
        bytes_.insert(bytes_.end(), first, first + values.size());
    }

    auto put_string(
        std::string_view text
    ) -> void {
        put_u16(static_cast<uint16>(text.size()));
        const auto* first = reinterpret_cast<const uint8*>(text.data());
        bytes_.insert(bytes_.end(), first, first + text.size());
    }

    [[nodiscard]] auto open_section(
        uint32 tag
    ) -> std::size_t {
        put_u32(tag);
        const std::size_t at = bytes_.size();
        put_u32(0);
        return at;
    }

    auto close_section(
        std::size_t at
    ) -> void {
        const auto size = static_cast<uint32>(bytes_.size() - at - 4);
        for (std::size_t i = 0; i < 4; ++i) {
            bytes_[at + i] = static_cast<uint8>(size >> (i * 8));
        }
    }

    [[nodiscard]] auto size() const -> std::size_t {
        return bytes_.size();
    }

    [[nodiscard]] auto take() && -> std::vector<uint8> {
        return std::move(bytes_);
    }

private:
    auto put_le_(
        uint32 value, uint32 count
    ) -> void {
        for (uint32 i = 0; i < count; ++i) {
            bytes_.push_back(static_cast<uint8>(value >> (i * 8)));
        }
    }

    std::vector<uint8> bytes_;
};

class byte_reader {
public:
    explicit byte_reader(
        std::span<const uint8> bytes
    )
        : bytes_{bytes} {}

    [[nodiscard]] auto u8() -> uint8 {
        return static_cast<uint8>(le_(1));
    }

    [[nodiscard]] auto u16() -> uint16 {
        return static_cast<uint16>(le_(2));
    }

    [[nodiscard]] auto u32() -> uint32 {
        return le_(4);
    }

    [[nodiscard]] auto u64() -> uint64 {
        const uint64 low = u32();
        return low | (static_cast<uint64>(u32()) << 32U);
    }

    [[nodiscard]] auto i32() -> int32 {
        return static_cast<int32>(le_(4));
    }

    [[nodiscard]] auto bytes(
        std::size_t count
    ) -> std::span<const uint8> {
        if (failed_ || bytes_.size() - at_ < count) {
            failed_ = true;
            return {};
        }
        const auto taken = bytes_.subspan(at_, count);
        at_ += count;
        return taken;
    }

    template <typename T>
        requires(sizeof(T) == 1 && std::is_trivially_copyable_v<T>)
    auto cells(
        std::span<T> out
    ) -> void {
        const auto taken = bytes(out.size());
        if (!failed_) {
            std::memcpy(out.data(), taken.data(), out.size());
        }
    }

    [[nodiscard]] auto string() -> std::string {
        const uint16 length = u16();
        const auto taken    = bytes(length);
        return failed_ ?
            std::string{} :
            std::string{reinterpret_cast<const char*>(taken.data()), taken.size()};
    }

    [[nodiscard]] auto failed() const -> bool {
        return failed_;
    }

    [[nodiscard]] auto done() const -> bool {
        return at_ == bytes_.size();
    }

    [[nodiscard]] auto remaining() const -> std::size_t {
        return bytes_.size() - at_;
    }

private:
    [[nodiscard]] auto le_(
        uint32 count
    ) -> uint32 {
        const auto taken = bytes(count);
        if (failed_) {
            return 0;
        }
        uint32 value = 0;
        for (uint32 i = 0; i < count; ++i) {
            value |= static_cast<uint32>(taken[i]) << (i * 8);
        }
        return value;
    }

    std::span<const uint8> bytes_;
    std::size_t at_ = 0;
    bool failed_    = false;
};

}  // namespace vw::content::detail
