export module vw.game:moves.table;

// см. docs/ENGINE.md#таблица-приёмов
export namespace vw::game {

struct move_table final {
    bool chains         = true;
    bool charges        = true;
    bool whirls         = true;
    bool pommels        = true;
    bool shield_charges = true;
    bool telegraphs     = false;

    [[nodiscard]] auto operator==(const move_table&) const -> bool = default;
};

inline constexpr move_table skeleton_moves{
    .chains         = false,
    .charges        = false,
    .whirls         = false,
    .pommels        = false,
    .shield_charges = false,
    .telegraphs     = true,
};

}  // namespace vw::game
