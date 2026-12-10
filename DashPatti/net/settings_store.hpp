#pragma once
#include <string>

namespace dash {

struct Settings {
    int stake = 100;
    bool music = true;
    bool sfx = true;
    float speed = 1.0f;         // 0.5 .. 2.0
    int aiLevel = 0;            // computer players: 0 = Default, 1 = Monte-Carlo
    std::string language = "en";  // "en" | "ne"
};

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
