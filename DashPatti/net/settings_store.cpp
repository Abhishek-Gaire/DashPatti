#include "settings_store.hpp"

#include <fstream>
#include <sstream>

#include "core/rules.hpp"
#include "json_lite.hpp"

namespace dash {

SettingsStore::SettingsStore(std::string path) : path_(std::move(path)) {}

bool SettingsStore::load(Settings& out) const {
    std::ifstream in(path_);
    if (!in) return false;
    std::stringstream buf;
    buf << in.rdbuf();
    json::Value root = json::parse(buf.str());
    if (root.type != json::Value::Type::Object) return false;
    Settings s;
    if (root.has("stake")) s.stake = std::min(kStakeMax, std::max(kStakeMin, root.get("stake").asInt(s.stake)));
    if (root.has("music")) s.music = root.get("music").asBool(s.music);
    if (root.has("sfx")) s.sfx = root.get("sfx").asBool(s.sfx);
    if (root.has("speed")) s.speed = static_cast<float>(root.get("speed").asDouble(s.speed));
    if (root.has("aiLevel")) s.aiLevel = root.get("aiLevel").asInt(s.aiLevel) == 1 ? 1 : 0;
    if (root.has("language")) s.language = root.get("language").asString(s.language);
    if (s.language != "ne") s.language = "en";
    out = s;
    return true;
}

bool SettingsStore::save(const Settings& settings) const {
    json::Object o;
    o["stake"] = json::Value::makeNumber(settings.stake);
    o["music"] = json::Value::makeBool(settings.music);
    o["sfx"] = json::Value::makeBool(settings.sfx);
    o["speed"] = json::Value::makeNumber(settings.speed);
    o["aiLevel"] = json::Value::makeNumber(settings.aiLevel);
    o["language"] = json::Value::makeString(settings.language);
    std::ofstream out(path_);
    if (!out) return false;
    out << json::dump(json::Value::makeObject(o));
    return true;
}

}  // namespace dash
