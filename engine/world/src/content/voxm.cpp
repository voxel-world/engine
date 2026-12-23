module vw.world.content;

import std;
import vw.core;

namespace vw::content {

namespace detail {
constexpr log::log_category voxm_lc{"voxm"};

auto encoding_name(
    voxm_encoding encoding
) -> std::string_view {
    switch (encoding) {
        case voxm_encoding::rle:
            return "rle";
    }
    return "rle";
}

}  // namespace detail

voxm_serializer::voxm_serializer(
    model_view model
)
    : model_(model) {}

auto voxm_serializer::serialize(
    const std::filesystem::path& filepath
) -> std::expected<void, error_type> {
    std::ostringstream file;
    serialize(file);

    if (!file.good()) {
        const auto path = filepath.generic_u8string();
        log::warn(
            detail::voxm_lc,
            "write error for file: {}",
            std::string_view{reinterpret_cast<const char*>(path.data()), path.size()}
        );
        return std::unexpected(error_type::write_failed);
    }
    const auto written = vw::fs::write_text(filepath, file.view(), vw::fs::write_mode::replace);
    if (!written) {
        log::warn(detail::voxm_lc, "{}", written.error().describe());
        return std::unexpected(
            written.error().operation == vw::fs::file_operation::open ?
                error_type::file_open_failed :
                error_type::write_failed
        );
    }
    return {};
}

auto voxm_serializer::serialize(
    std::ostream& output
) -> void {
    if (!model_.valid()) {
        output.setstate(std::ios_base::failbit);
        return;
    }
    const auto size  = model_.size();
    const auto pivot = model_.pivot();

    output << std::format("# Voxm File Version {}\n", voxm_file_version);
    output << std::format("encoding {}\n", detail::encoding_name(voxm_encoding::rle));
    output << std::format(
        "catalog {} {}.{}\n",
        color_catalog_name,
        color_catalog_version.major,
        color_catalog_version.minor
    );
    output << std::format(
        "catalog {} {}.{}\n",
        material_catalog_name,
        material_catalog_version.major,
        material_catalog_version.minor
    );
    output << std::format("size {} {} {}\n", size.x, size.y, size.z);
    output << std::format("units {}\n", model_.world_units_per_voxel());
    output << std::format("pivot {} {} {}\n", pivot.x, pivot.y, pivot.z);

    for (int32 z = 0; z < size.z; ++z) {
        for (int32 y = 0; y < size.y; ++y) {
            int32 x = 0;
            while (x < size.x) {
                const voxel held = model_.voxel_at({x, y, z});
                if (held == voxel{}) {
                    ++x;
                    continue;
                }

                int32 run = 1;
                while (x + run < size.x && model_.voxel_at({x + run, y, z}) == held) {
                    ++run;
                }

                output << std::format(
                    "r {} {} {} {} {} {}\n", x, y, z, run, held.color.value, held.material.value
                );
                x += run;
            }
        }
    }
    for (int32 z = 0; z < size.z; ++z) {
        for (int32 y = 0; y < size.y; ++y) {
            int32 x = 0;
            while (x < size.x) {
                const auto state = model_.state_at({x, y, z});
                if (state == voxel_state{}) {
                    ++x;
                    continue;
                }
                int32 run = 1;
                while (x + run < size.x && model_.state_at({x + run, y, z}) == state) {
                    ++run;
                }
                output << std::format("s {} {} {} {} {}\n", x, y, z, run, state.bits);
                x += run;
            }
        }
    }
}

voxm_deserializer::voxm_deserializer(
    const voxel_catalog& catalog
)
    : catalog_(&catalog) {}

auto voxm_deserializer::deserialize(
    const std::filesystem::path& filepath
) -> std::expected<model_draft, error_type> {
    auto text = vw::fs::read_text(filepath);
    if (!text) {
        log::warn(detail::voxm_lc, "{}", text.error().describe());
        return std::unexpected(error_type::file_open_failed);
    }
    std::istringstream file{std::move(*text)};
    auto result = deserialize(file);
    if (!result) {
        const auto path = filepath.generic_u8string();
        log::warn(
            detail::voxm_lc,
            "parse error in file: {}",
            std::string_view{reinterpret_cast<const char*>(path.data()), path.size()}
        );
    }
    return result;
}

auto voxm_deserializer::deserialize(
    std::istream& input
) -> std::expected<model_draft, error_type> {
    model_.reset();
    error_    = std::nullopt;
    has_size_ = false;
    pivot_    = vec3f{};
    units_    = 1;
    unknown_voxels_.clear();

    std::string line;
    while (std::getline(input, line)) {
        if (error_.has_value()) {
            break;
        }

        std::istringstream iss(line);
        std::string cmd;
        iss >> cmd;

        if (cmd.empty()) {
            continue;
        }

        if (cmd[0] == '#') {
            process_comment_(iss);
        } else if (cmd == "encoding") {
            process_encoding_(iss);
        } else if (cmd == "size") {
            process_size_(iss);
        } else if (cmd == "units") {
            process_units_(iss);
        } else if (cmd == "pivot") {
            process_pivot_(iss);
        } else if (cmd == "r") {
            process_run_(iss);
        } else if (cmd == "s") {
            process_state_run_(iss);
        } else if (cmd == "catalog") {
            process_catalog_(iss);
        } else {
            log::warn(detail::voxm_lc, "unknown command: {}", cmd);
        }
    }

    if (error_.has_value()) {
        return std::unexpected(*error_);
    }

    if (!ensure_model_()) {
        return std::unexpected(error_type::parse_error);
    }

    model_->compact_pages();
    if (!model_->set_pivot(pivot_)) {
        return std::unexpected(error_type::parse_error);
    }

    return std::move(*model_);
}

auto voxm_deserializer::process_comment_(
    std::istringstream& iss
) -> void {
    const auto version = detail::read_header_version(iss);
    if (!version.has_value()) {
        return;
    }

    if (detail::major_version_differs(*version, voxm_file_version)) {
        log::warn(
            detail::voxm_lc, "unsupported voxm version {}, expected {}", *version, voxm_file_version
        );
        error_ = error_type::unsupported_version;
    }
}

auto voxm_deserializer::process_catalog_(
    std::istringstream& iss
) -> void {
    std::string name;
    std::string version;
    iss >> name >> version;
    const auto dot = version.find('.');
    if (iss.fail() || dot == std::string::npos) {
        error_ = error_type::parse_error;
        return;
    }
    catalog_version stored{};
    const auto* text_end = version.data() + version.size();
    const auto major     = std::from_chars(version.data(), version.data() + dot, stored.major);
    const auto minor     = std::from_chars(version.data() + dot + 1, text_end, stored.minor);
    if (major.ec != std::errc{} || minor.ec != std::errc{} || minor.ptr != text_end) {
        error_ = error_type::parse_error;
        return;
    }
    const auto current = name == color_catalog_name ?
        std::optional{color_catalog_version} :
        name == material_catalog_name ?
        std::optional{material_catalog_version} :
        std::nullopt;
    if (current && !can_read(stored, *current)) {
        log::warn(
            detail::voxm_lc,
            "voxm uses {} catalog {}.{}, this build reads {}.{}",
            name,
            stored.major,
            stored.minor,
            current->major,
            current->minor
        );
        error_ = error_type::unsupported_catalog;
    }
}

auto voxm_deserializer::process_encoding_(
    std::istringstream& iss
) -> void {
    std::string name;
    iss >> name;
    if (iss.fail()) {
        error_ = error_type::parse_error;
        return;
    }

    if (name != detail::encoding_name(voxm_encoding::rle)) {
        log::warn(detail::voxm_lc, "unsupported voxm encoding '{}'", name);
        error_ = error_type::parse_error;
    }
}

auto voxm_deserializer::process_size_(
    std::istringstream& iss
) -> void {
    vec3i size;
    iss >> size.x >> size.y >> size.z;
    if (iss.fail() || size.x <= 0 || size.y <= 0 || size.z <= 0 || size.x > 64 || size.y > 64 ||
        size.z > 64) {
        error_ = error_type::parse_error;
        return;
    }
    if (model_ && model_->read().size() != size) {
        error_ = error_type::parse_error;
        return;
    }

    size_     = size;
    has_size_ = true;
}

auto voxm_deserializer::process_units_(
    std::istringstream& iss
) -> void {
    int32 units = 0;
    iss >> units;
    if (iss.fail() || units <= 0 || (model_ && model_->read().world_units_per_voxel() != units)) {
        error_ = error_type::parse_error;
        return;
    }
    units_ = units;
}

auto voxm_deserializer::process_pivot_(
    std::istringstream& iss
) -> void {
    vec3f pivot;
    iss >> pivot.x >> pivot.y >> pivot.z;
    if (iss.fail()) {
        error_ = error_type::parse_error;
        return;
    }

    pivot_ = pivot;
}

auto voxm_deserializer::process_run_(
    std::istringstream& iss
) -> void {
    if (!ensure_model_()) {
        error_ = error_type::parse_error;
        return;
    }

    vec3i at;
    int32 count     = 0;
    uint32 index    = 0;
    uint32 material = 0;
    iss >> at.x >> at.y >> at.z >> count >> index >> material;
    if (iss.fail() || count <= 0 || index > std::numeric_limits<uint8>::max() ||
        material > std::numeric_limits<uint8>::max()) {
        error_ = error_type::parse_error;
        return;
    }

    if (at.x < 0 || at.x >= size_.x || at.y < 0 || at.z < 0 || at.y >= size_.y || at.z >= size_.z ||
        count > size_.x - at.x) {
        error_ = error_type::parse_error;
        return;
    }

    const auto id = color_id{static_cast<uint8>(index)};

    if (id != color_ids::air && !catalog_->colors.known(id) &&
        unknown_voxels_.insert(id.value).second) {
        log::warn(
            detail::voxm_lc,
            "voxel {} is not in the catalog and will draw as the missing voxel",
            index
        );
    }

    for (int32 i = 0; i < count; ++i) {
        if (!model_->set_voxel(
                vec3i{at.x + i, at.y, at.z}, voxel{id, material_id{static_cast<uint8>(material)}}
            )) {
            error_ = error_type::parse_error;
            return;
        }
    }
}

auto voxm_deserializer::process_state_run_(
    std::istringstream& iss
) -> void {
    if (!ensure_model_()) {
        error_ = error_type::parse_error;
        return;
    }
    vec3i at;
    int32 count = 0;
    uint32 bits = 0;
    iss >> at.x >> at.y >> at.z >> count >> bits;
    if (iss.fail() || count <= 0 || bits > std::numeric_limits<uint8>::max() || at.x < 0 ||
        at.x >= size_.x || at.y < 0 || at.y >= size_.y || at.z < 0 || at.z >= size_.z ||
        count > size_.x - at.x) {
        error_ = error_type::parse_error;
        return;
    }
    for (int32 i = 0; i < count; ++i) {
        if (!model_->set_state({at.x + i, at.y, at.z}, voxel_state{static_cast<uint8>(bits)})) {
            error_ = error_type::parse_error;
            return;
        }
    }
}

auto voxm_deserializer::ensure_model_() -> bool {
    if (model_) {
        return true;
    }

    if (!has_size_) {
        return false;
    }

    auto draft = model_draft::create(size_, units_);
    if (!draft) {
        return false;
    }
    model_.emplace(std::move(*draft));
    return true;
}

}  // namespace vw::content
