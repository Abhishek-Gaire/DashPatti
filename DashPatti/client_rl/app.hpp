#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#ifdef PLATFORM_ANDROID
#include <utility>  // std::pair for the Bluetooth device list
#endif
#include <vector>

#include "anim.hpp"
#include "client_state.hpp"
#include "coach.hpp"
#include "input.hpp"
#include "core/card.hpp"
#include "net/discovery.hpp"
#include "net/event.hpp"
#include "net/game_room.hpp"
#include "net_link.hpp"
#include "net/loopback_transport.hpp"
#include "net/settings_store.hpp"
#include "net/stats_store.hpp"
#include "px/px_ui.hpp"
#include "raylib.h"

namespace dash {

enum class Scene { Home, Settings, Stats, HowTo, Lobby, Gameplay, MatchOver, Profile, Join };

// The raylib client: one window, a fixed 1280x720 design space and a scene
// per screen.
class App {
public:
    bool init(int argc, char** argv);
    void run();
    void shutdown();

private:
    void update(float dt);
    void updateSafeInsets();  // Android gesture-bar/notch insets (layout.hpp)
    void draw();
    void renderSplash(float dt);
    void drawHome();
    void drawSettings();
    void drawStats();
    void drawProfile();
    void drawHowTo();
    void drawLobby();
    void drawLobbyHost();
    void drawLobbyJoin();
    void drawJoin();
    void drawGameplay();
    void drawMatchOver();
    // Shared sub-screen chrome (Settings/Stats/How-to headers, confirm sheet).
    void drawScreenHeader(const char* titleKey, bool showChip, bool centerTitle = false);
    void drawConfirmModal(const char* titleKey, const char* bodyKey, const char* okId,
                          const char* cancelId);
    void showToast(const std::string& text, float seconds = 1.9f);
    void drawOverlay(const std::string& id, const std::string& titleKey, float w, float h);

    void onClick(const std::string& id);
    // Keyboard/gamepad focus (10 Mahra #6): walks the last drawn hit map.
    void updateFocus(float dt, const std::vector<int>& keys);
    int moveFocus(int from, const UiInput& in) const;
    int firstFocusable() const;
    bool focusableAt(std::size_t index) const;
    bool navigateHits(const UiInput& in);  // move/activate the focused hit
                                          // (false once the focus is lost)
    bool resolveFocus();                  // re-find focusId_ in the hit map
    void gameplayFocus(const UiInput& in);
    void onCardClick(int index);
    void discardCard(int index);
    void startMatch();
    // Snapshot resume (10 Mahra #15): Home's PLAY becomes a prompt when a
    // snapshot was found at startup.
    void resumeGame();
    void drawResumeModal();
    // Game log (#19): record a public event line and draw the modal.
    void pushGameLog(const std::string& line);
    void drawGameLogModal();
    // Re-reads the snapshot file and updates resumePending_ / resumeInfo_.
    // Called at startup and whenever Home becomes visible again, so the
    // Continue strip reflects a match that was just left, or just finished.
    void refreshResume();
    // Multiplayer (see net_link.hpp): one event sink for every transport,
    // and one command sender routed by mode_.
    void onRoomEvent(const Event& ev);
    void sendCommand(const Command& cmd);
    void startHosting(bool useBt);
    void stopHosting();
    void connectJoinText();
    void connectJoin(const std::string& host, int port);
    void disconnectJoin();
    void handleJoinPayload(const std::string& text);
    void pollJoin(float dt);
    void nextRound();
    void declareWithPlan(int index);
    void saveSettings();
    // One reusable single-line text field (Join address, player name):
    // focus ring, blinking caret, paste/clear buttons.  -field/-paste/-clear
    // hit ids are "<idPrefix>-field" etc.  Compact fields (the AI names) skip
    // the paste/clear pills and use a smaller type so three fit on one row.
    void drawTextField(const std::string& idPrefix, px::Rect r,
                       const std::string& placeholder, std::string& text, bool& focus,
                       bool compact = false);
    // Feeds the queued keyboard/IME characters into the focused field.
    // Returns true when Enter was pressed.
    bool handleTextFieldKeys(std::string& text, std::size_t maxLen);
    void commitNames();  // sanitize + persist the edited name fields
    // Display label of a computer seat: its edited AI name, else the seat key.
    std::string aiSeatLabel(int seat) const;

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
    float insetsT_ = 0.0f;     // safe-insets refresh timer (Android)
    float howtoScroll_ = 0.0f, statsScroll_ = 0.0f;    // scroll offsets (px from top)
    float howtoMax_ = 0.0f, statsMax_ = 0.0f;          // max offsets from last draw
    float settingsScroll_ = 0.0f, settingsMax_ = 0.0f;  // the Settings list scrolls too
    bool stakeDrag_ = false;                            // stake slider is being dragged
    bool musicDrag_ = false;                           // music volume slider drag
    bool sfxDrag_ = false;                             // effects volume slider drag
    int musicLast_ = 100, sfxLast_ = 100;               // last non-zero volume (mute toggle)
    bool resetSettingsModal_ = false, resetStatsModal_ = false;
    std::string toastText_;                             // bottom toast (settings/stats)
    float toastUntil_ = -1.0f;
    bool dailyBonusPending_ = false;  // granted at startup; toast after the splash
    // Snapshot resume (10 Mahra #15).
    bool resumePending_ = false;   // a snapshot.json exists
    bool resumeOpen_ = false;     // the "Continue / New game" modal is up
    // Game log (#19): public match events, oldest first (the modal shows
    // the newest first).
    std::vector<std::string> gameLogLines_;
    bool gameLogOpen_ = false;    // the "Game Log" modal is up
    int gameLogRound_ = 0;       // current round number (from "deal" events)
    json::Value resumeSnapshot_;  // the loaded room snapshot
    struct ResumeInfo {           // what Home's Continue strip shows
        int round = 1;            // round number (1-based, as in the game header)
        int roundsTotal = 4;
        bool roundEnded = false;  // saved between rounds
    } resumeInfo_;
    float resumeSlide_ = 0.0f;    // 0..1: eases the hero up to make room for the strip
    Scene prevScene_ = Scene::Home;  // detects "Home just became visible"
    int tipOfDay_ = 0;            // index into the tip_N strings, fixed per calendar day
    // First-game coach (client_rl/coach.*): shown in a new player's first
    // game and replayable from How To Play. `seen` lives in a local flag file
    // (tutorial_seen), not in the host settings.
    bool coachActive_ = false;     // coach panel showing in the current game
    bool coachSeen_ = false;       // the player has had the coach before
    bool coachSaved_ = false;      // the flag file already says "seen"
    bool coachSawGameplay_ = false;  // the coached game has actually started
    std::string coachHintKey_;    // one auto-hint per turn
    CoachTip coachTip_;           // advice for this frame
    void loadCoachFlag();
    void saveCoachFlag();
    void updateCoach();
    int walletBeforeMatch_ = 0;                         // coins at startMatch, for the record delta
    bool matchOverPending_ = false;                     // record written when the coins event lands
    std::vector<int> matchRoundWinners_;                // this match's round winners, in order
    int expandedStatsIdx_ = -1;                         // history row expanded on the Stats screen (-1 = none)
    int lobbySeats_ = 4;

    // ---- multiplayer -------------------------------------------------------
    enum class NetMode { Local, Host, JoinTcp, JoinBt };
    NetMode mode_ = NetMode::Local;
    std::unique_ptr<HostLink> host_;
    std::unique_ptr<TcpJoinLink> joinTcp_;
#ifdef PLATFORM_ANDROID
    std::unique_ptr<BtJoinLink> joinBt_;
#endif
    bool hostUseBt_ = false;
    int hostTcpPort_ = 8081;
    int pendingHostPort_ = 0;                   // --host-port CLI
    std::string pendingJoin_;                   // --join CLI
    bool mpOpen_ = false;                       // Home multiplayer overlay
    float mpOpenAt_ = 0.0f;                     // GetTime() when it opened (pop-in)
    // Player name (Settings) and the names learned for each seat.
    std::string nameText_;
    bool nameFocus_ = false;
    std::array<std::string, 3> aiNameText_;  // computer seat names being edited
    int aiNameFocus_ = -1;                  // which AI field owns the keys (-1 = none)
    std::vector<std::string> seatNames_;
    // Join screen / remote lobby state.
    std::string joinText_;
    bool joinFocus_ = false;
    bool kbShown_ = false;
    std::string joinStatus_;
    std::string joinHost_;
    int joinPort_ = 8081;
    float reconnectT_ = 0.0f;
    std::vector<int> remoteOccupied_;
    int remoteSeatCount_ = 0;
    bool remoteStarted_ = false;
    DiscoveryListener discovery_;
    bool discoveryOn_ = false;
    float joinRefreshT_ = 0.0f;
    std::vector<DiscoveredTable> joinTables_;
#ifdef PLATFORM_ANDROID
    std::vector<std::pair<std::string, std::string>> btDevices_;  // name, address
    float btRefreshT_ = 0.0f;
    bool notifAsked_ = false;
#endif
    bool verbose_ = false;
    bool quit_ = false;
    uint64_t seed_ = 0;

    px::HitMap hits_;

    // Keyboard/gamepad focus over the hit map.
    InputTracker input_;
    bool focusActive_ = false;  // ring shown (last input was keyboard/gamepad)
    int focusIndex_ = -1;       // index into the last drawn hit map
    std::string focusId_;       // the focused hit id (survives list changes)
    Scene focusScene_ = Scene::Home;

    // dragging a hand card along the hand re-arranges it; onto the table
    // discards it
    Card dragCard_{};
    bool dragMoved_ = false;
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
