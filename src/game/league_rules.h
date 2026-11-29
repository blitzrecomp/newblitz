#pragma once
// A league pak's own rules (pack.json "league": {"rules": {...}}, content_pack_tp.cpp), which Settings → Rules →
// Realism takes as its starting values while the pak is the League and League Rules is on (house_rules.cpp). Every
// value is optional: one the pak leaves out stays as the player's own Realism setting. App only: Export ROM leaves
// them out. Research: build/research/CFL_RULES_PLAN.md.
#include <optional>
#include <string>

namespace blitz {
    struct LeagueRules {
        std::string name = "League Rules";   // "CFL Rules": what Settings and the log call them
        std::optional<int> downs;            // 3 or 4
        std::optional<int> first_down;       // 30, 20 or 10 (Realism → First Down's choices)
        std::optional<int> two_point;        // the try's spot: 90 (from the 10), 97 (the 3) or 98 (the 2)
        std::optional<int> touchback;        // a kickoff touchback's spot: 20, 25 or 35
        std::optional<int> single;           // 0 off, 1 the 2026 CFL single, 2 the CFL single to 2025
        std::optional<bool> pat_miss;        // Extra Points Can Miss
        int single_spot = 40;                // where the scored-upon team starts after a single (or a kick out of goal)
        std::optional<int> interception_touchback;  // an interception (or fumble) downed in its own end zone: the spot
        std::string fingerprint;             // the "rules" object as written: a changed one is applied afresh
    };
    // The active league pak's rules, or nullptr (no league pak, or one without "rules"). content_pack_tp.cpp.
    const LeagueRules* league_rules();
}
