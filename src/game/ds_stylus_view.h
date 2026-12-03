// Stylus's wheel as data (ds_stylus.cpp stylus_view), for the second window's RML (ds_view.cpp panel_stylus): 1.0.9, where the
// game's own window is the top screen (a Retroid Pocket Duo) and the wheel goes on the bottom one, the second window.
// Positions in the stylus's units: 1080 high, the window's width across.
#pragma once

#include <array>
#include <string>
#include <vector>

namespace blitz {
    struct StylusTileView { bool on, hot; float x, y, w, h, size; std::string word, small, icon; };  // icon: a drawn mark's image, else empty
    struct StylusView {
        std::string heading;
        std::vector<StylusTileView> tiles;
        bool fan = false;
        float cx = 0, cy = 0, r = 0;  // the half wheel's hub and radius
        int lit = -1;                 // the wedge pressed, -1 none
        std::array<std::string, 3> glyphs;
    };
    bool stylus_view(StylusView& v);  // false when the wheel isn't on the second window
}
