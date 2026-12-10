#pragma once
#include "game_room.hpp"

namespace dash {

// In-process transport: the human seat and the AI seats talk to the room
// without a socket.  A LAN transport could be added later by feeding the
// same commands into the room.
class LoopbackTransport {
public:
    explicit LoopbackTransport(GameRoom& room) : room_(room) {}

    void send(const Command& cmd) { room_.submit(cmd); }
    void pump() { room_.pump(); }

private:
    GameRoom& room_;
};

}  // namespace dash
