// net/host_address.cpp — see host_address.hpp. Purely local inspection; no
// packets are sent, so this is safe to call on desktop and Android.
#include "host_address.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace dash {
namespace {

bool isPrivate(const std::string& ip) {
    int a = 0, b = 0;
    if (std::sscanf(ip.c_str(), "%d.%d", &a, &b) != 2) return false;
    return a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
}

bool virtualIface(const std::string& name) {
    static const char* prefixes[] = {"lo", "virbr", "docker", "veth", "br-",
                                      "tun", "tap", "sit", "ppp", "dummy", "vmnet"};
    for (const char* p : prefixes)
        if (name.compare(0, std::strlen(p), p) == 0) return true;
    return false;
}

bool wifiIface(const std::string& name) {
    static const char* prefixes[] = {"wlan", "wlp", "wifi", "ap", "ath"};
    for (const char* p : prefixes)
        if (name.compare(0, std::strlen(p), p) == 0) return true;
    return false;
}

int score(const HostAddress& a) {
    int s = a.privateLan ? 100 : 0;
    if (wifiIface(a.iface)) s += 20;
    return s;
}

// Last resort: ask the kernel which local address it would use to reach the
// internet. UDP connect does not send a packet.
std::string viaDefaultRoute() {
#ifdef _WIN32
    return {};
#else
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return {};
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(80);
    inet_pton(AF_INET, "8.8.8.8", &dst.sin_addr);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&dst), sizeof dst) == 0) {
        sockaddr_in local{};
        socklen_t len = sizeof local;
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            char buf[INET_ADDRSTRLEN] = {};
            if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof buf)) {
                ::close(fd);
                return buf;
            }
        }
    }
    ::close(fd);
    return {};
#endif
}

}  // namespace

std::vector<HostAddress> hostAddresses() {
    std::vector<HostAddress> out;
#ifdef _WIN32
    // No getifaddrs on MinGW; the default-route probe below covers Windows.
#else
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) == 0) {
        for (ifaddrs* it = list; it; it = it->ifa_next) {
            if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
            const std::string name = it->ifa_name ? it->ifa_name : "";
            if (virtualIface(name)) continue;
            char buf[INET_ADDRSTRLEN] = {};
            if (!inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(it->ifa_addr)->sin_addr,
                           buf, sizeof buf)) continue;
            const std::string ip = buf;
            if (ip.compare(0, 4, "127.") == 0 || ip.compare(0, 4, "169.") == 0) continue;
            out.push_back({ip, name, isPrivate(ip)});
        }
        ::freeifaddrs(list);
    }
#endif
    if (out.empty()) {
        const std::string ip = viaDefaultRoute();
        if (!ip.empty()) out.push_back({ip, "", isPrivate(ip)});
    }
    std::sort(out.begin(), out.end(), [](const HostAddress& a, const HostAddress& b) {
        return score(a) > score(b);
    });
    return out;
}

std::string preferredHostAddress() {
    const auto list = hostAddresses();
    return list.empty() ? std::string() : list.front().address;
}

bool hotspotActive(std::string* ip) {
    for (const HostAddress& a : hostAddresses()) {
        if (a.privateLan && a.iface.compare(0, 2, "ap") == 0) {
            if (ip) *ip = a.address;
            return true;
        }
    }
    return false;
}

}  // namespace dash
