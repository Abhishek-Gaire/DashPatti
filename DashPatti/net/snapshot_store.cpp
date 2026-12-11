#include "snapshot_store.hpp"

#include <fstream>
#include <sstream>

namespace dash {

bool SnapshotStore::load(json::Value& out) const {
    if (path_.empty()) return false;
    std::ifstream in(path_, std::ios::binary);
    if (!in) return false;
    std::stringstream buf;
    buf << in.rdbuf();
    json::Value root = json::parse(buf.str());
    if (root.type != json::Value::Type::Object) return false;
    out = root;
    return true;
}

void SnapshotStore::save(const json::Value& v) const {
    if (path_.empty()) return;
    const std::string tmp = path_ + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
        if (!out) return;
        out << json::dump(v) << "\n";
        out.flush();
        if (!out) return;
    }
    // rename() replaces atomically on POSIX; fall back for platforms that
    // refuse to overwrite an existing destination.
    if (std::rename(tmp.c_str(), path_.c_str()) != 0) {
        std::remove(path_.c_str());
        if (std::rename(tmp.c_str(), path_.c_str()) != 0) return;
    }
}

bool SnapshotStore::clear() const {
    if (path_.empty()) return false;
    if (std::remove(path_.c_str()) != 0) return false;
    return true;
}

}  // namespace dash
