// net/host_address.hpp — #12: find the address friends should join on Wi-Fi
// or a personal hotspot. Never returns loopback; prefers private LAN addresses
// and Wi-Fi/hotspot interfaces over virtual adapters.
#pragma once

#include <string>
#include <vector>

namespace dash {

struct HostAddress {
    std::string address;   // dotted IPv4
    std::string iface;     // interface name (empty on some platforms)
    bool privateLan = false;
};

std::vector<HostAddress> hostAddresses();
std::string preferredHostAddress();

// #34: true when this device is acting as a Wi-Fi hotspot — an "ap*" interface
// with a private address. On Android that is the personal hotspot; on desktop
// it is normally false. When true, `ip` (if given) receives that address.
bool hotspotActive(std::string* ip = nullptr);

}  // namespace dash
