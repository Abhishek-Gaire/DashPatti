#pragma once
#include <cmath>

namespace dash::anim {

inline float easeOut(float t) { return 1.0f - std::pow(1.0f - t, 3.0f); }
inline float easeInOut(float t) {
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
}

// A tiny value tween used for the deal, draw, discard and declaration show.
struct Tween {
    float from = 0.0f;
    float to = 0.0f;
    float duration = 0.35f;
    float elapsed = 0.0f;
    bool active = false;

    void start(float a, float b, float dur) {
        from = a;
        to = b;
        duration = dur > 0.0f ? dur : 0.01f;
        elapsed = 0.0f;
        active = true;
    }
    void update(float dt) {
        if (!active) return;
        elapsed += dt;
        if (elapsed >= duration) {
            elapsed = duration;
            active = false;
        }
    }
    float value() const {
        if (!active && elapsed <= 0.0f) return to;
        float t = duration > 0.0f ? elapsed / duration : 1.0f;
        if (t > 1.0f) t = 1.0f;
        return from + (to - from) * easeOut(t);
    }
    float progress() const {
        if (duration <= 0.0f) return 1.0f;
        float t = elapsed / duration;
        return t > 1.0f ? 1.0f : t;
    }
    bool done() const { return !active && elapsed >= duration; }
};

}  // namespace dash::anim
