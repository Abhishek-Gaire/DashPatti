#pragma once
#include <string>
#include <vector>

namespace dash {

struct Settings {
    int stake = 100;
    int music = 100;           // music volume, 0 .. 100 (0 = off)
    int sfx = 100;             // effect volume, 0 .. 100 (0 = off)
    float speed = 1.0f;        // 0.5 .. 2.0
    int aiLevel = 0;            // computer players: 0 = Default, 1 = Monte-Carlo
    std::string language = "en";  // "en" | "ne"
    std::string playerName;      // display name sent to other players
    // Names of the computer seats (up to three).  An empty entry falls back
    // to the seat label (West / North / East).
    std::vector<std::string> aiNames;
    int theme = 0;               // 0 = Classic, 1 = Midnight, 2 = Crimson
};

// Player names are drawn with the baked atlas and travel over the wire, so
// only ASCII letters/digits/spaces are kept: runs of spaces collapse, the
// result is trimmed and capped at 16 characters.  Empty means "no name".
std::string sanitizePlayerName(const std::string& raw);

// settings.json next to the working directory.
class SettingsStore {
public:
    explicit SettingsStore(std::string path = "settings.json");

    bool load(Settings& out) const;
    bool save(const Settings& settings) const;
    const std::string& path() const { return path_; }

private:
    std::string path_;
};

}  // namespace dash
