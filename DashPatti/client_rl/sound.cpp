#include "sound.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "raylib.h"
#include "sounds.hpp"

namespace dash::sound {
namespace {

std::map<std::string, Sound> g_sounds;
// Decoded bytes must outlive the raylib Sound/Music objects that point at them.
std::map<const char*, std::vector<unsigned char>> g_decoded;
Music g_music{};
bool g_musicReady = false;
bool g_available = false;
bool g_sfxEnabled = true;
bool g_musicEnabled = true;

std::vector<unsigned char> decodeBase64(const char* text) {
    static const char* alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int table[256];
    for (int i = 0; i < 256; ++i) table[i] = -1;
    for (int i = 0; i < 64; ++i) table[static_cast<unsigned char>(alphabet[i])] = i;

    std::vector<unsigned char> out;
    unsigned int acc = 0;
    int bits = 0;
    for (const char* p = text; *p && *p != '='; ++p) {
        const int v = table[static_cast<unsigned char>(*p)];
        if (v < 0) continue;  // ignore newlines / stray whitespace
        acc = (acc << 6) | static_cast<unsigned int>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<unsigned char>((acc >> bits) & 0xFFu));
            acc &= (1u << bits) - 1u;
        }
    }
    return out;
}

const std::vector<unsigned char>& decoded(const SoundData& asset) {
    auto it = g_decoded.find(asset.b64);
    if (it == g_decoded.end()) {
        it = g_decoded.emplace(asset.b64, decodeBase64(asset.b64)).first;
    }
    return it->second;
}

}  // namespace

void init() {
    if (g_available) return;
    InitAudioDevice();
    if (!IsAudioDeviceReady()) {
        // No audio device (headless box, no sound card): the game runs silently.
        g_available = false;
        return;
    }
    int count = 0;
    const SoundData* data = soundData(count);
    for (int i = 0; i < count; ++i) {
        const std::vector<unsigned char>& bytes = decoded(data[i]);
        const unsigned char* raw = bytes.data();
        const int size = static_cast<int>(bytes.size());
        if (std::strcmp(data[i].key, "music") == 0) {
            g_music = LoadMusicStreamFromMemory(data[i].ext, raw, size);
            g_musicReady = IsMusicValid(g_music);
            if (g_musicReady) g_music.looping = true;
            continue;
        }
        Wave wave = LoadWaveFromMemory(data[i].ext, raw, size);
        if (wave.data) {
            g_sounds[data[i].key] = LoadSoundFromWave(wave);
            UnloadWave(wave);
        }
    }
    g_available = true;
}

void shutdown() {
    if (!g_available) return;
    for (auto& kv : g_sounds) UnloadSound(kv.second);
    g_sounds.clear();
    if (g_musicReady) UnloadMusicStream(g_music);
    CloseAudioDevice();
    g_musicReady = false;
    g_decoded.clear();
    g_available = false;
}

bool available() { return g_available; }

void play(const std::string& key) {
    if (!g_available || !g_sfxEnabled) return;
    auto it = g_sounds.find(key);
    if (it == g_sounds.end()) return;
    PlaySound(it->second);
}

void playVariation(const char* prefix, int count) {
    if (count <= 0) return;
    static unsigned int state = 2463534242u;
    state = state * 1664525u + 1013904223u;
    const int variant = 1 + static_cast<int>((state >> 16) % static_cast<unsigned int>(count));
    play(std::string(prefix) + "_" + std::to_string(variant));
}

void setSfxEnabled(bool enabled) {
    // play() already gates effects; do not touch the master volume here, or
    // toggling SFX would also mute the music stream.
    g_sfxEnabled = enabled;
}

void setMusicEnabled(bool enabled) {
    g_musicEnabled = enabled;
    if (!g_available || !g_musicReady) return;
    if (enabled) {
        PlayMusicStream(g_music);
    } else {
        StopMusicStream(g_music);
    }
}

void update() {
    if (!g_available || !g_musicReady) return;
    if (g_musicEnabled) {
        UpdateMusicStream(g_music);
        if (!IsMusicStreamPlaying(g_music)) PlayMusicStream(g_music);
    }
}

}  // namespace dash::sound
