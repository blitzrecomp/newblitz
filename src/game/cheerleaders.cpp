// Cheerleaders (Settings → Rules → Game Flow, On by default; a player's request on Discord, 2026-12-04: "I want to play
// with my young kids and wife").
//
// Where the game shows them (the file system's own images, 512x256 RGBA5551, full screen):
//   - cheerpg1-4.wms: the STRATEGY TIPS page after the 1st and 3rd quarters (phase 3; halftime has its stats), one of the four, the
//     tip's text drawn over its left half;
//   - payoff_arcade.wms, payoff_seasonlow.wms, payoff_tourn.wms: three of the four "you won it all" pictures (by their
//     names Arcade, Season and Tournament). payoff_season.wms, the statue and trophy, has none;
//   - vs_pa.wms (58x42): one of the versus screen's code icons, a cheerleader with pom-poms (the boxes under the helmets,
//     which anyone tapping Turbo / Jump / Pass there cycles through).
// Nothing else in the file system has them (2026-12-04: all 1962 files' images looked at, small ones too; the stadium
// crowds are a speckle texture; hed_*/mug* are the hidden Midway staff players). The speech has none either (all 569
// announcer, taunt and menu clips transcribed the same day).
//
// Off: the running game's file table (RDRAM, art_dropin.cpp) points those entries elsewhere. No game code changes and
// the ROM image's own table stays as it is, so the switch takes effect at the next screen that loads one, with no
// restart, and save states, Export ROM and the files check see the same file list either way:
//   - the four tips pages -> one plain stage curtain, made at startup from cheerpg2.wms's own left side (no cheerleader
//     there), mirrored across the page; a ROM whose cheerpg2 isn't the original game's gets a plain dark purple
//     gradient instead (its left side might not be clear). Kept in the ROM image past the file table (fs_register_blob);
//   - the three payoff pictures -> payoff_season.wms's data;
//   - the code icon -> a football drawn here (ours, same size and origin; no other icon is a football).
// Every dispatcher pass (replay.cpp blitz_replay_gate) puts the entries where the setting says (fs_restore_entry: a few
// words compared), which also puts them back after a save state's load (fs_sync_ram_toc) or a soft restart.
#include <array>
#include <cmath>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "recomp.h"
#include "librecomp/game.hpp"
#include "recompui/config.h"
#include "blitz_soft_reset.h"
#if BLITZ_MODERN
#define XXH_INLINE_ALL
#include "xxHash/xxhash.h"
#endif

namespace blitz {
    int fs_register_blob(std::vector<uint8_t> data);                     // art_dropin.cpp
    bool fs_blob(int k, uint32_t& offset, uint32_t& size);
    void fs_override_entry(int32_t index, std::vector<uint8_t> fields);
    bool fs_restore_entry(uint8_t* rdram, int32_t index);
    int32_t fs_rom_index(const std::string& name);
#if BLITZ_MODERN
    std::optional<std::vector<uint8_t>> rom_file(const std::string& name);
#endif
}

namespace {
    constexpr size_t fs_base = 0x150C40;
    constexpr const char* tips_pages[] = {"cheerpg1.wms", "cheerpg2.wms", "cheerpg3.wms", "cheerpg4.wms"};
    constexpr const char* payoffs[] = {"payoff_arcade.wms", "payoff_seasonlow.wms", "payoff_tourn.wms"};
    constexpr const char* payoff_plain = "payoff_season.wms";
    constexpr const char* code_icon = "vs_pa.wms";
    constexpr int icon_w = 58, icon_h = 42;
    constexpr int page_w = 512, page_h = 256;
    constexpr uint64_t cheerpg2_original = 0x0adfbca7a63b1f9aULL;  // XXH3-64 of the original game's cheerpg2.wms, unpacked
    constexpr int curtain_cut = 168;  // cheerpg2's darkest fold, left of the cheerleader: columns 0-167 are mirrored

    std::atomic<int> wanted{-1};  // 1 shown, 0 not; -1 not read yet
    int blob = -1;                // the curtain (fs_register_blob)
    int icon_blob = -1;           // the football
    struct Target {
        int32_t index;
        std::vector<uint8_t> fields;  // the entry's words after the name when Off
    };
    std::vector<Target> targets;
    bool resolved = false, overridden = false;

    [[maybe_unused]] const bool soft_reset = blitz::on_soft_reset("cheerleaders", [] {
        blob = icon_blob = -1;
        targets.clear();
        resolved = overridden = false;
    });

    uint16_t px5551(int r, int g, int b) { return (uint16_t)((r >> 3) << 11 | (g >> 3) << 6 | (b >> 3) << 1 | 1); }

    // A 512x256 type-8 .wms (32-byte header as the game's own, then big-endian RGBA5551).
    std::vector<uint8_t> new_page(const uint8_t* header) {
        std::vector<uint8_t> d(32 + (size_t)page_w * page_h * 2, 0);
        if (header) memcpy(d.data(), header, 32);
        else {
            const uint8_t h[24] = {'w', 'n', 2, 4, 0, 0, 0, 8, 0, 0, 2, 0, 0, 0, 1, 0};  // type 8, 512 x 256, origin 0 0
            memcpy(d.data(), h, sizeof h);
        }
        return d;
    }

    // The tips page with no one on it.
    std::vector<uint8_t> curtain() {
#if BLITZ_MODERN
        if (auto src = blitz::rom_file("cheerpg2.wms"); src && src->size() == 32 + (size_t)page_w * page_h * 2 &&
                                                         XXH3_64bits(src->data(), src->size()) == cheerpg2_original) {
            std::vector<uint8_t> d = new_page(src->data());
            const int period = 2 * curtain_cut;
            for (int x = 0; x < page_w; x++) {
                int m = x % period, sx = m < curtain_cut ? m : period - 1 - m;
                for (int y = 0; y < page_h; y++) {
                    size_t to = 32 + ((size_t)y * page_w + x) * 2, from = 32 + ((size_t)y * page_w + sx) * 2;
                    d[to] = (*src)[from];
                    d[to + 1] = (*src)[from + 1];
                }
            }
            fprintf(stderr, "[cheer] the tips page's curtain from cheerpg2.wms\n");
            return d;
        }
#endif
        // Not the original game's page (a community ROM's, or art/files'): black at the top to the page's purple below.
        std::vector<uint8_t> d = new_page(nullptr);
        for (int y = 0; y < page_h; y++) {
            float t = y < 40 ? 0.0f : (float)(y - 40) / (page_h - 40);
            uint16_t v = px5551((int)(150 * t), (int)(10 * t), (int)(110 * t));
            for (int x = 0; x < page_w; x++) {
                size_t o = 32 + ((size_t)y * page_w + x) * 2;
                d[o] = (uint8_t)(v >> 8);
                d[o + 1] = (uint8_t)v;
            }
        }
        fprintf(stderr, "[cheer] the tips page's curtain: a plain gradient (cheerpg2.wms isn't the original game's)\n");
        return d;
    }

    // The code icon with no one on it: a football, tilted, with laces and tip stripes. Type 8 with vs_pa's origin.
    std::vector<uint8_t> football() {
        int ox = 31, oy = 31;
#if BLITZ_MODERN
        if (auto src = blitz::rom_file(code_icon); src && src->size() >= 32) {
            ox = (int32_t)((*src)[16] << 24 | (*src)[17] << 16 | (*src)[18] << 8 | (*src)[19]);
            oy = (int32_t)((*src)[20] << 24 | (*src)[21] << 16 | (*src)[22] << 8 | (*src)[23]);
        }
#endif
        std::vector<uint8_t> d(32 + (size_t)icon_w * icon_h * 2, 0);
        const uint8_t h[16] = {'w', 'n', 2, 4, 0, 0, 0, 8, 0, 0, 0, icon_w, 0, 0, 0, icon_h};
        memcpy(d.data(), h, sizeof h);
        for (int i = 0; i < 4; i++) {
            d[16 + i] = (uint8_t)((uint32_t)ox >> (24 - 8 * i));
            d[20 + i] = (uint8_t)((uint32_t)oy >> (24 - 8 * i));
        }
        const float cx = 28.5f, cy = 21.0f, ca = 0.9396926f, sa = -0.3420201f, L = 25.0f, R = 13.0f;  // -20 degrees
        for (int y = 0; y < icon_h; y++) {
            for (int x = 0; x < icon_w; x++) {
                float dx = x + 0.5f - cx, dy = y + 0.5f - cy, u = dx * ca + dy * sa, v = -dx * sa + dy * ca, au = fabsf(u);
                uint16_t c = 0;  // clear
                if (au < L) {
                    float half = R * powf(1.0f - (u / L) * (u / L), 0.85f), t = v / half, k = t + 0.35f;
                    float shade = 0.55f + 0.45f * (fabsf(k) < 1.0f ? 1.0f - k * k : 0.0f);
                    if (fabsf(v) > half + 1.6f) c = 0;
                    else if (fabsf(v) > half) c = px5551(8, 8, 8);
                    else if (au > L - 6.5f && au < L - 4.5f && fabsf(t) < 0.9f) c = px5551(235, 235, 230);
                    else if (au < 8.5f && fabsf(v + 0.5f) < 0.9f) c = px5551(245, 245, 240);
                    else if (au < 8.0f && fabsf(v + 0.5f) < 3.2f && fmodf(u + 9.0f, 3.0f) < 1.1f) c = px5551(245, 245, 240);
                    else c = px5551((int)(150 * shade + 20), (int)(72 * shade + 10), (int)(28 * shade + 5));
                }
                size_t o = 32 + ((size_t)y * icon_w + x) * 2;
                d[o] = (uint8_t)(c >> 8);
                d[o + 1] = (uint8_t)c;
            }
        }
        return d;
    }

    // The ROM image's TOC: entry size, name size, and the entry `index`'s words after the name.
    std::vector<uint8_t> rom_fields(int32_t index, size_t& es, size_t& ns) {
        auto rom = recomp::get_rom();
        auto be = [&](size_t o) { return (uint32_t)rom[o] << 24 | (uint32_t)rom[o + 1] << 16 | (uint32_t)rom[o + 2] << 8 | rom[o + 3]; };
        if (index < 0 || rom.size() < fs_base + 16) return {};
        const bool zs = (be(fs_base) >> 16) == 0x7A73;
        es = zs ? 32 : 40;
        ns = zs ? 0x14 : 0x18;
        size_t at = fs_base + be(fs_base + 8) + (size_t)index * es;
        if (at + es > rom.size()) return {};
        return std::vector<uint8_t>(rom.begin() + at + ns, rom.begin() + at + es);
    }

    // After fs_commit_files: each file and where its entry points when Off.
    void resolve() {
        resolved = true;
        size_t es = 0, ns = 0;
        auto put = [](std::vector<uint8_t>& f, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) f[o + i] = (uint8_t)(v >> (24 - 8 * i)); };
        // A blob's entry words: 'fs': size, offset, method 5 (stored), size; 'zs': size, offset, packed size 0 (stored).
        auto blob_fields = [&](int k, std::vector<uint8_t>& f) {
            uint32_t off = 0, size = 0;
            if (!blitz::fs_blob(k, off, size) || rom_fields(0, es, ns).empty()) return false;
            f.assign(es - ns, 0);
            put(f, 0, size);
            put(f, 4, off);
            if (es == 40) { put(f, 8, 5); put(f, 12, size); }
            return true;
        };
        std::vector<uint8_t> f;
        if (blob_fields(blob, f)) {
            for (const char* name : tips_pages) {
                if (int32_t i = blitz::fs_rom_index(name); i >= 0) targets.push_back({i, f});
            }
        }
        if (blob_fields(icon_blob, f)) {
            if (int32_t i = blitz::fs_rom_index(code_icon); i >= 0) targets.push_back({i, f});
        }
        std::vector<uint8_t> plain = rom_fields(blitz::fs_rom_index(payoff_plain), es, ns);
        if (!plain.empty()) {
            for (const char* name : payoffs) {
                if (int32_t i = blitz::fs_rom_index(name); i >= 0) targets.push_back({i, plain});
            }
        }
        fprintf(stderr, "[cheer] %zu of 8 game files can be switched\n", targets.size());
    }

    bool setting() {
        return std::get<bool>(recompui::config::get_general_config().get_option_value("cheerleaders"));
    }
}

namespace blitz {
    // On_init, before fs_commit_files (and after the art drop-in, whose cheerpg2.wms is then the one read).
    void cheerleaders_register() {
        blob = fs_register_blob(curtain());
        icon_blob = fs_register_blob(football());
        targets.clear();
        resolved = overridden = false;
    }

    // Settings: the switch changed (config.cpp).
    void cheerleaders_set(bool on) {
        wanted = on ? 1 : 0;
    }

    // Every dispatcher pass (replay.cpp blitz_replay_gate).
    void cheerleaders_tick(uint8_t* rdram) {
        int w = wanted.load();
        if (w < 0) wanted = w = setting() ? 1 : 0;
        if (!resolved) resolve();
        if (targets.empty()) return;
        const bool off = w == 0;
        if (off != overridden) {
            for (const Target& t : targets) fs_override_entry(t.index, off ? t.fields : std::vector<uint8_t>{});
            overridden = off;
            fprintf(stderr, "[cheer] cheerleaders %s\n", off ? "off" : "on");
        }
        for (const Target& t : targets) fs_restore_entry(rdram, t.index);  // before the game's fs_init: nothing to do
    }
}
