module vw.world.content;

import std;
import vw.core;
import :storage.bytes;

namespace vw::content {

namespace {

constexpr uint32 plan_magic   = 0x4C50'5756U;
constexpr uint16 plan_version = 1;
constexpr uint32 most_entries = 1U << 16U;
constexpr uint32 most_numbers = 1U << 20U;

auto put_vec(
    detail::byte_writer& out, vec3i value
) -> void {
    out.put_i32(value.x);
    out.put_i32(value.y);
    out.put_i32(value.z);
}

auto take_vec(
    detail::byte_reader& in
) -> vec3i {
    const int32 x = in.i32();
    const int32 y = in.i32();
    const int32 z = in.i32();
    return {x, y, z};
}

}  // namespace

auto ground_patch::distance_to(
    int32 x, int32 z
) const -> float32 {
    const auto dx = static_cast<float32>(std::max({low.x - x, x - high.x, 0}));
    const auto dz = static_cast<float32>(std::max({low.y - z, z - high.y, 0}));
    return std::sqrt((dx * dx) + (dz * dz));
}

auto encode_region_plan(
    const region_plan& plan
) -> std::vector<uint8> {
    detail::byte_writer out;
    out.put_u32(plan_magic);
    out.put_u16(plan_version);
    out.put_u16(plan.region);
    out.put_u32(static_cast<uint32>(plan.objects.size()));
    for (const placed_object& object : plan.objects) {
        out.put_string(object.kind);
        out.put_u64(object.seed);
        put_vec(out, object.bounds.low);
        put_vec(out, object.bounds.high);
        out.put_u8(object.rotation);
        out.put_u32(static_cast<uint32>(object.numbers.size()));
        for (const int32 number : object.numbers) {
            out.put_i32(number);
        }
    }
    out.put_u32(static_cast<uint32>(plan.ground.size()));
    for (const ground_patch& patch : plan.ground) {
        out.put_i32(patch.low.x);
        out.put_i32(patch.low.y);
        out.put_i32(patch.high.x);
        out.put_i32(patch.high.y);
        out.put_u8(patch.level ? 1 : 0);
        out.put_i32(patch.level.value_or(0));
        out.put_i32(patch.blend);
    }
    auto bytes       = std::move(out).take();
    const uint64 sum = detail::checksum_of(bytes);
    for (uint32 at = 0; at < 8; ++at) {
        bytes.push_back(static_cast<uint8>(sum >> (at * 8)));
    }
    return bytes;
}

auto decode_region_plan(
    std::span<const uint8> bytes
) -> std::expected<region_plan, store_error> {
    constexpr std::size_t tail = 8;
    if (bytes.size() < tail) {
        return std::unexpected(store_error::malformed);
    }
    const auto body = bytes.first(bytes.size() - tail);
    detail::byte_reader sum{bytes.last(tail)};
    detail::byte_reader in{body};
    if (in.u32() != plan_magic) {
        return std::unexpected(store_error::malformed);
    }
    if (in.u16() != plan_version) {
        return std::unexpected(store_error::foreign_version);
    }
    if (sum.u64() != detail::checksum_of(body)) {
        return std::unexpected(store_error::malformed);
    }
    region_plan plan;
    plan.region          = in.u16();
    const uint32 objects = in.u32();
    if (objects > most_entries) {
        return std::unexpected(store_error::malformed);
    }
    for (uint32 at = 0; at < objects && !in.failed(); ++at) {
        placed_object object;
        object.kind          = in.string();
        object.seed          = in.u64();
        object.bounds.low    = take_vec(in);
        object.bounds.high   = take_vec(in);
        object.rotation      = in.u8();
        const uint32 numbers = in.u32();
        if (numbers > most_numbers) {
            return std::unexpected(store_error::malformed);
        }
        for (uint32 number = 0; number < numbers && !in.failed(); ++number) {
            object.numbers.push_back(in.i32());
        }
        plan.objects.push_back(std::move(object));
    }
    const uint32 patches = in.u32();
    if (patches > most_entries) {
        return std::unexpected(store_error::malformed);
    }
    for (uint32 at = 0; at < patches && !in.failed(); ++at) {
        ground_patch patch;
        patch.low.x      = in.i32();
        patch.low.y      = in.i32();
        patch.high.x     = in.i32();
        patch.high.y     = in.i32();
        const bool level = in.u8() != 0;
        const int32 y    = in.i32();
        patch.level      = level ? std::optional{y} : std::nullopt;
        patch.blend      = in.i32();
        plan.ground.push_back(patch);
    }
    if (in.failed() || !in.done()) {
        return std::unexpected(store_error::malformed);
    }
    return plan;
}

}  // namespace vw::content
