#include "i18n.hpp"

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "net/json_lite.hpp"
#include "text_atlas.hpp"

namespace dash::i18n {
namespace {

Lang g_lang = Lang::En;
std::map<std::string, std::string> g_en;
std::map<std::string, std::string> g_ne;
Font g_font;

bool fileExists(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

// Try a few places: the working directory, the client folder, ...
std::string findAsset(const std::string& assetDir, const std::string& name) {
    std::vector<std::string> candidates;
    if (!assetDir.empty()) {
        candidates.push_back(assetDir + "/" + name);
        candidates.push_back(assetDir + "/client_rl/" + name);
    }
    candidates.push_back(name);
    candidates.push_back("client_rl/" + name);
    candidates.push_back("../client_rl/" + name);
    // Android packaging puts asset files at the APK assets root (raylib's
    // fopen() reads them there), so also try the bare file name.
    const size_t slash = name.find_last_of('/');
    if (slash != std::string::npos) candidates.push_back(name.substr(slash + 1));
    for (const std::string& c : candidates) {
        if (fileExists(c)) return c;
    }
    return name;
}

void loadStrings(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::string text(static_cast<size_t>(size), '\0');
    size_t read = fread(&text[0], 1, static_cast<size_t>(size), f);
    text.resize(read);
    fclose(f);

    json::Value root = json::parse(text);
    for (const auto& kv : root.asObject()) {
        std::map<std::string, std::string>* target = nullptr;
        if (kv.first == "en") target = &g_en;
        else if (kv.first == "ne") target = &g_ne;
        if (!target) continue;
        for (const auto& entry : kv.second.asObject()) {
            (*target)[entry.first] = entry.second.asString();
        }
    }
}

std::size_t utf8Len(const std::string& s, std::size_t i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

// The atlas (10Mahra approach) is keyed by the shaped string itself and is
// only used for text containing Devanagari: pure Latin keeps the crisp
// stb/DejaVu path, while a Devanagari run inside an otherwise Latin string
// (the Home brand subtitle, footer, ...) still shapes correctly in either
// language.
bool hasDevanagari(const std::string& s) {
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t n = utf8Len(s, i);
        if (n == 3) {
            const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data() + i);
            const int cp = (p[0] & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63);
            if (cp >= 0x0900 && cp <= 0x097F) return true;
        }
        i += n;
    }
    return false;
}

bool useAtlas(const std::string& text) {
    return textAtlas().loaded() && hasDevanagari(text);
}

}  // namespace

void init(const std::string& assetDir) {
    loadStrings(findAsset(assetDir, "tools/strings.json"));
    loadStrings(findAsset(assetDir, "strings.json"));

    std::string fontPath = findAsset(assetDir, "assets/DejaVuSans.ttf");
    if (fileExists(fontPath)) {
        // Load ASCII plus the card suit symbols and the punctuation the
        // Home screen draws with the font (raylib loads ASCII only by
        // default, which would leave those as empty boxes).
        int codepoints[128 + 20] = {0};
        for (int i = 0; i < 128; ++i) codepoints[i] = i;
        codepoints[128] = 0x2660;  // black spade
        codepoints[129] = 0x2661;  // white spade
        codepoints[130] = 0x2662;  // white diamond
        codepoints[131] = 0x2663;  // black club
        codepoints[132] = 0x2664;  // white diamond
        codepoints[133] = 0x2665;  // black heart
        codepoints[134] = 0x2666;  // black diamond
        codepoints[135] = 0x2667;  // white club
        codepoints[136] = 0x00B7;  // middle dot ·
        codepoints[137] = 0x2014;  // em dash —
        codepoints[138] = 0x00A9;  // copyright ©
        codepoints[139] = 0x20A8;  // rupee sign ₨
        codepoints[140] = 0x2699;  // gear ⚙
        codepoints[141] = 0x00D7;  // multiplication sign ×
        codepoints[142] = 0x2190;  // leftwards arrow ←
        codepoints[143] = 0x21BA;  // anticlockwise open circle arrow ↺
        codepoints[144] = 0x2192;  // rightwards arrow →
        codepoints[145] = 0x2717;  // ballot X ✗
        codepoints[146] = 0x2212;  // minus sign −
        codepoints[147] = 0x2013;  // en dash –
        g_font = LoadFontEx(fontPath.c_str(), 96, codepoints, 148);
        SetTextureFilter(g_font.texture, TEXTURE_FILTER_BILINEAR);
    } else {
        g_font = GetFontDefault();
    }

    std::string atlasPath = findAsset(assetDir, "assets/text_atlas.png");
    if (fileExists(atlasPath)) textAtlas().setPath(atlasPath);
    textAtlas().load();
}

void shutdown() {
    textAtlas().unload();
}

void setLang(Lang lang) { g_lang = lang; }
Lang lang() { return g_lang; }
void toggleLang() { g_lang = (g_lang == Lang::En) ? Lang::Ne : Lang::En; }

const std::string& t(const std::string& key) {
    static const std::string kEmpty;
    if (g_lang == Lang::Ne) {
        auto it = g_ne.find(key);
        if (it != g_ne.end()) return it->second;
    }
    auto it = g_en.find(key);
    if (it != g_en.end()) return it->second;
    return kEmpty;
}

bool isKey(const std::string& text) {
    return g_en.find(text) != g_en.end();
}

Font font() { return g_font; }

// `x`/`baselineY` keep their historical meaning: the point DrawTextEx puts
// the top of the line. The atlas draw receives the same point, so English
// (font) and Nepali (atlas) text align identically at call sites.
void draw(const std::string& key, float x, float baselineY, int size, Color color) {
    const std::string& text = t(key);
    if (text.empty()) return;
    if (useAtlas(text)) {
        textAtlas().draw(g_font, text, Vector2{x, baselineY},
                         static_cast<float>(size), color);
        return;
    }
    DrawTextEx(g_font, text.c_str(), Vector2{x, baselineY}, static_cast<float>(size), 1.0f, color);
}

void drawRaw(const std::string& text, float x, float baselineY, int size, Color color) {
    if (text.empty()) return;
    if (useAtlas(text)) {
        textAtlas().draw(g_font, text, Vector2{x, baselineY},
                         static_cast<float>(size), color);
        return;
    }
    DrawTextEx(g_font, text.c_str(), Vector2{x, baselineY}, static_cast<float>(size), 1.0f, color);
}

float width(const std::string& key, int size) {
    return widthRaw(t(key), size);
}

float widthRaw(const std::string& text, int size) {
    if (text.empty()) return 0.0f;
    if (useAtlas(text)) {
        return textAtlas().measure(g_font, text, static_cast<float>(size));
    }
    return MeasureTextEx(g_font, text.c_str(), static_cast<float>(size), 1.0f).x;
}

}  // namespace dash::i18n
