#pragma once
#include <string>
#include <vector>

#include "anim.hpp"
#include "client_state.hpp"
#include "core/ai.hpp"
#include "net/game_room.hpp"
#include "net/loopback_transport.hpp"
#include "net/settings_store.hpp"
#include "net/stats_store.hpp"
#include "px/px_ui.hpp"
#include "raylib.h"

namespace dash {

enum class Scene { Home, Settings, Stats, HowTo, Lobby, Gameplay, MatchOver, Profile };

// The raylib client: one window, a fixed 1280x720 design space and a scene
// per screen.
class App {
public:
    bool init(int argc, char** argv);
    void run();
    void shutdown();

private:
    void update(float dt);
    void draw();
    void renderSplash(float dt);
    void drawHome();
    void drawSettings();
    void drawStats();
    void drawProfile();
    void drawHowTo();
    void drawLobby();
    void drawGameplay();
    void drawMatchOver();
    // Shared sub-screen chrome (Settings/Stats/How-to headers, confirm sheet).
    void drawScreenHeader(const char* titleKey, bool showChip, bool centerTitle = false);
    void drawConfirmModal(const char* titleKey, const char* bodyKey, const char* okId,
                          const char* cancelId);
    void showToast(const std::string& text, float seconds = 1.9f);
    void drawOverlay(const std::string& id, const std::string& titleKey, float w, float h);

    void onClick(const std::string& id);
    void onCardClick(int index);
    void discardCard(int index);
    void startMatch();
    void nextRound();
    void declareWithPlan(int index);
    void saveSettings();

    GameRoom room_;
    LoopbackTransport transport_{room_};
    ClientState state_;
    Settings settings_;
    SettingsStore settingsStore_;
    StatsStore statsStore_;
    Stats stats_;

    Scene scene_ = Scene::Home;
    Scene profileReturn_ = Scene::Home;  // where the coin chip's profile goes back to
    float homeClock_ = -1.0f;  // GetTime() when Home last became visible (fan deal-in)
    float howtoScroll_ = 0.0f, statsScroll_ = 0.0f;    // scroll offsets (px from top)
    float howtoMax_ = 0.0f, statsMax_ = 0.0f;          // max offsets from last draw
    bool stakeDrag_ = false;                            // stake slider is being dragged
    bool resetSettingsModal_ = false, resetStatsModal_ = false;
    std::string toastText_;                             // bottom toast (settings/stats)
    float toastUntil_ = -1.0f;
    bool dailyBonusPending_ = false;  // granted at startup; toast after the splash
    int walletBeforeMatch_ = 0;                         // coins at startMatch, for the record delta
    int lobbySeats_ = 4;
    bool verbose_ = false;
    bool quit_ = false;
    uint64_t seed_ = 0;

    px::HitMap hits_;

    // dragging a hand card onto the table discards it
    bool dragActive_ = false;
    int dragIndex_ = -1;
    Vector2 dragStart_{0.0f, 0.0f};
    Vector2 dragOffset_{0.0f, 0.0f};

    // the card that is currently flying (drawn from the stock, thrown away)
    anim::Tween fly_;
    int flyIndex_ = -1;
    bool flyIsDraw_ = false;
    Vector2 flyFrom_{0.0f, 0.0f};
    Vector2 flyTo_{0.0f, 0.0f};
    Card flyCard_{0, 0};
    bool showDeclare_ = false;
    int declarePlan_ = 0;
    bool leaveModal_ = false;
    bool notice_ = false;

    // Startup splash: presents the brand while each scene is rasterised once
    // into an offscreen target so the first real visit has no cold-frame hitch.
    bool splashActive_ = true;
    float splashClock_ = 0.0f;
    int splashFrames_ = 0;
    int prewarmIndex_ = 0;
    float splashShown_ = 0.0f;
    bool splashLeaving_ = false;
    float splashLeave_ = 0.0f;
    bool splashSkip_ = false;
    int splashTipSeed_ = -1;
    RenderTexture2D splashTarget_{};
    Texture2D splashIcon_{};
};

}  // namespace dash
