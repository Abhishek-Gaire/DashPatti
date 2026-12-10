#pragma once
#include <string>
#include <vector>

namespace dash {

struct CardInfo {
    int rank = 0;
    int suit = 0;
    bool maal = false;
};

struct TransferInfo {
    int from = 0;
    int to = 0;
    int amount = 0;
    bool topUp = false;
};

// One event delivered to one client.  Clients see only what they are allowed
// to see (see the privacy invariant).
struct Event {
    std::string type;
    int seat = -1;
    int number = 0;
    int number2 = 0;
    std::string text;
    std::string text2;
    std::vector<CardInfo> cards;
    std::vector<std::vector<CardInfo>> groups;
    std::vector<int> counts;
    std::vector<int> seats;
    std::vector<TransferInfo> transfers;
};

}  // namespace dash
