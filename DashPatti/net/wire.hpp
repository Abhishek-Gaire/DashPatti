#pragma once
#include <string>
#include <vector>

#include "event.hpp"
#include "game_core.hpp"
#include "game_room.hpp"
#include "json_lite.hpp"

namespace dash {

// Wire protocol for remote play: one JSON envelope per length-prefixed
// frame (big-endian uint32 length + payload, same framing as 10 Mahra).
// Envelopes: {"type":"ev",...Event}, {"type":"cmd",...Command},
// {"type":"welcome",seat,seatCount,stake,hostSeat}, {"type":"seats",...},
// {"type":"state",snap:{...}}, {"type":"hello",coins}, ping/pong.

// ---- framing ---------------------------------------------------------------
constexpr std::size_t kMaxFrameBytes = 1u << 20;
std::string encodeFrame(const std::string& payload);

enum class FrameStatus { NeedMore, Ok, Error };
// Consumes every complete frame from the front of `buffer`.
FrameStatus decodeFrames(std::string& buffer, std::vector<std::string>& out);

// ---- envelopes ---------------------------------------------------------------
std::string messageType(const std::string& payload);  // "" if not an object

std::string eventMessage(const Event& ev);
bool parseEventMessage(const std::string& payload, Event& out);

std::string commandMessage(const Command& cmd);
bool parseCommandMessage(const std::string& payload, Command& out);

std::string welcomeMessage(int seat, int seatCount, int stake, int hostSeat,
                           const std::vector<std::string>& names = {});
std::string seatsMessage(const std::vector<int>& occupied, int seatCount, bool started,
                         const std::vector<std::string>& names = {});
std::string helloMessage(int coins, const std::string& name = "");
inline const char* pingMessage() { return "{\"type\":\"ping\"}"; }
inline const char* pongMessage() { return "{\"type\":\"pong\"}"; }

// Host catch-up snapshot for a seat joining (or rejoining) mid-match:
// the seat's own hand plus the public table state, as a JSON object.
json::Value snapshotValue(const GameSession& session, int seat);
std::string snapshotMessage(const GameSession& session, int seat);
// Extracts the snapshot object from a "state" envelope (dump it back to a
// string for ClientState::applySnapshot); false if not a state message.
bool parseSnapshotMessage(const std::string& payload, std::string& snapshotJsonOut);

}  // namespace dash
