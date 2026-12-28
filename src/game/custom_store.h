// Custom Rosters' files (custom_store.cpp), in <app folder>/rosters/custom: roster.json (what the game plays when
// Settings → Teams → Lineups says Custom), draft.json (what the Roster Room is editing, until Lock In), pictures/<key>.jpg.
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "custom_roster.h"

namespace blitz {
    bool lineups_custom();        // rosters_live.cpp: Settings → Teams → Lineups says Custom
    bool lineups_full();          // rosters_live.cpp: it says All Starters
    void lineups_choose(int choice);  // rosters_live.cpp: 0 Current, 1 All Starters, 2 Custom, at the next UI tick (any thread)
}

namespace blitz::custom {
    // What the game plays. The pointer stays good; a Lock In makes a new one.
    std::shared_ptr<const Roster> saved();
    // A custom player by id ("cu-BUF-3"), while Custom is the Lineups choice.
    std::optional<Player> playing(const std::string& id);
    // The lineup with your players in it, while Custom is the choice; else the lineup as it is.
    std::shared_ptr<const Lineup> over(const std::shared_ptr<const Lineup>& lineup);

    // The Roster Room's draft: starts as what's saved, or where an unfinished one was left.
    Roster draft();
    bool draft_unsaved();   // it differs from what's saved
    int draft_revision();  // goes up with each change, so the page sees what an AI sent

    struct Result {
        Parsed parsed;
        std::vector<Change> changes;
        bool saved = false;
    };
    // A document, checked against the draft, and into it when `save` and nothing's wrong.
    // weekly: this week's lineup, so a player sent back unchanged isn't made a custom one (keep_weekly).
    Result submit(const std::string& text, const Lineup* weekly, bool replace, bool save);
    // A picture's file for a slot that has a custom player: "" done, else what's wrong.
    std::string set_picture(const std::string& team, int slot, const std::string& file);
    // Lock In: the draft is what the game plays now. The slots that changed; none if it couldn't be written.
    std::optional<std::vector<Change>> lock_in();
    void discard_draft();

    std::string picture(const std::string& key);                 // the stored JPEG, or ""
    std::string picture_url(const std::string& key);             // as a data: URL, for a file to share
}
