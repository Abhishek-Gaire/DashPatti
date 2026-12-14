#include "card_art.hpp"

#include <cstdio>
#include <vector>

namespace dash::card_art {
namespace {

Texture2D g_faces[4][13];  // [suit][rank - 1]
Texture2D g_back{};
bool g_loaded = false;

const char* suitName(int suit) {
    switch (suit) {
        case S_Heart: return "hearts";
        case S_Diamond: return "diamonds";
        case S_Club: return "clubs";
        default: return "spades";
    }
}

std::string rankName(int rank) {
    if (rank == 10) return "10";  // the art uses "10", not the rank char 'T'
    return std::string(1, rankChar(rank));
}

std::string fileNameFor(const Card& c) {
    return std::string(suitName(c.suit)) + "_" + rankName(c.rank) + ".png";
}

// fopen-based probe, not raylib FileExists(): that is access()-based and
// cannot see inside the APK on Android, where raylib's fopen() shim opens
// assets directly (same pattern as i18n.cpp). With access() every candidate
// failed on Android and all cards silently fell back to procedural art.
bool fileExists(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

std::string findCardsDir(const std::string& assetDir) {
    std::vector<std::string> candidates;
    if (!assetDir.empty()) {
        candidates.push_back(assetDir + "/client_rl/assets/cards");
        candidates.push_back(assetDir + "/assets/cards");
    }
    candidates.push_back("client_rl/assets/cards");
    candidates.push_back("../client_rl/assets/cards");
    candidates.push_back("assets/cards");
    candidates.push_back("cards");
    for (const std::string& dir : candidates) {
        if (fileExists(dir + "/back.png")) return dir;
    }
    return "";
}

Texture2D load(const std::string& path) {
    if (!fileExists(path)) return Texture2D{};
    Texture2D tex = LoadTexture(path.c_str());
    if (tex.id != 0) SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    return tex;
}

void drawTexture(Texture2D tex, Rectangle dst, Color tint) {
    Rectangle src{0.0f, 0.0f, static_cast<float>(tex.width), static_cast<float>(tex.height)};
    DrawTexturePro(tex, src, dst, Vector2{0.0f, 0.0f}, 0.0f, tint);
}

}  // namespace

void init(const std::string& assetDir) {
    const std::string dir = findCardsDir(assetDir);
    if (dir.empty()) return;
    for (int suit = 0; suit < 4; ++suit) {
        for (int rank = 1; rank <= 13; ++rank) {
            Card c;
            c.suit = suit;
            c.rank = rank;
            g_faces[suit][rank - 1] = load(dir + "/" + fileNameFor(c));
        }
    }
    g_back = load(dir + "/back.png");
    g_loaded = g_back.id != 0;
    if (g_loaded) TraceLog(LOG_INFO, "Card art loaded from %s", dir.c_str());
}

void shutdown() {
    for (auto& suit : g_faces) {
        for (Texture2D& tex : suit) {
            if (tex.id != 0) UnloadTexture(tex);
            tex = Texture2D{};
        }
    }
    if (g_back.id != 0) UnloadTexture(g_back);
    g_back = Texture2D{};
    g_loaded = false;
}

bool ready() { return g_loaded; }

bool draw(const Card& c, Rectangle dst, Color tint) {
    if (c.suit < 0 || c.suit > 3 || c.rank < 1 || c.rank > 13) return false;
    Texture2D tex = g_faces[c.suit][c.rank - 1];
    if (tex.id == 0) return false;
    drawTexture(tex, dst, tint);
    return true;
}

bool drawBack(Rectangle dst, Color tint) {
    if (g_back.id == 0) return false;
    drawTexture(g_back, dst, tint);
    return true;
}

}  // namespace dash::card_art
