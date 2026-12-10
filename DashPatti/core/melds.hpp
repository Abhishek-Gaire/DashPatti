#pragma once
#include <string>
#include <vector>

#include "card.hpp"

namespace dash {

// A declaration partitions the 11-card hand into {4-card group, 3-card group,
// 3-card group} plus one faltu card.  Card indices refer to hand positions.
struct MeldGroup {
    std::vector<int> cards;
    bool empty() const { return cards.empty(); }
};

struct MeldPlan {
    MeldGroup four;
    MeldGroup threeA;
    MeldGroup threeB;
    int faltu = -1;
};

// What a single group of cards can be.
struct GroupAnalysis {
    bool canRun = false;   // group can be completed into a same-suit run
    bool canSet = false;   // group can be completed into n-of-a-kind
    bool pureRun = false;  // group is ALREADY a natural same-suit run (no maal wilding)
};

GroupAnalysis analyzeGroup(const std::vector<Card>& hand, const std::vector<int>& idx, int maalRank);

// Validate a proposed declaration.  reason receives a human readable
// rejection reason when the declaration is illegal.
bool validateDeclaration(const std::vector<Card>& hand, int maalRank, const MeldPlan& plan,
                         std::string* reason = nullptr);

// Find one legal declaration for the given 11-card hand.
bool findValidDeclaration(const std::vector<Card>& hand, int maalRank, MeldPlan& out,
                          std::vector<MeldPlan>* alternatives = nullptr);

// True when the hand has at least one legal declaration.
bool canDeclare(const std::vector<Card>& hand, int maalRank);

// Best meld coverage of a hand: how many cards can be grouped into runs or
// sets of 3 or 4 (the rest are junk).  Used by the AI heuristic.
struct CoverResult {
    int covered = 0;
    int groups = 0;
    std::vector<MeldGroup> groups_detail;
};
CoverResult bestCoverage(const std::vector<Card>& hand, int maalRank);

// Coverage that must contain at least one pure suit run - this is what a
// declaration needs.
CoverResult bestCoverageWithPureRun(const std::vector<Card>& hand, int maalRank);

}  // namespace dash
