// The companion's play history, kept per game in its own file and linked to save states (companion_log.cpp,
// docs/COMPANION_LOG.md). What BLITZ DS's companion panels read for the game so far: it survives a save state load, a
// Save & Quit pick-up, Redo Play and an app restart.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "companion_store.h"

namespace blitz::companion {
    struct Game {
        std::string id;                  // empty: no game logged yet
        std::string teams[2];
        bool since_pickup = false;       // the history starts at a loaded point, not the kickoff (a state from before this log)
        int seed_quarter = 0, seed_clock = 0, seed_score[2] = {0, 0};  // where it starts, when since_pickup
        // The play in progress, as its top saw it (a load in the middle of one: the game may have flipped the offense by then).
        bool have_snap = false;
        int snap_side = 0, snap_kind = 0, snap_down = 0, snap_spot = 0, snap_marker = 0;
        std::vector<Play> plays;         // in order, markers (quarter ends) included
        uint64_t generation = 0;         // changes with every change
        uint64_t reloads = 0;            // changes when the history was replaced (a load, a pick-up, a new game), not appended to
    };

    Game current();                      // a copy, any thread
    bool snap(Game& out);                // only the play in progress (have_snap, snap_*), no copy of the plays: false if none
    uint64_t generation();               // cheap: has anything changed?
    uint64_t reloads();                  // cheap: was the history replaced?
}
