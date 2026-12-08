// Co-op Season: two players on the same team in a classic Season, as a Season setting.
//
// In the retail game a season game is locked to the first controller, but only by the
// values the pre-game setup leaves behind: the in-game code is the same as Arcade's.
// The function at 0x8001D040 (the syms name it guPositionF) is part of that setup; when
// it runs for a season game (the mode word it
// read from 0x8028B998 is 2) and the game's own gate byte (0x8005DEFD) is set, the words
// at 0x80283BE8 and 0x802EA418 are what keep the second controller out. Setting them to
// 1 and 3 as the setup returns (the hook in blitz2000.toml, at the function's return
// instruction) lets controller 2 join the player's team for the game.
//
// Found and proven on a patched cart export (Dec 2026); this is the same
// change as a host feature, behind the Co-op Season setting. It applies to season
// games in the app; exported carts are unchanged.

#include <cstdint>
#include <variant>

#include "recomp.h"
#if BLITZ_MODERN
#include "recompui/config.h"
#endif

namespace blitz {
    bool season_coop_enabled() {
#if BLITZ_MODERN
        try {
            return std::get<bool>(recompui::config::get_config("season").get_option_value("season_coop"));
        }
        catch (...) {
            return false;
        }
#else
        return false;
#endif
    }

#if BLITZ_MODERN
    void add_season_coop_option(recomp::config::Config& config) {
        config.add_bool_option("season_coop", "Co-op Season",
                               "Two players on the same team in Season mode: with this on, a second controller "
                               "can join the player's team in season games, like Arcade. Off is the game as it "
                               "shipped: one player per season game.",
                               false);
    }
#endif
}

extern "C" void blitz_season_coop_apply(uint8_t* rdram, recomp_context* ctx) {
    if (!blitz::season_coop_enabled()) return;
    if ((uint32_t)ctx->r8 != 2) return;              // t0: the mode this setup ran for (2 = a season game)
    if (MEM_B(0, (int32_t)0x8005DEFD) == 0) return;  // the game's own gate byte
    MEM_W(0, (int32_t)0x80283BE8) = 1;
    MEM_W(0, (int32_t)0x802EA418) = 3;
}
