// net/discovery.hpp — #33: zero-config LAN table discovery over UDP.
//
// A host broadcasts its table name + TCP port on kDiscoveryPort; clients on
// the same Wi-Fi / hotspot listen and list the tables they hear. Header-only
// so every target (server, raylib client, Android NDK) gets it via -Inet with
// no extra source files. Only public join information goes on the wire — no
// hands, settings or game events.
#pragma once

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "json_lite.hpp"
#include "socket_compat.hpp"

namespace dash {

constexpr int kDiscoveryPort = 8787;
constexpr int kDiscoveryVersion = 1;
constexpr int kDiscoveryTtlSeconds = 4;

struct DiscoveredTable {
    std::string name;
    std::string host;
    int port = 0;
    std::chrono::steady_clock::time_point seen{};
};

namespace discovery_detail {
#ifdef _WIN32
using Socket = SOCKET;
using SocketSize = int;
#else
using Socket = int;
using SocketSize = ssize_t;
#endif
inline bool validSocket(Socket fd) {
#ifdef _WIN32
    return fd != INVALID_SOCKET;
#else
    return fd >= 0;
#endif
}
inline void closeSocket(Socket fd) {
#ifdef _WIN32
    ::closesocket(fd);
#else
    ::close(fd);
#endif
}
inline std::string localIp(const sockaddr_in& from) {
    char buf[INET_ADDRSTRLEN] = {};
    const char* p = ::inet_ntop(AF_INET, &from.sin_addr, buf, sizeof buf);
    return p ? std::string(p) : std::string();
}
}  // namespace discovery_detail

// Host side: one datagram per interval to the LAN broadcast address.
class DiscoveryBroadcaster {
public:
    explicit DiscoveryBroadcaster(std::string name, int port, int intervalMs = 1000,
                                  int discoveryPort = kDiscoveryPort,
                                  std::string target = "255.255.255.255")
        : name_(std::move(name)), port_(port), intervalMs_(intervalMs),
          discoveryPort_(discoveryPort), target_(std::move(target)) {}
    ~DiscoveryBroadcaster() { stop(); }

    DiscoveryBroadcaster(const DiscoveryBroadcaster&) = delete;
    DiscoveryBroadcaster& operator=(const DiscoveryBroadcaster&) = delete;

    bool start() {
        if (thread_.joinable()) return false;
        running_.store(true);
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() {
        running_.store(false);
        if (thread_.joinable()) thread_.join();
    }

private:
    void run() {
#ifdef _WIN32
        WSADATA wsa;
        ::WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
        const discovery_detail::Socket fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (!discovery_detail::validSocket(fd)) { running_.store(false); return; }
        int on = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST,
                     reinterpret_cast<const char*>(&on), sizeof on);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(discoveryPort_));
        addr.sin_addr.s_addr = ::inet_addr(target_.c_str());

        while (running_.load()) {
            json::Object obj;
            obj["type"] = json::Value::makeString("dashpatti-table");
            obj["v"] = json::Value::makeNumber(kDiscoveryVersion);
            obj["name"] = json::Value::makeString(name_);
            obj["port"] = json::Value::makeNumber(port_);
            const std::string payload = json::dump(json::Value::makeObject(obj));
            ::sendto(fd, payload.data(), static_cast<int>(payload.size()), 0,
                     reinterpret_cast<const sockaddr*>(&addr), sizeof addr);
            for (int waited = 0; waited < intervalMs_ && running_.load(); waited += 50)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        discovery_detail::closeSocket(fd);
#ifdef _WIN32
        ::WSACleanup();
#endif
    }

    std::string name_;
    int port_;
    int intervalMs_;
    int discoveryPort_;
    std::string target_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

// Client side: keeps a deduplicated, expiring list of advertised tables.
class DiscoveryListener {
public:
    explicit DiscoveryListener(int port = kDiscoveryPort) : port_(port) {}
    ~DiscoveryListener() { stop(); }

    DiscoveryListener(const DiscoveryListener&) = delete;
    DiscoveryListener& operator=(const DiscoveryListener&) = delete;

    bool start() {
        if (thread_.joinable()) return false;
        running_.store(true);
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() {
        running_.store(false);
        if (thread_.joinable()) thread_.join();
    }

    std::vector<DiscoveredTable> tables() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<DiscoveredTable> out;
        const auto now = std::chrono::steady_clock::now();
        for (auto it = tables_.begin(); it != tables_.end();) {
            if (now - it->second.seen > std::chrono::seconds(kDiscoveryTtlSeconds))
                it = tables_.erase(it);
            else { out.push_back(it->second); ++it; }
        }
        return out;
    }

private:
    void run() {
#ifdef _WIN32
        WSADATA wsa;
        ::WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
        const discovery_detail::Socket fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (!discovery_detail::validSocket(fd)) { running_.store(false); return; }
        int on = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
                     reinterpret_cast<const char*>(&on), sizeof on);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(port_));
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) < 0) {
            discovery_detail::closeSocket(fd);
            running_.store(false);
            return;
        }

        while (running_.load()) {
#ifdef _WIN32
            WSAPOLLFD pfd{};
            pfd.fd = fd;
            pfd.events = POLLIN;
            const int rc = ::WSAPoll(&pfd, 1, 200);
#else
            pollfd pfd{};
            pfd.fd = fd; pfd.events = POLLIN;
            const int rc = ::poll(&pfd, 1, 200);
#endif
            if (!running_.load()) break;
            if (rc <= 0) continue;

            char buf[2048];
            sockaddr_in from{};
#ifdef _WIN32
            int fromLen = sizeof from;
#else
            socklen_t fromLen = sizeof from;
#endif
            const discovery_detail::SocketSize n = ::recvfrom(fd, buf, static_cast<int>(sizeof buf), 0,
                                         reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n <= 0) continue;
            const json::Value msg = json::parse(std::string(buf, static_cast<std::size_t>(n)));
            if (msg.type != json::Value::Type::Object ||
                msg.get("type").asString() != "dashpatti-table" ||
                msg.get("v").asInt(0) != kDiscoveryVersion)
                continue;
            const int port = msg.get("port").asInt(0);
            const std::string host = discovery_detail::localIp(from);
            if (port < 1 || port > 65535 || host.empty()) continue;
            std::string name = msg.get("name").asString("DashPatti");
            if (name.empty() || name.size() > 48) name = "DashPatti";

            std::lock_guard<std::mutex> lock(mutex_);
            const std::string key = host + ":" + std::to_string(port);
            auto& entry = tables_[key];
            entry.name = std::move(name);
            entry.host = host;
            entry.port = port;
            entry.seen = std::chrono::steady_clock::now();
        }
        discovery_detail::closeSocket(fd);
#ifdef _WIN32
        ::WSACleanup();
#endif
    }

    int port_;
    std::atomic<bool> running_{false};
    std::thread thread_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, DiscoveredTable> tables_;
};

}  // namespace dash
