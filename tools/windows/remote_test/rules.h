// What the Windows remote test (remote_test.cpp) may do, apart from Windows itself so tests/remote_rules_test.cpp can check it
// on a Mac. The commands are a fixed set; files stay in the test's own Data folder and are never programs.
#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace rules {
    inline std::string lower(std::string s) {
        for (char& c : s) c = (char)std::tolower((unsigned char)c);
        return s;
    }

    // A path inside the Data folder, with / or \ between its parts: no drive, no "..", nothing from the root, no streams.
    inline bool path_ok(const std::string& p) {
        if (p.empty() || p.size() > 180 || p[0] == '/' || p[0] == '\\') return false;
        std::string part;
        for (size_t i = 0; i <= p.size(); i++) {
            const char c = i < p.size() ? p[i] : '/';
            if (c == '/' || c == '\\') {
                if (part.empty() || part == "..") return false;
                if (part != "." && (part.back() == '.' || part.back() == ' ')) return false;  // Windows drops them: "a.exe." is a.exe
                part.clear();
                continue;
            }
            if ((unsigned char)c < 32 || std::string("<>:\"|?*").find(c) != std::string::npos) return false;
            part += c;
        }
        return true;
    }

    // What may be written there: the kinds of file the game's data folder holds, so never something Windows would run.
    inline bool writable(const std::string& p) {
        if (!path_ok(p)) return false;
        const size_t slash = p.find_last_of("/\\"), dot = p.find_last_of('.');
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return false;
        const std::string ext = lower(p.substr(dot));
        for (const char* ok : {".json", ".txt", ".state", ".mpk", ".sav", ".bin", ".bak", ".old", ".nbpak", ".png", ".jpg"})
            if (ext == ok) return true;
        return false;
    }

    // A line for the game's live input (src/main/dev_input.cpp). PASSDUMP takes a folder, anywhere: not from here.
    inline bool live_ok(const std::string& line) {
        if (line.empty() || line.size() > 400) return false;
        if (lower(line).find("passdump") != std::string::npos) return false;
        return line.find('\\') == std::string::npos && line.find("..") == std::string::npos && line.find(" /") == std::string::npos;
    }

    // "BLITZ_NAME=value" for one start of the game, except the ones this program sets itself or that name a file.
    inline bool env_ok(const std::string& pair) {
        const size_t eq = pair.find('=');
        if (eq == std::string::npos || pair.rfind("BLITZ_", 0) != 0 || eq < 7) return false;
        const std::string name = pair.substr(0, eq), value = pair.substr(eq + 1);
        for (char c : name) if (!(std::isupper((unsigned char)c) || std::isdigit((unsigned char)c) || c == '_')) return false;
        for (const char* no : {"BLITZ_INPUT_LIVE", "BLITZ_SHOTS_DIR", "BLITZ_RESOURCES", "BLITZ_EXPERIENCE", "BLITZ_WAIT_PID"})
            if (name.rfind(no, 0) == 0) return false;
        return value.size() <= 60 && value.find_first_of("\\/:\"%") == std::string::npos;
    }

    // A result's name in the mailbox.
    inline bool name_ok(const std::string& n) {
        if (n.empty() || n.size() > 60) return false;
        return std::all_of(n.begin(), n.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_' || c == '.'; });
    }

    struct Command { std::string verb, name, rest; };
    inline Command split(const std::string& line) {
        Command c;
        size_t a = line.find(' ');
        c.verb = line.substr(0, a);
        if (a == std::string::npos) return c;
        size_t b = line.find(' ', a + 1);
        c.name = line.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
        if (b != std::string::npos) c.rest = line.substr(b + 1);
        return c;
    }
    inline std::vector<std::string> words(const std::string& s) {
        std::vector<std::string> out;
        std::string w;
        for (char c : s + " ") {
            if (c != ' ') { w += c; continue; }
            if (!w.empty()) out.push_back(w);
            w.clear();
        }
        return out;
    }

    // "https://host/key/up" -> host, "/key"; anything else is refused.
    inline bool address(std::string a, std::string& host, std::string& base) {
        while (!a.empty() && std::isspace((unsigned char)a.back())) a.pop_back();
        const std::string https = "https://", up = "/up";
        if (a.rfind(https, 0) != 0 || a.size() < up.size() || a.compare(a.size() - up.size(), up.size(), up) != 0) return false;
        a = a.substr(https.size(), a.size() - https.size() - up.size());
        const size_t slash = a.find('/');
        if (slash == std::string::npos || slash == 0 || slash + 1 >= a.size()) return false;
        host = a.substr(0, slash);
        base = a.substr(slash);
        return true;
    }
}
