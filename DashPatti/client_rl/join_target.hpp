// client_rl/join_target.hpp — #24: turn a typed address/short code into a TCP
// target. Pure string math, no sockets or UI, so it is unit-testable alone.
#pragma once

#include <cctype>
#include <string>
#include <vector>

namespace dash {

struct JoinTarget {
    std::string ip;
    int port = 8081;
};

// Accepted forms (all on the same Wi-Fi/hotspot):
//   192.168.1.4          full IPv4, default port
//   192.168.1.4:9000     full IPv4 with an explicit native TCP port
//   1.4                  short code: our /16 prefix + those two octets
//   4                    short code: our /24 prefix + that octet
// `localIp` supplies the prefix; each octet must be 0..255. Returns false for
// anything else (empty, too many parts, non-numeric, bad port).
inline bool parseJoinTarget(const std::string& text, int defaultPort,
                            const std::string& localIp, JoinTarget& out) {
    std::string s;
    for (unsigned char c : text)
        if (!std::isspace(c)) s.push_back(static_cast<char>(c));
    if (s.empty()) return false;

    std::string portText;
    const std::size_t colon = s.find(':');
    if (colon != std::string::npos) {
        portText = s.substr(colon + 1);
        s = s.substr(0, colon);
    }

    std::vector<int> parts;
    std::size_t i = 0;
    while (i < s.size()) {
        const std::size_t begin = i;
        int value = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            value = value * 10 + (s[i] - '0');
            ++i;
        }
        if (i == begin || value > 255) return false;
        parts.push_back(value);
        if (i < s.size()) {
            if (s[i] != '.') return false;
            ++i;
        }
    }
    if (parts.empty() || parts.size() > 4) return false;

    int port = defaultPort;
    if (!portText.empty()) {
        int value = 0;
        for (char c : portText) {
            if (c < '0' || c > '9') return false;
            value = value * 10 + (c - '0');
            if (value > 65535) return false;
        }
        if (value < 1) return false;
        port = value;
    }

    std::vector<int> local;
    std::size_t j = 0;
    while (j < localIp.size()) {
        const std::size_t begin = j;
        int value = 0;
        while (j < localIp.size() && localIp[j] >= '0' && localIp[j] <= '9') {
            value = value * 10 + (localIp[j] - '0');
            ++j;
        }
        if (j == begin || value > 255) return false;
        local.push_back(value);
        if (j < localIp.size()) {
            if (localIp[j] != '.') return false;
            ++j;
        }
    }
    if (parts.size() < 4 && local.size() != 4) return false;

    const std::size_t missing = 4 - parts.size();
    for (std::size_t k = missing; k > 0; --k)
        parts.insert(parts.begin(), local[k - 1]);
    out.ip = std::to_string(parts[0]) + "." + std::to_string(parts[1]) + "." +
             std::to_string(parts[2]) + "." + std::to_string(parts[3]);
    out.port = port;
    return true;
}

}  // namespace dash
