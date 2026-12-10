#pragma once
#include <string>
#include <vector>

namespace dash {

// Suits: 0=heart, 1=diamond, 2=spade, 3=club.  Ranks: 1=A .. 13=K.
enum Suit { S_Heart = 0, S_Diamond = 1, S_Spade = 2, S_Club = 3 };

struct Card {
    int rank = 0;  // 1..13 (A=1, J=11, Q=12, K=13)
    int suit = 0;  // 0..3
};

inline bool operator==(const Card& a, const Card& b) { return a.rank == b.rank && a.suit == b.suit; }
inline bool operator!=(const Card& a, const Card& b) { return !(a == b); }

// Stable identity of a card in a standard 52-card deck.
inline int cardId(const Card& c) { return (c.rank - 1) * 4 + c.suit; }
inline Card cardFromId(int id) { Card c; c.rank = id / 4 + 1; c.suit = id % 4; return c; }

constexpr char kSuitChars[4] = {'h', 'd', 's', 'c'};
inline char suitChar(int s) { return kSuitChars[s & 3]; }

inline int suitFromChar(char c) {
    switch (c) {
        case 'h': case 'H': return S_Heart;
        case 'd': case 'D': return S_Diamond;
        case 's': case 'S': return S_Spade;
        case 'c': case 'C': return S_Club;
        default: return -1;
    }
}

// "A23456789TJQK" -> rank char (T = ten)
inline char rankChar(int r) {
    static const char* kRanks = "A23456789TJQK";
    if (r < 1 || r > 13) return '?';
    return kRanks[r - 1];
}

inline std::string cardName(const Card& c) {
    std::string s;
    s += rankChar(c.rank);
    s += suitChar(c.suit);
    return s;
}

}  // namespace dash
