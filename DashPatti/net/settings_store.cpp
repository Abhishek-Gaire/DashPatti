#include "settings_store.hpp"

#include <fstream>
#include <sstream>

#include "core/rules.hpp"
#include "json_lite.hpp"

namespace dash {

SettingsStore::SettingsStore(std::string path) : path_(std::move(path)) {}

std::string sanitizePlayerName(const std::string& raw) {
    std::string out;
    bool lastSpace = false;
    for (char c : raw) {
        const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        if (alpha || digit) {
            out.push_back(c);
            lastSpace = false;
        } else if (c == ' ' && !out.empty() && !lastSpace) {
            out.push_back(' ');
            lastSpace = true;
        }
        if (out.size() >= 16) break;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool SettingsStore::load(Settings& out) const {
    std::ifstream in(path_);
    if (!in) return false;
    std::stringstream buf;
    buf << in.rdbuf();
    json::Value root = json::parse(buf.str());
    if (root.type != json::Value::Type::Object) return false;
    Settings s;
    if (root.has("stake")) s.stake = std::min(kStakeMax, std::max(kStakeMin, root.get("stake").asInt(s.stake)));
    // Volumes are 0..100; older saves stored them as on/off booleans.
    auto loadVolume = [&root](const char* key, int& out) {
        if (!root.has(key)) return;
        const json::Value& v = root.get(key);
        if (v.type == json::Value::Type::Bool) {
            out = v.asBool() ? 100 : 0;
        } else if (v.type == json::Value::Type::Number) {
            out = std::min(100, std::max(0, v.asInt()));
        }
    };
    loadVolume("music", s.music);
    loadVolume("sfx", s.sfx);
    if (root.has("speed")) s.speed = static_cast<float>(root.get("speed").asDouble(s.speed));
    if (root.has("aiLevel")) s.aiLevel = root.get("aiLevel").asInt(s.aiLevel) == 1 ? 1 : 0;
    if (root.has("language")) s.language = root.get("language").asString(s.language);
    if (root.has("playerName")) s.playerName = sanitizePlayerName(root.get("playerName").asString());
    if (root.has("aiNames")) {
        s.aiNames.clear();
        for (const json::Value& v : root.get("aiNames").asArray()) {
            if (s.aiNames.size() >= 3) break;
            s.aiNames.push_back(sanitizePlayerName(v.asString()));
        }
    }
    if (root.has("theme")) s.theme = std::max(0, std::min(2, root.get("theme").asInt(s.theme)));
    if (s.language != "ne") s.language = "en";
    out = s;
    return true;
}

bool SettingsStore::save(const Settings& settings) const {
    json::Object o;
    o["stake"] = json::Value::makeNumber(settings.stake);
    o["music"] = json::Value::makeNumber(std::min(100, std::max(0, settings.music)));
    o["sfx"] = json::Value::makeNumber(std::min(100, std::max(0, settings.sfx)));
    o["speed"] = json::Value::makeNumber(settings.speed);
    o["aiLevel"] = json::Value::makeNumber(settings.aiLevel);
    o["language"] = json::Value::makeString(settings.language);
    o["playerName"] = json::Value::makeString(sanitizePlayerName(settings.playerName));
    {
        json::Array names;
        for (std::size_t i = 0; i < 3; ++i) {
            names.push_back(json::Value::makeString(
                i < settings.aiNames.size() ? sanitizePlayerName(settings.aiNames[i])
                                            : std::string()));
        }
        o["aiNames"] = json::Value::makeArray(names);
    }
    o["theme"] = json::Value::makeNumber(std::max(0, std::min(2, settings.theme)));
    std::ofstream out(path_);
    if (!out) return false;
    out << json::dump(json::Value::makeObject(o));
    return true;
}

}  // namespace dash
