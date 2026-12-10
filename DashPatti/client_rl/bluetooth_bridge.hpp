// client_rl/bluetooth_bridge.hpp — #35: the single RFCOMM relay shared with
// the JNI callbacks. The Java helper names connections with small integer ids;
// C++ maps those to GameRoom PeerIds so relay frames route to the right seat.
#pragma once

#include <map>

#include "bluetooth_relay_transport.hpp"

namespace dash {

inline BluetoothRelayTransport*& activeBluetoothRelay() {
    static BluetoothRelayTransport* relay = nullptr;
    return relay;
}

inline std::map<int, PeerId>& btJavaIds() {
    static std::map<int, PeerId> ids;  // Java connection id -> PeerId
    return ids;
}

inline int btJavaId(PeerId peer) {
    for (const auto& [id, p] : btJavaIds())
        if (p == peer) return id;
    return -1;
}

}  // namespace dash
