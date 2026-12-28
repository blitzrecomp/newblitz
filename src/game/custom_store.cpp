// Custom Rosters' files (custom_store.h; the rules are custom_roster.h's). The Roster Room's thread writes the draft, the
// game and UI threads read what's saved.
#if BLITZ_MODERN
#include "custom_store.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>

#include "blitz_soft_reset.h"
#include "../../lib/rt64/src/contrib/stb/stb_image.h"  // declarations only; RT64 builds the decoder
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../../lib/rt64/src/contrib/stb/stb_image_write.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace blitz {
    std::vector<std::string> team_franchises();  // content_pack_tp.cpp
}

namespace {
    namespace fs = std::filesystem;
    using namespace blitz::custom;

    std::mutex lock;  // never held while calling into rosters_live.cpp or crew.cpp (they call in here holding theirs)
    std::shared_ptr<const Roster> playing_now;  // null: not read yet
    std::optional<Roster> editing;
    int revision = 1;

    fs::path dir() { return blitz::rosters_dir() / "custom"; }
    fs::path picture_file(const std::string& key) { return dir() / "pictures" / (key + ".jpg"); }

    std::string read(const fs::path& p) {
        std::ifstream in{p, std::ios::binary};
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
    // Whole or not at all: a full disk keeps the good file.
    bool write(const fs::path& p, const std::string& body) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        fs::path part = p;
        part += ".part";
        {
            std::ofstream out{part, std::ios::binary};
            out << body;
            out.flush();
            if (!out) {
                out.close();
                fs::remove(part, ec);
                fprintf(stderr, "[custom] couldn't write %s\n", p.string().c_str());
                return false;
            }
        }
        fs::rename(part, p, ec);
        return !ec;
    }

    std::vector<std::string> known_teams() {
        auto teams = blitz::team_franchises();
        teams.erase(std::remove(teams.begin(), teams.end(), std::string{}), teams.end());
        return teams;
    }
    // A saved file's own teams: it was checked when it was written, and the pack may not be loaded yet.
    std::vector<std::string> teams_in(const std::string& text) {
        std::vector<std::string> teams;
        auto doc = json::parse(text, nullptr, false);
        if (doc.is_object() && doc.contains("teams") && doc["teams"].is_object())
            for (auto& [t, v] : doc["teams"].items()) { (void)v; teams.push_back(t); }
        return teams;
    }

    std::optional<Roster> load(const char* name) {
        std::string text = read(dir() / name);
        if (text.empty()) return std::nullopt;
        Parsed p = parse(text, teams_in(text));
        for (const Note& n : p.errors) fprintf(stderr, "[custom] %s: %s %s\n", name, n.where.c_str(), n.text.c_str());
        if (!p.ok()) return std::nullopt;
        return apply({}, p.edits, true);
    }
    const std::shared_ptr<const Roster>& saved_locked() {
        if (!playing_now) playing_now = std::make_shared<const Roster>(load("roster.json").value_or(Roster{}));
        return playing_now;
    }
    Roster& draft_locked() {
        if (!editing) editing = load("draft.json").value_or(*saved_locked());
        return *editing;
    }
    bool write_draft(const Roster& r) {
        if (!write(dir() / "draft.json", pretty(to_json(r, stored_ref, true)))) return false;
        editing = r;
        revision++;
        return true;
    }

    // Pictures neither the saved roster nor the draft uses.
    void prune() {
        std::set<std::string> used;
        for (const Roster* r : {saved_locked().get(), (const Roster*)&draft_locked()})
            for (const auto& [t, slots] : *r) for (const auto& [s, p] : slots) used.insert(p.image);
        std::error_code ec;
        std::vector<fs::path> gone;
        for (const auto& e : fs::directory_iterator(dir() / "pictures", ec))
            if (!used.count(e.path().stem().string())) gone.push_back(e.path());
        for (const fs::path& p : gone) fs::remove(p, ec);
    }

    // Any PNG or JPEG as the card's picture: cropped to its shape (a tall one keeps its upper part, where a face is), sized
    // to picture_w x picture_h, flat on the cards' navy. Returns the stored picture's key, or "" and why.
    std::string store_picture(const std::string& file, std::string& why) {
        int w = 0, h = 0, n = 0;
        const auto* bytes = (const stbi_uc*)file.data();
        const bool png = file.rfind("\x89PNG", 0) == 0, jpeg = file.rfind("\xff\xd8", 0) == 0;
        if ((!png && !jpeg) || file.size() > (16u << 20) || !stbi_info_from_memory(bytes, (int)file.size(), &w, &h, &n)) {
            why = file.size() > (16u << 20) ? "is over 16 MB" : "isn't a PNG or JPEG picture";
            return "";
        }
        if (w < 8 || h < 8 || (int64_t)w * h > 40000000) {
            why = w < 8 || h < 8 ? "is too small" : "is too large (" + std::to_string(w) + " x " + std::to_string(h) + ")";
            return "";
        }
        stbi_uc* src = stbi_load_from_memory(bytes, (int)file.size(), &w, &h, nullptr, 4);
        if (!src) {
            why = "couldn't be read";
            return "";
        }
        if (jpeg && w == picture_w && h == picture_h && file.size() <= (64u << 10)) {  // one of these already (the page's, a friend's file): as it is, so it
            stbi_image_free(src);                                                       // isn't squeezed again each time it's passed on
            const std::string key = hex16(fnv(file));
            if (write(picture_file(key), file)) return key;
            why = "couldn't be saved";
            return "";
        }
        double cw = w, ch = (double)w * picture_h / picture_w;
        if (ch > h) {
            ch = h;
            cw = (double)h * picture_w / picture_h;
        }
        const double x0 = (w - cw) / 2, y0 = (h - ch) / 4;
        const double sx = cw / picture_w, sy = ch / picture_h;
        static constexpr double navy[3] = {24, 40, 78};
        std::vector<uint8_t> out((size_t)(picture_w * picture_h * 3));
        for (int y = 0; y < picture_h; y++) {
            for (int x = 0; x < picture_w; x++) {
                // The average of what lands on this pixel (shrinking), or the blend of its neighbours (growing).
                const double wx = std::max(1.0, sx), wy = std::max(1.0, sy);
                const double cx = x0 + (x + 0.5) * sx, cy = y0 + (y + 0.5) * sy;
                double sum[3] = {0, 0, 0}, total = 0;
                for (int j = (int)std::floor(cy - wy / 2); j < cy + wy / 2; j++) {
                    const double fy = std::min(j + 1.0, cy + wy / 2) - std::max((double)j, cy - wy / 2);
                    if (fy <= 0) continue;
                    for (int i = (int)std::floor(cx - wx / 2); i < cx + wx / 2; i++) {
                        const double fx = std::min(i + 1.0, cx + wx / 2) - std::max((double)i, cx - wx / 2);
                        if (fx <= 0) continue;
                        const stbi_uc* p = src + ((size_t)std::clamp(j, 0, h - 1) * (size_t)w + (size_t)std::clamp(i, 0, w - 1)) * 4;
                        const double a = p[3] / 255.0;
                        for (int k = 0; k < 3; k++) sum[k] += fx * fy * (p[k] * a + navy[k] * (1 - a));
                        total += fx * fy;
                    }
                }
                for (int k = 0; k < 3; k++) out[(size_t)((y * picture_w + x) * 3 + k)] = (uint8_t)std::clamp(std::lround(sum[k] / total), 0l, 255l);
            }
        }
        stbi_image_free(src);
        std::string jpg;
        stbi_write_jpg_to_func([](void* to, void* data, int size) { ((std::string*)to)->append((const char*)data, (size_t)size); }, &jpg,
                               picture_w, picture_h, 3, out.data(), 88);
        const std::string key = hex16(fnv(jpg));
        if (jpg.empty() || !write(picture_file(key), jpg)) {
            why = "couldn't be saved";
            return "";
        }
        return key;
    }

    [[maybe_unused]] const bool soft_reset = blitz::on_soft_reset("custom rosters", [] {
        std::lock_guard g{lock};
        playing_now = nullptr;
        editing.reset();
        revision++;
    });
}

namespace blitz::custom {
    std::shared_ptr<const Roster> saved() {
        std::lock_guard g{lock};
        return saved_locked();
    }

    std::optional<Player> playing(const std::string& id) {
        auto w = where(id);
        if (!w || !lineups_custom()) return std::nullopt;
        auto r = saved();
        auto t = r->find(w->team);
        if (t == r->end()) return std::nullopt;
        auto p = t->second.find(w->slot);
        return p == t->second.end() ? std::nullopt : std::optional<Player>{p->second};
    }

    std::shared_ptr<const Lineup> over(const std::shared_ptr<const Lineup>& lineup) {
        if (!lineups_custom()) return lineup;
        auto r = saved();
        if (r->empty()) return lineup;
        auto out = lineup ? std::make_shared<Lineup>(*lineup) : std::make_shared<Lineup>();
        size_t n = 0;
        for (const auto& [t, slots] : *r) n += slots.size();
        out->label = (lineup ? lineup->label : std::string("as packed")) + " + " + std::to_string(n) + " custom";
        lay(*out, *r);
        return out;
    }

    Roster draft() {
        std::lock_guard g{lock};
        return draft_locked();
    }
    bool draft_unsaved() {
        std::lock_guard g{lock};
        return !(draft_locked() == *saved_locked());
    }
    int draft_revision() {
        std::lock_guard g{lock};
        return revision;
    }

    Result submit(const std::string& text, const Lineup* weekly, bool replace, bool save) {
        Result out;
        out.parsed = parse(text, known_teams());
        std::lock_guard g{lock};
        if (out.parsed.ok()) {
            for (Edit& e : out.parsed.edits) {
                if (!e.player) continue;
                std::string why;
                if (!e.image_data.empty()) {
                    // (stored by a check too: the same picture is the same file, and Lock In or Close clears what's unused)
                    e.player->image = store_picture(e.image_data, why);
                    e.image_data.clear();
                }
                else if (!e.player->image.empty()) {
                    std::error_code ec;
                    if (!fs::exists(picture_file(e.player->image), ec)) {
                        out.parsed.warnings.push_back({e.team + "." + slot_names[(size_t)e.slot] + ".image", "isn't a picture this room has: left out"});
                        e.player->image.clear();
                    }
                }
                if (!why.empty()) out.parsed.errors.push_back({e.team + "." + slot_names[(size_t)e.slot] + ".image", why});
            }
        }
        if (!out.parsed.ok()) return out;
        if (weekly && !out.parsed.keep) {
            auto left = keep_weekly(out.parsed.edits, *weekly, draft_locked());
            if (!left.empty()) out.parsed.warnings.insert(out.parsed.warnings.begin(), left_note(left));
        }
        Roster next = apply(draft_locked(), out.parsed.edits, replace);
        out.changes = custom::changes(draft_locked(), next);
        if (save) {
            out.saved = out.changes.empty() || write_draft(next);
            if (!out.saved) out.parsed.errors.push_back({"", "New Blitz couldn't write the roster. Is the disk full?"});
        }
        return out;
    }

    std::string set_picture(const std::string& team, int slot, const std::string& file) {
        std::lock_guard g{lock};
        Roster next = draft_locked();
        auto t = next.find(team);
        if (t == next.end() || !t->second.count(slot)) return "That slot has no custom player yet: send one first";
        std::string why, key = store_picture(file, why);
        if (key.empty()) return "The picture " + why;
        t->second[slot].image = key;
        return write_draft(next) ? "" : "New Blitz couldn't write the roster. Is the disk full?";
    }

    std::optional<std::vector<Change>> lock_in() {
        std::lock_guard g{lock};
        const Roster next = draft_locked();
        auto what = custom::changes(*saved_locked(), next);
        std::error_code ec;
        if (!what.empty()) {
            if (!write(dir() / "roster.json", pretty(to_json(next, stored_ref, true)))) return std::nullopt;
            playing_now = std::make_shared<const Roster>(next);
        }
        fs::remove(dir() / "draft.json", ec);
        editing.reset();
        revision++;
        prune();
        return what;
    }

    void discard_draft() {
        std::lock_guard g{lock};
        std::error_code ec;
        fs::remove(dir() / "draft.json", ec);
        editing.reset();
        revision++;
        prune();
    }

    std::string picture(const std::string& key) { return image_key(key) ? read(picture_file(key)) : ""; }
    std::string picture_url(const std::string& key) {
        std::string jpg = picture(key);
        return jpg.empty() ? "" : "data:image/jpeg;base64," + base64(jpg);
    }
}
#endif
