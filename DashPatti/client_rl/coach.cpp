// client_rl/coach.cpp — see coach.hpp.
#include "coach.hpp"

#include <string>

#include "card.hpp"
#include "i18n.hpp"

namespace dash {
namespace {

const char* idFor(CoachSituation s) {
    switch (s) {
        case CoachSituation::Watch:       return "watch";
        case CoachSituation::DrawTurn:    return "draw";
        case CoachSituation::DiscardTurn: return "discard";
        case CoachSituation::CanDeclare:  return "declare";
        case CoachSituation::None:        break;
    }
    return "";
}

}  // namespace

CoachSituation coachSituation(const ClientState& state) {
    if (state.spectating()) return CoachSituation::None;
    if (state.phase == Phase::Idle || state.phase == Phase::RoundOver ||
        state.phase == Phase::MatchOver || state.matchOver)
        return CoachSituation::None;
    if (!state.ourTurn()) return CoachSituation::Watch;
    if (state.phase == Phase::AwaitDraw) return CoachSituation::DrawTurn;
    if (state.phase == Phase::AwaitDiscard)
        return state.canDeclare ? CoachSituation::CanDeclare : CoachSituation::DiscardTurn;
    return CoachSituation::Watch;
}

CoachTip coachTip(const ClientState& state) {
    CoachTip tip;
    tip.situation = coachSituation(state);
    if (tip.situation == CoachSituation::None) return tip;
    const std::string id = idFor(tip.situation);
    tip.title = i18n::t("coach_t_" + id);
    tip.doText = i18n::t("coach_do_" + id);
    tip.dontText = i18n::t("coach_dont_" + id);
    std::string maal = std::string(1, rankChar(state.maalRank));
    tip.stats = i18n::t("coach_goal") + "  |  " + i18n::t("game_maal") + " " + maal;
    tip.wantsHint = tip.situation == CoachSituation::DiscardTurn;
    return tip;
}

}  // namespace dash
