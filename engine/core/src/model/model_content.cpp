module;

#if defined(__AVX2__)
#include <immintrin.h>
#endif

module vw.core;

import std;

namespace vw::content::detail {

auto expand_page_codes(
    const uint8* codes, const uint8* values, uint8* out
) -> void {
#if defined(__AVX2__)
    const __m128i table    = _mm_loadu_si128(reinterpret_cast<const __m128i*>(values));
    const __m128i low_mask = _mm_set1_epi8(0x0F);
    for (int32 at = 0; at < page_dictionary_code_bytes; at += 16) {
        const __m128i packed = _mm_loadu_si128(reinterpret_cast<const __m128i*>(codes + at));
        const __m128i low    = _mm_and_si128(packed, low_mask);
        const __m128i high   = _mm_and_si128(_mm_srli_epi16(packed, 4), low_mask);
        const __m128i even   = _mm_shuffle_epi8(table, low);
        const __m128i odd    = _mm_shuffle_epi8(table, high);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + (at * 2)), _mm_unpacklo_epi8(even, odd));
        _mm_storeu_si128(
            reinterpret_cast<__m128i*>(out + (at * 2) + 16), _mm_unpackhi_epi8(even, odd)
        );
    }
#else
    for (int32 at = 0; at < page_dictionary_code_bytes; ++at) {
        out[2 * at]       = values[codes[at] & 15U];
        out[(2 * at) + 1] = values[codes[at] >> 4U];
    }
#endif
}

auto encode_page_codes(
    const uint8* cells, uint8* codes, uint8* values, uint8& count
) -> bool {
    constexpr uint8 unassigned = 0xFF;
    std::array<uint8, 256> code_of;
    code_of.fill(unassigned);
    std::fill_n(values, page_dictionary_capacity, uint8{0});
    uint32 used = 0;
    for (int32 cell = 0; cell < voxel_page_volume; cell += 2) {
        uint8 pair = 0;
        for (int32 half = 0; half < 2; ++half) {
            const uint8 value = cells[cell + half];
            uint8& code       = code_of[value];
            if (code == unassigned) {
                if (used == page_dictionary_capacity) {
                    return false;
                }
                code         = static_cast<uint8>(used);
                values[used] = value;
                ++used;
            }
            pair = static_cast<uint8>(pair | (code << (half * 4)));
        }
        codes[cell / 2] = pair;
    }
    count = static_cast<uint8>(used);
    return true;
}

}  // namespace vw::content::detail

namespace vw::content {
namespace {
auto dense_occupancy_rows(
    std::span<const color_id> cells
) -> std::array<uint8, 64> {
    std::array<uint8, 64> masks;
#if defined(__AVX2__)
    const auto zero = _mm256_setzero_si256();
    for (int32 offset = 0; offset < voxel_page_volume; offset += 32) {
        const auto packed =
            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(cells.data() + offset));
        const uint32 bits =
            ~static_cast<uint32>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(packed, zero)));
        for (int32 row = 0; row < 4; ++row) {
            masks[static_cast<std::size_t>((offset / voxel_page_size) + row)] =
                static_cast<uint8>(bits >> (row * voxel_page_size));
        }
    }
#else
    for (int32 z = 0; z < voxel_page_size; ++z) {
        for (int32 y = 0; y < voxel_page_size; ++y) {
            masks[static_cast<std::size_t>(voxel_page_row_index(y, z))] = static_cast<uint8>(
                detail::color_row_bits(cells.data() + voxel_page_local_index(0, y, z))
            );
        }
    }
#endif
    return masks;
}

auto transposed_bytes(
    uint64 rows
) -> uint64 {
    uint64 swapped = (rows ^ (rows >> 7)) & 0x00AA00AA00AA00AAULL;
    rows           = rows ^ swapped ^ (swapped << 7);
    swapped        = (rows ^ (rows >> 14)) & 0x0000CCCC0000CCCCULL;
    rows           = rows ^ swapped ^ (swapped << 14);
    swapped        = (rows ^ (rows >> 28)) & 0x00000000F0F0F0F0ULL;
    return rows ^ swapped ^ (swapped << 28);
}

auto spread_columns(
    voxel_occupancy& out, int32 y, int32 x0, int32 z0, uint64 rows
) -> void {
    const uint64 columns = transposed_bytes(rows);
    for (int32 lx = 0; lx < voxel_page_size; ++lx) {
        const uint64 column = (columns >> (lx * 8)) & 0xFFU;
        if (column != 0) {
            out.set_zrow(y, x0 + lx, column << z0);
        }
    }
}

auto drop_owned(
    std::vector<uint32>& owned, uint32 slot
) -> void {
    const auto it = std::ranges::find(owned, slot);
    if (it != owned.end()) {
        std::iter_swap(it, owned.end() - 1);
        owned.pop_back();
    }
}

struct page_summary {
    color_id solid{};
    bool air   = false;
    bool mixed = false;
};

[[nodiscard]] auto classify_page(
    const page_pool::page_type& page
) -> page_summary {
    constexpr uint64 lanes = 0x0101010101010101ULL;

    page_summary out;

    for (std::size_t at = 0; at < page.size(); at += sizeof(uint64)) {
        uint64 word = 0;
        std::memcpy(&word, &page[at], sizeof(word));

        if (word == 0) {
            out.air = true;
            continue;
        }

        if (out.solid.is_empty()) {
            for (uint32 lane = 0; lane < sizeof(uint64); ++lane) {
                const auto value = static_cast<uint8>(word >> (lane * 8));
                if (value != 0) {
                    out.solid = color_id{value};
                    break;
                }
            }
        }

        if (word == lanes * out.solid.value) {
            continue;
        }

        for (uint32 lane = 0; lane < sizeof(uint64); ++lane) {
            const auto value = static_cast<uint8>(word >> (lane * 8));
            if (value == 0) {
                out.air = true;
            } else if (value != out.solid.value) {
                out.mixed = true;
                return out;
            }
        }
    }

    return out;
}

[[nodiscard]] auto classify_page(
    const page_pool::page_type& page, vec3i extent
) -> page_summary {
    if (extent == vec3i{voxel_page_size, voxel_page_size, voxel_page_size}) {
        return classify_page(page);
    }
    const color_id first = page.front();
    for (int32 z = 0; z < extent.z; ++z) {
        for (int32 y = 0; y < extent.y; ++y) {
            for (int32 x = 0; x < extent.x; ++x) {
                if (page[static_cast<std::size_t>(voxel_page_local_index(x, y, z))] != first) {
                    return {.mixed = true};
                }
            }
        }
    }
    return {.solid = first, .air = first.is_empty()};
}

}  // namespace

voxel_content::voxel_content(
    page_pool& pool, int32 width, int32 height, int32 depth, int32 world_units_per_voxel
)
    : pool_ptr_(&pool)
    , width_(width)
    , height_(height)
    , depth_(depth)
    , world_units_per_voxel_(world_units_per_voxel) {
    constexpr int32 largest = std::numeric_limits<int32>::max() - page_size + 1;
    if (width <= 0 || height <= 0 || depth <= 0 || world_units_per_voxel <= 0 || width > largest ||
        height > largest || depth > largest) {
        throw std::invalid_argument("voxel content extents and voxel units must be positive");
    }
    pages_x_        = (width + page_size - 1) / page_size;
    pages_y_        = (height + page_size - 1) / page_size;
    pages_z_        = (depth + page_size - 1) / page_size;
    const uint64 xy = static_cast<uint64>(pages_x_) * pages_y_;
    if (xy > static_cast<uint64>(std::numeric_limits<int32>::max()) / pages_z_) {
        throw std::length_error("voxel content directory exceeds its index range");
    }
    pages_.resize(static_cast<std::size_t>(xy) * pages_z_);
    materials_ = material_layer{pages_.size(), size()};
    states_    = state_layer{pages_.size(), size()};
}

voxel_content::~voxel_content() {
    release_all_pages_();
}

voxel_content::voxel_content(
    voxel_content&& other
) noexcept
    : pool_ptr_(std::exchange(other.pool_ptr_, nullptr))
    , width_(other.width_)
    , height_(other.height_)
    , depth_(other.depth_)
    , world_units_per_voxel_(other.world_units_per_voxel_)
    , pivot_(other.pivot_)
    , pages_x_(other.pages_x_)
    , pages_y_(other.pages_y_)
    , pages_z_(other.pages_z_)
    , pages_(std::move(other.pages_))
    , owned_dense_(std::move(other.owned_dense_))
    , owned_coded_(std::move(other.owned_coded_))
    , writable_dense_(std::move(other.writable_dense_))
    , copied_color_pages_(other.copied_color_pages_)
    , materials_(std::move(other.materials_))
    , states_(std::move(other.states_))
    , fill_(other.fill_)
    , fill_known_(other.fill_known_) {}

auto voxel_content::operator=(
    voxel_content&& other
) noexcept -> voxel_content& {
    if (this != &other) {
        release_all_pages_();
        pool_ptr_              = std::exchange(other.pool_ptr_, nullptr);
        width_                 = other.width_;
        height_                = other.height_;
        depth_                 = other.depth_;
        world_units_per_voxel_ = other.world_units_per_voxel_;
        pivot_                 = other.pivot_;
        pages_x_               = other.pages_x_;
        pages_y_               = other.pages_y_;
        pages_z_               = other.pages_z_;
        pages_                 = std::move(other.pages_);
        owned_dense_           = std::move(other.owned_dense_);
        owned_coded_           = std::move(other.owned_coded_);
        writable_dense_        = std::move(other.writable_dense_);
        copied_color_pages_    = other.copied_color_pages_;
        materials_             = std::move(other.materials_);
        states_                = std::move(other.states_);
        fill_                  = other.fill_;
        fill_known_            = other.fill_known_;
    }
    return *this;
}

auto voxel_content::prepare_read() -> void {
    static_cast<void>(code_pages_(true));
    static_cast<void>(materials_.code_pages(true));
    static_cast<void>(states_.code_pages(true));
    static_cast<void>(scan_fill());
}

auto voxel_content::fork_shared() const -> voxel_content {
    voxel_content result{*pool_ptr_, width_, height_, depth_, world_units_per_voxel_};
    result.pivot_     = pivot_;
    result.pages_     = pages_;
    result.materials_ = materials_.fork_shared();
    result.states_    = states_.fork_shared();
    result.writable_dense_.assign(pages_.size(), uint8{0});
    writable_dense_.assign(pages_.size(), uint8{0});
    auto owned = owned_dense_;
    pool_ptr_->retain_dense_batch(owned);
    result.owned_dense_ = std::move(owned);
    auto coded          = owned_coded_;
    pool_ptr_->retain_coded_batch(coded);
    result.owned_coded_ = std::move(coded);
    result.fill_        = fill_;
    result.fill_known_  = fill_known_;
    return result;
}

auto voxel_content::set_voxel(
    int32 x, int32 y, int32 z, voxel value
) -> void {
    set_voxel_raw_(x, y, z, value);
}

auto voxel_content::set_state(
    int32 x, int32 y, int32 z, voxel_state state
) -> void {
    if (is_empty(x, y, z)) {
        return;
    }

    states_.set(
        static_cast<std::size_t>(page_index(x / page_size, y / page_size, z / page_size)),
        voxel_page_local_index(x % page_size, y % page_size, z % page_size),
        state
    );
}

auto voxel_content::set_voxel_raw_(
    int32 x, int32 y, int32 z, voxel value
) -> void {
    const color_id index = value.color;

    if (!states_.blank() && get_voxel(x, y, z) != value) {
        states_.set(
            static_cast<std::size_t>(page_index(x / page_size, y / page_size, z / page_size)),
            voxel_page_local_index(x % page_size, y % page_size, z % page_size),
            voxel_state{}
        );
    }

    fill_known_    = false;
    const int32 px = x / page_size;
    const int32 py = y / page_size;
    const int32 pz = z / page_size;
    const int32 li = voxel_page_local_index(x % page_size, y % page_size, z % page_size);
    auto& entry    = pages_[page_index(px, py, pz)];

    materials_.set(
        static_cast<std::size_t>(page_index(px, py, pz)),
        li,
        index.is_empty() ? material_id{} : value.material
    );

    switch (entry.mode()) {
        case page_mode::empty:
            if (index.is_empty()) {
                return;
            }
            promote_to_dense(px, py, pz)[li] = index;
            break;
        case page_mode::uniform:
            if (index == entry.fill_color()) {
                return;
            }
            promote_to_dense(px, py, pz)[li] = index;
            break;
        case page_mode::coded:
            if (pool_ptr_->get_coded(entry.dense_slot()).at(static_cast<std::size_t>(li)) ==
                index) {
                return;
            }
            promote_to_dense(px, py, pz)[li] = index;
            break;
        case page_mode::dense:
            if (!writable_dense_.empty() &&
                writable_dense_[static_cast<std::size_t>(page_index(px, py, pz))] == 0) {
                if (pool_ptr_->get_dense(entry.dense_slot())[li] == index) {
                    break;
                }
                ensure_writable_(page_index(px, py, pz));
            }
            pool_ptr_->get_dense(entry.dense_slot())[li] = index;
            break;
    }
}

auto build_occupancy(
    model_view view, voxel_occupancy& out
) -> bool {
    const auto size      = view.size();
    const auto counts    = detail::voxel_page_of(view.size() + vec3i{voxel_page_size - 1});
    constexpr int32 ps   = voxel_page_size;
    constexpr int32 side = voxel_occupancy::side;

    if (size.x != side || size.y != side || size.z != side) {
        return false;
    }

    out.clear();

    for (int32 px = 0; px < counts.x; ++px) {
        const int32 x0 = px * ps;

        for (int32 py = 0; py < counts.y; ++py) {
            for (int32 pz = 0; pz < counts.z; ++pz) {
                const auto colors = view.page_at({px, py, pz}).colors;
                if (colors.is_uniform() && colors.uniform.is_empty()) {
                    continue;
                }

                const int32 y0 = py * ps;
                const int32 z0 = pz * ps;

                if (colors.is_uniform()) {
                    const uint64 xspan = uint64{0xFF} << x0;
                    const uint64 zspan = uint64{0xFF} << z0;
                    for (int32 ly = 0; ly < ps; ++ly) {
                        for (int32 l = 0; l < ps; ++l) {
                            out.set_row(y0 + ly, z0 + l, xspan);
                            out.set_zrow(y0 + ly, x0 + l, zspan);
                        }
                    }
                    continue;
                }

                std::array<color_id, voxel_page_volume> scratch;
                const auto masks = dense_occupancy_rows(colors.cells(scratch));
                for (int32 ly = 0; ly < ps; ++ly) {
                    uint64 rows = 0;
                    for (int32 lz = 0; lz < ps; ++lz) {
                        const uint64 bits =
                            masks[static_cast<std::size_t>(voxel_page_row_index(ly, lz))];
                        if (bits == 0) {
                            continue;
                        }

                        out.set_row(y0 + ly, z0 + lz, bits << x0);
                        rows |= bits << (lz * 8);
                    }
                    if (rows != 0) {
                        spread_columns(out, y0 + ly, x0, z0, rows);
                    }
                }
            }
        }
    }

    return true;
}

auto voxel_content::build_occupancy(
    voxel_occupancy& out
) const -> bool {
    return vw::content::build_occupancy(model_view{*this, 0}, out);
}

auto build_rows_page_by_page(
    model_view view, voxel_occupancy& out
) -> bool {
    const auto size      = view.size();
    const auto counts    = detail::voxel_page_of(view.size() + vec3i{voxel_page_size - 1});
    constexpr int32 ps   = voxel_page_size;
    constexpr int32 side = voxel_occupancy::side;

    if (size.x != side || size.y != side || size.z != side) {
        return false;
    }

    out.rows.fill(0);

    for (int32 px = 0; px < counts.x; ++px) {
        const int32 x0 = px * ps;

        for (int32 py = 0; py < counts.y; ++py) {
            const int32 y0 = py * ps;

            for (int32 pz = 0; pz < counts.z; ++pz) {
                const auto colors = view.page_at({px, py, pz}).colors;
                if (colors.is_uniform() && colors.uniform.is_empty()) {
                    continue;
                }

                const int32 z0 = pz * ps;

                if (colors.is_uniform()) {
                    const uint64 span = uint64{0xFF} << x0;
                    for (int32 ly = 0; ly < ps; ++ly) {
                        for (int32 lz = 0; lz < ps; ++lz) {
                            out.rows[((y0 + ly) * side) + z0 + lz] |= span;
                        }
                    }
                    continue;
                }

                std::array<color_id, voxel_page_volume> scratch;
                const auto masks = dense_occupancy_rows(colors.cells(scratch));
                for (int32 ly = 0; ly < ps; ++ly) {
                    for (int32 lz = 0; lz < ps; ++lz) {
                        out.rows[((y0 + ly) * side) + z0 + lz] |=
                            uint64{masks[static_cast<std::size_t>(voxel_page_row_index(ly, lz))]}
                            << x0;
                    }
                }
            }
        }
    }

    return true;
}

auto voxel_content::build_rows_page_by_page(
    voxel_occupancy& out
) const -> bool {
    return vw::content::build_rows_page_by_page(model_view{*this, 0}, out);
}

auto build_bit_rows(
    model_view view, std::span<uint32> out
) -> void {
    const auto size    = view.size();
    const auto counts  = detail::voxel_page_of(view.size() + vec3i{voxel_page_size - 1});
    constexpr int32 ps = voxel_page_size;

    const uint32 row_words = bit_row_words(size.x);
    const auto needed = static_cast<std::size_t>(row_words) * static_cast<std::size_t>(size.y) *
        static_cast<std::size_t>(size.z);
    if (out.size() != needed) {
        throw std::invalid_argument("bit rows need a span of exactly the model volume");
    }

    std::ranges::fill(out, uint32{0});

    const uint32 tail_bits = static_cast<uint32>(size.x) & 31U;
    const uint32 tail_mask = tail_bits == 0 ? ~uint32{0} : (uint32{1} << tail_bits) - 1;

    for (int32 pz = 0; pz < counts.z; ++pz) {
        for (int32 py = 0; py < counts.y; ++py) {
            for (int32 px = 0; px < counts.x; ++px) {
                const auto colors = view.page_at({px, py, pz}).colors;
                if (colors.is_uniform() && colors.uniform.is_empty()) {
                    continue;
                }

                const bool whole = colors.is_uniform();
                std::array<color_id, voxel_page_volume> scratch;
                const auto masks =
                    whole ? std::array<uint8, 64>{} : dense_occupancy_rows(colors.cells(scratch));
                const auto word   = static_cast<std::size_t>((px * ps) >> 5);
                const uint32 from = static_cast<uint32>(px * ps) & 31U;

                for (int32 lz = 0; lz < ps; ++lz) {
                    const int32 z = (pz * ps) + lz;
                    if (z >= size.z) {
                        break;
                    }
                    for (int32 ly = 0; ly < ps; ++ly) {
                        const int32 y = (py * ps) + ly;
                        if (y >= size.y) {
                            break;
                        }

                        const uint32 bits = whole ?
                            0xFFU :
                            uint32{masks[static_cast<std::size_t>(voxel_page_row_index(ly, lz))]};
                        const auto row    = static_cast<std::size_t>(y + (size.y * z)) * row_words;
                        out[row + word] |= bits << from;
                    }
                }
            }
        }
    }

    for (std::size_t row = 0; row < needed; row += row_words) {
        out[row + row_words - 1] &= tail_mask;
    }
}

auto voxel_content::build_bit_rows(
    std::span<uint32> out
) const -> void {
    return vw::content::build_bit_rows(model_view{*this, 0}, out);
}

auto build_x_rows(
    model_view view, voxel_occupancy& out, int32 px0, int32 px1, int32 pz0, int32 pz1
) -> bool {
    const auto size      = view.size();
    const auto counts    = detail::voxel_page_of(view.size() + vec3i{voxel_page_size - 1});
    constexpr int32 ps   = voxel_page_size;
    constexpr int32 side = voxel_occupancy::side;

    static_assert(sizeof(color_id) == 1);

    if (size.x != side || size.y != side || size.z != side) {
        return false;
    }

    for (int32 py = 0; py < counts.y; ++py) {
        const int32 y0 = py * ps;
        for (int32 pz = pz0; pz < pz1; ++pz) {
            const int32 z0 = pz * ps;
            for (int32 ly = 0; ly < ps; ++ly) {
                for (int32 lz = 0; lz < ps; ++lz) {
                    out.rows[((y0 + ly) * side) + z0 + lz] = 0;
                }
            }
            for (int32 px = px0; px < px1; ++px) {
                const auto colors = view.page_at({px, py, pz}).colors;
                if (colors.is_uniform() && colors.uniform.is_empty()) {
                    continue;
                }
                const int32 x0 = px * ps;
                if (colors.is_uniform()) {
                    const uint64 bits = uint64{0xFF} << x0;
                    for (int32 ly = 0; ly < ps; ++ly) {
                        for (int32 lz = 0; lz < ps; ++lz) {
                            out.rows[((y0 + ly) * side) + z0 + lz] |= bits;
                        }
                    }
                    continue;
                }
                std::array<color_id, voxel_page_volume> scratch;
                const auto masks = dense_occupancy_rows(colors.cells(scratch));
                for (int32 ly = 0; ly < ps; ++ly) {
                    for (int32 lz = 0; lz < ps; ++lz) {
                        out.rows[((y0 + ly) * side) + z0 + lz] |=
                            uint64{masks[static_cast<std::size_t>(voxel_page_row_index(ly, lz))]}
                            << x0;
                    }
                }
            }
        }
    }

    return true;
}

auto voxel_content::build_x_rows(
    voxel_occupancy& out, int32 px0, int32 px1, int32 pz0, int32 pz1
) const -> bool {
    return vw::content::build_x_rows(model_view{*this, 0}, out, px0, px1, pz0, pz1);
}

auto voxel_content::compact_pages() -> uint32 {
    fill_known_ = false;
    materials_.fold(size());
    states_.fold(size());
    uint32 compacted = 0;
    for (std::size_t at = 0; at < pages_.size(); ++at) {
        auto& entry = pages_[at];
        if (entry.mode() == page_mode::coded) {
            const auto& coded = pool_ptr_->get_coded(entry.dense_slot());
            if (coded.count == 1) {
                const auto was = entry;
                entry          = page_entry::make_uniform(coded.values[0]);
                release_page_(was);
                ++compacted;
            }
            continue;
        }
        if (entry.mode() != page_mode::dense) {
            continue;
        }
        const int32 px = static_cast<int32>(at % pages_x_);
        const int32 py = static_cast<int32>((at / pages_x_) % pages_y_);
        const int32 pz = static_cast<int32>(at / (pages_x_ * pages_y_));
        const vec3i extent{
            std::min(page_size, width_ - px * page_size),
            std::min(page_size, height_ - py * page_size),
            std::min(page_size, depth_ - pz * page_size)
        };
        const auto [solid, air, mixed] =
            classify_page(pool_ptr_->get_dense(entry.dense_slot()), extent);
        if (mixed || (!solid.is_empty() && air)) {
            continue;
        }
        const auto was = entry;
        entry          = page_entry::make_uniform(solid);
        release_page_(was);
        ++compacted;
    }
    static_cast<void>(code_pages_(false));
    static_cast<void>(materials_.code_pages(false));
    static_cast<void>(states_.code_pages(false));
    return compacted;
}

auto voxel_content::code_pages_(
    bool only_written
) -> uint32 {
    uint32 coded = 0;
    page_pool::coded_type scratch;
    for (std::size_t at = 0; at < pages_.size(); ++at) {
        auto& entry = pages_[at];
        if (entry.mode() != page_mode::dense) {
            continue;
        }
        if (only_written && !writable_dense_.empty() && writable_dense_[at] == 0) {
            continue;
        }
        if (!page_pool::coded_type::encode(pool_ptr_->get_dense(entry.dense_slot()), scratch)) {
            continue;
        }
        const uint32 slot          = pool_ptr_->alloc_coded();
        pool_ptr_->get_coded(slot) = scratch;
        owned_coded_.push_back(slot);
        const auto was = entry;
        entry          = page_entry::make_coded(slot);
        release_page_(was);
        ++coded;
    }
    return coded;
}

auto voxel_content::adopt_coded_page_(
    int32 px, int32 py, int32 pz, const page_pool::coded_type& cells
) -> void {
    fill_known_                = false;
    auto& entry                = pages_[page_index(px, py, pz)];
    const auto was             = entry;
    const uint32 slot          = pool_ptr_->alloc_coded();
    pool_ptr_->get_coded(slot) = cells;
    owned_coded_.push_back(slot);
    entry = page_entry::make_coded(slot);
    release_page_(was);
    if (!writable_dense_.empty()) {
        writable_dense_[static_cast<std::size_t>(page_index(px, py, pz))] = 1;
    }
}

auto scan_fill(
    model_view view
) -> model_fill {
    if (const auto* content = detail::model_view_access::published(view))
        return content->scan_fill();
    const auto counts = detail::voxel_page_of(view.size() + vec3i{voxel_page_size - 1});
    auto fill         = model_fill::mixed;
    for (int32 z = 0; z < counts.z; ++z) {
        for (int32 y = 0; y < counts.y; ++y) {
            for (int32 x = 0; x < counts.x; ++x) {
                const auto channel = view.page_at({x, y, z}).colors;
                if (!channel.is_uniform())
                    return model_fill::mixed;
                const auto item = channel.uniform.is_empty() ? model_fill::air : model_fill::solid;
                if (fill != model_fill::mixed && item != fill)
                    return model_fill::mixed;
                fill = item;
            }
        }
    }
    return fill;
}

auto voxel_content::scan_fill() const -> model_fill {
    if (fill_known_) {
        return fill_;
    }

    bool any_empty = false;
    bool any_solid = false;
    fill_          = model_fill::mixed;
    fill_known_    = true;

    for (const auto& entry : pages_) {
        switch (entry.mode()) {
            case page_mode::empty:
                any_empty = true;
                break;
            case page_mode::uniform:
                any_solid = true;
                break;
            default:
                return fill_;
        }

        if (any_empty && any_solid) {
            return fill_;
        }
    }

    fill_ = any_solid ? model_fill::solid : model_fill::air;
    return fill_;
}

auto extract_face(
    model_view view, spatial::cube::face face, face_occupancy& out
) -> bool {
    const auto size       = view.size();
    constexpr int32 side  = face_occupancy::side;
    constexpr int32 ps    = voxel_page_size;
    constexpr int32 pages = side / ps;

    if (size.x != side || size.y != side || size.z != side) {
        return false;
    }

    out.clear();

    const int32 layer = spatial::cube::boundary_coordinate(face, side);
    const int32 pl    = layer / ps;
    const int32 ll    = layer % ps;

    for (int32 pb = 0; pb < pages; ++pb) {
        for (int32 pa = 0; pa < pages; ++pa) {
            const auto page   = spatial::cube::lift_off_face_plane(face, vec2i{pa, pb}, pl);
            const auto colors = view.page_at(page).colors;

            if (colors.is_uniform() && colors.uniform.is_empty()) {
                continue;
            }

            if (colors.is_uniform()) {
                const uint64 bits = uint64{0xFF} << (pa * ps);
                for (int32 b = 0; b < ps; ++b) {
                    out.rows[(pb * ps) + b] |= bits;
                }
                continue;
            }

            for (int32 b = 0; b < ps; ++b) {
                uint64 bits = 0;
                for (int32 a = 0; a < ps; ++a) {
                    const auto cell = spatial::cube::lift_off_face_plane(face, vec2i{a, b}, ll);
                    if (!colors
                             .at(static_cast<std::size_t>(
                                 voxel_page_local_index(cell.x, cell.y, cell.z)
                             ))
                             .is_empty()) {
                        bits |= uint64{1} << a;
                    }
                }
                out.rows[(pb * ps) + b] |= bits << (pa * ps);
            }
        }
    }

    return true;
}

auto voxel_content::extract_face(
    spatial::cube::face face, face_occupancy& out
) const -> bool {
    return vw::content::extract_face(model_view{*this, 0}, face, out);
}

auto collect_emitters(
    model_view view, const material_levels& emission_of_material, std::vector<emitting_voxel>& out
) -> void {
    const auto size    = view.size();
    const auto counts  = detail::voxel_page_of(view.size() + vec3i{voxel_page_size - 1});
    constexpr int32 ps = voxel_page_size;

    if (!detail::model_view_access::has_materials(view)) {
        return;
    }

    for (int32 pz = 0; pz < counts.z; ++pz) {
        for (int32 py = 0; py < counts.y; ++py) {
            for (int32 px = 0; px < counts.x; ++px) {
                const auto page      = view.page_at({px, py, pz});
                const auto materials = page.materials;
                if (materials.is_uniform() && emission_of_material[materials.uniform.value] == 0) {
                    continue;
                }

                for (int32 lz = 0; lz < std::min(ps, size.z - pz * ps); ++lz) {
                    for (int32 ly = 0; ly < std::min(ps, size.y - py * ps); ++ly) {
                        for (int32 lx = 0; lx < std::min(ps, size.x - px * ps); ++lx) {
                            const auto cell =
                                static_cast<std::size_t>(voxel_page_local_index(lx, ly, lz));
                            const material_id held = materials.at(cell);
                            const uint8 level      = emission_of_material[held.value];
                            if (level == 0) {
                                continue;
                            }

                            out.push_back({
                                .x     = static_cast<uint8>((px * ps) + lx),
                                .y     = static_cast<uint8>((py * ps) + ly),
                                .z     = static_cast<uint8>((pz * ps) + lz),
                                .level = level,
                                .color = page.colors.at(cell),
                            });
                        }
                    }
                }
            }
        }
    }
}

auto voxel_content::collect_emitters(
    const material_levels& emission_of_material, std::vector<emitting_voxel>& out
) const -> void {
    return vw::content::collect_emitters(model_view{*this, 0}, emission_of_material, out);
}

auto build_rows_of(
    model_view view,
    voxel_occupancy& out,
    const material_set& wanted,
    const material_set& extra,
    std::shared_ptr<voxel_occupancy>* extra_out
) -> bool {
    const auto size      = view.size();
    const auto counts    = detail::voxel_page_of(view.size() + vec3i{voxel_page_size - 1});
    constexpr int32 ps   = voxel_page_size;
    constexpr int32 side = voxel_occupancy::side;

    if (extra_out) {
        extra_out->reset();
    }
    out.clear();
    if (size.x != side || size.y != side || size.z != side ||
        !detail::model_view_access::has_materials(view)) {
        return false;
    }

    const auto extra_rows = [&]() -> voxel_occupancy& {
        if (!*extra_out) {
            *extra_out = std::make_shared<voxel_occupancy>();
        }
        return **extra_out;
    };
    bool any = false;
    for (int32 pz = 0; pz < counts.z; ++pz) {
        for (int32 py = 0; py < counts.y; ++py) {
            for (int32 px = 0; px < counts.x; ++px) {
                const auto page      = view.page_at({px, py, pz});
                const auto materials = page.materials;
                const int32 x0       = px * ps;
                const int32 y0       = py * ps;
                const int32 z0       = pz * ps;

                if (materials.is_uniform()) {
                    const auto fill = [&](voxel_occupancy& target) {
                        for (int32 ly = 0; ly < ps; ++ly) {
                            for (int32 l = 0; l < ps; ++l) {
                                target.set_row(y0 + ly, z0 + l, uint64{0xFF} << x0);
                                target.set_zrow(y0 + ly, x0 + l, uint64{0xFF} << z0);
                            }
                        }
                    };
                    if (wanted.test(materials.uniform.value)) {
                        any = true;
                        fill(out);
                    }
                    if (extra_out && extra.test(materials.uniform.value)) {
                        fill(extra_rows());
                    }
                    continue;
                }

                std::array<material_id, voxel_page_volume> scratch;
                const auto cells = materials.cells(scratch);
                for (int32 ly = 0; ly < ps; ++ly) {
                    uint64 rows       = 0;
                    uint64 other_rows = 0;
                    for (int32 lz = 0; lz < ps; ++lz) {
                        uint64 bits       = 0;
                        uint64 other_bits = 0;
                        for (int32 lx = 0; lx < ps; ++lx) {
                            const material_id held =
                                cells[static_cast<std::size_t>(voxel_page_local_index(lx, ly, lz))];
                            if (wanted.test(held.value)) {
                                bits |= uint64{1} << lx;
                            }
                            if (extra_out && extra.test(held.value)) {
                                other_bits |= uint64{1} << lx;
                            }
                        }
                        if (bits != 0) {
                            any = true;
                            out.set_row(y0 + ly, z0 + lz, bits << x0);
                            rows |= bits << (lz * 8);
                        }
                        if (other_bits != 0) {
                            extra_rows().set_row(y0 + ly, z0 + lz, other_bits << x0);
                            other_rows |= other_bits << (lz * 8);
                        }
                    }
                    if (rows != 0) {
                        spread_columns(out, y0 + ly, x0, z0, rows);
                    }
                    if (other_rows != 0) {
                        spread_columns(extra_rows(), y0 + ly, x0, z0, other_rows);
                    }
                }
            }
        }
    }
    return any;
}

auto voxel_content::build_rows_of(
    voxel_occupancy& out, const material_set& wanted
) const -> bool {
    return vw::content::build_rows_of(model_view{*this, 0}, out, wanted);
}

auto extract_face(
    model_view view,
    spatial::cube::face face,
    face_occupancy& out,
    const material_set& wanted,
    face_occupancy& wanted_out,
    const material_set& extra,
    face_occupancy* extra_out
) -> bool {
    constexpr int32 side  = face_occupancy::side;
    constexpr int32 ps    = voxel_page_size;
    constexpr int32 pages = side / ps;

    wanted_out.clear();
    if (extra_out) {
        extra_out->clear();
    }
    const auto fill = extra_out && view.size() == vec3i{side} ? scan_fill(view) : model_fill::mixed;
    if (fill == model_fill::air) {
        out.clear();
        return true;
    }
    if (fill == model_fill::solid) {
        out.rows.fill(~uint64{0});
    } else if (!extract_face(view, face, out)) {
        return false;
    }
    if (!detail::model_view_access::has_materials(view)) {
        return true;
    }

    const int32 layer = spatial::cube::boundary_coordinate(face, side);
    const int32 pl    = layer / ps;
    const int32 ll    = layer % ps;

    for (int32 pb = 0; pb < pages; ++pb) {
        for (int32 pa = 0; pa < pages; ++pa) {
            const auto page      = spatial::cube::lift_off_face_plane(face, vec2i{pa, pb}, pl);
            const auto materials = view.page_at(page).materials;

            if (materials.is_uniform()) {
                if (wanted.test(materials.uniform.value)) {
                    for (int32 b = 0; b < ps; ++b) {
                        wanted_out.rows[(pb * ps) + b] |= uint64{0xFF} << (pa * ps);
                    }
                }
                if (extra_out && extra.test(materials.uniform.value)) {
                    for (int32 b = 0; b < ps; ++b) {
                        extra_out->rows[(pb * ps) + b] |= uint64{0xFF} << (pa * ps);
                    }
                }
                continue;
            }

            std::array<material_id, voxel_page_volume> scratch;
            const auto cells = materials.cells(scratch);
            for (int32 b = 0; b < ps; ++b) {
                uint64 held_bits  = 0;
                uint64 extra_bits = 0;
                for (int32 a = 0; a < ps; ++a) {
                    const auto cell = spatial::cube::lift_off_face_plane(face, vec2i{a, b}, ll);
                    const material_id held = cells[static_cast<std::size_t>(
                        voxel_page_local_index(cell.x, cell.y, cell.z)
                    )];
                    if (wanted.test(held.value)) {
                        held_bits |= uint64{1} << a;
                    }
                    if (extra_out && extra.test(held.value)) {
                        extra_bits |= uint64{1} << a;
                    }
                }
                wanted_out.rows[(pb * ps) + b] |= held_bits << (pa * ps);
                if (extra_bits) {
                    extra_out->rows[(pb * ps) + b] |= extra_bits << (pa * ps);
                }
            }
        }
    }

    return true;
}

auto voxel_content::extract_face(
    spatial::cube::face face,
    face_occupancy& out,
    const material_set& wanted,
    face_occupancy& wanted_out
) const -> bool {
    return vw::content::extract_face(model_view{*this, 0}, face, out, wanted, wanted_out);
}

auto voxel_content::invalidate() -> void {
    fill_known_ = false;
}

auto voxel_content::fill(
    voxel value
) -> void {
    const color_id v = value.color;

    release_all_pages_();
    materials_.fill(v.is_empty() ? material_id{} : value.material);
    states_.fill(voxel_state{});

    if (v.is_empty()) {
        std::ranges::fill(pages_, page_entry::make_empty());
        fill_ = model_fill::air;
    } else {
        std::ranges::fill(pages_, page_entry::make_uniform(v));
        fill_ = model_fill::solid;
    }
    fill_known_ = true;
}

auto voxel_content::fill_page_raw_(
    int32 px, int32 py, int32 pz, voxel value
) -> void {
    const color_id v = value.color;

    fill_known_ = false;
    auto& entry = pages_[page_index(px, py, pz)];

    materials_.fill_page(
        static_cast<std::size_t>(page_index(px, py, pz)),
        v.is_empty() ? material_id{} : value.material
    );
    states_.fill_page(static_cast<std::size_t>(page_index(px, py, pz)), voxel_state{});

    release_page_(entry);

    entry = v.is_empty() ? page_entry::make_empty() : page_entry::make_uniform(v);
}

auto voxel_content::clone_pages_from(
    const voxel_content& source
) -> void {
    if (this == &source) {
        return;
    }
    if (size() != source.size()) {
        throw std::invalid_argument("voxel content copy requires equal extents");
    }
    fill_known_ = false;
    release_all_pages_();
    copied_color_pages_ = 0;
    pages_              = source.pages_;
    materials_          = source.materials_;
    states_             = source.states_;
    owned_dense_.reserve(source.owned_dense_.size());
    owned_coded_.reserve(source.owned_coded_.size());
    for (auto& entry : pages_) {
        if (entry.mode() == page_mode::coded) {
            const uint32 slot          = pool_ptr_->alloc_coded();
            pool_ptr_->get_coded(slot) = source.pool_ptr_->get_coded(entry.dense_slot());
            owned_coded_.push_back(slot);
            entry = page_entry::make_coded(slot);
            continue;
        }
        if (entry.mode() != page_mode::dense) {
            continue;
        }
        const uint32 slot = pool_ptr_->alloc_dense();
        owned_dense_.push_back(slot);
        pool_ptr_->get_dense(slot) = source.pool_ptr_->get_dense(entry.dense_slot());
        entry                      = page_entry::make_dense(slot);
    }
}

auto voxel_content::ensure_writable_(
    int32 page
) -> void {
    if (writable_dense_.empty() || writable_dense_[static_cast<std::size_t>(page)] != 0) {
        return;
    }
    auto& entry                = pages_[static_cast<std::size_t>(page)];
    const uint32 old           = entry.dense_slot();
    const uint32 slot          = pool_ptr_->alloc_dense();
    pool_ptr_->get_dense(slot) = pool_ptr_->get_dense(old);
    for (auto& owned : owned_dense_) {
        if (owned == old) {
            owned = slot;
            break;
        }
    }
    pool_ptr_->free_dense(old);
    entry                                           = page_entry::make_dense(slot);
    writable_dense_[static_cast<std::size_t>(page)] = 1;
    ++copied_color_pages_;
}

auto voxel_content::release_page_(
    page_entry entry
) -> void {
    if (entry.mode() == page_mode::dense) {
        pool_ptr_->free_dense(entry.dense_slot());
        drop_owned(owned_dense_, entry.dense_slot());
    } else if (entry.mode() == page_mode::coded) {
        pool_ptr_->free_coded(entry.dense_slot());
        drop_owned(owned_coded_, entry.dense_slot());
    }
}

auto voxel_content::release_all_pages_() -> void {
    if (pool_ptr_ != nullptr && !owned_dense_.empty()) {
        pool_ptr_->free_dense_batch(owned_dense_);
        owned_dense_.clear();
    }
    if (pool_ptr_ != nullptr && !owned_coded_.empty()) {
        pool_ptr_->free_coded_batch(owned_coded_);
        owned_coded_.clear();
    }
    writable_dense_.clear();
}

auto voxel_content::promote_to_dense(
    int32 px, int32 py, int32 pz
) -> page_type& {
    auto& entry       = pages_[page_index(px, py, pz)];
    const auto was    = entry;
    const uint32 slot = pool_ptr_->alloc_dense();
    owned_dense_.push_back(slot);
    auto& page = pool_ptr_->get_dense(slot);
    if (was.mode() == page_mode::coded) {
        pool_ptr_->get_coded(was.dense_slot()).expand(page);
        if (!writable_dense_.empty() &&
            writable_dense_[static_cast<std::size_t>(page_index(px, py, pz))] == 0) {
            ++copied_color_pages_;
        }
    } else {
        page.fill(was.mode() == page_mode::uniform ? was.fill_color() : color_id{});
    }
    if (was.mode() == page_mode::uniform) {
        const vec3i extent{
            std::min(page_size, width_ - px * page_size),
            std::min(page_size, height_ - py * page_size),
            std::min(page_size, depth_ - pz * page_size)
        };
        if (extent != vec3i{page_size, page_size, page_size}) {
            for (int32 z = 0; z < page_size; ++z) {
                for (int32 y = 0; y < page_size; ++y) {
                    const auto row   = static_cast<std::size_t>(voxel_page_local_index(0, y, z));
                    const int32 from = y < extent.y && z < extent.z ? extent.x : 0;
                    std::fill(
                        page.begin() + row + from, page.begin() + row + page_size, color_id{}
                    );
                }
            }
        }
    }
    release_page_(was);
    entry = page_entry::make_dense(slot);
    if (!writable_dense_.empty()) {
        writable_dense_[static_cast<std::size_t>(page_index(px, py, pz))] = 1;
    }
    return page;
}

auto voxel_content::memory() const -> voxel_content_memory {
    return {
        (static_cast<uint64>(owned_dense_.size()) * sizeof(page_type)) +
            (static_cast<uint64>(owned_coded_.size()) * sizeof(page_pool::coded_type)),
        static_cast<uint64>(pages_.size()) * sizeof(page_entry),
        static_cast<uint64>(pages_.capacity()) * sizeof(page_entry),
        (static_cast<uint64>(owned_dense_.capacity() + owned_coded_.capacity()) * sizeof(uint32)) +
            writable_dense_.capacity(),
        materials_.dense_active_bytes(),
        materials_.memory_bytes(),
        states_.dense_active_bytes(),
        states_.memory_bytes(),
        materials_.backing_identity(),
        materials_.backing_capacity_bytes(),
        states_.backing_identity(),
        states_.backing_capacity_bytes(),
    };
}

}  // namespace vw::content
