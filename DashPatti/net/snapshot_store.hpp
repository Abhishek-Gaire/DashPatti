#pragma once
// net/snapshot_store.hpp — durable JSON snapshot store (like StatsStore /
// SettingsStore): load/save one json::Value, written atomically so a killed
// app cannot leave a half-written save behind.
#include <string>
#include <utility>

#include "json_lite.hpp"

namespace dash {

// The conventional snapshot file name (next to the working directory;
// Android lands it in the app's private data dir via the chdir in
// App::init).
inline constexpr const char* kSnapshotFileName = "snapshot.json";

class SnapshotStore {
public:
    SnapshotStore() = default;
    explicit SnapshotStore(std::string path) : path_(std::move(path)) {}
    void setPath(const std::string& path) { path_ = path; }
    const std::string& path() const { return path_; }

    // Parses the file; false if it is missing or corrupt.
    bool load(json::Value& out) const;
    // Atomically writes the value (no-op when no path is set).
    void save(const json::Value& v) const;
    // Removes the file (no-op when no path is set); false if none exists.
    bool clear() const;

private:
    std::string path_;
};

}  // namespace dash
