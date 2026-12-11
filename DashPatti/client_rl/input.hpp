#pragma once
// client_rl/input.hpp - keyboard/gamepad -> discrete UI actions (10 Mahra #6).
//
// The mouse path is untouched: this only feeds the focus navigation.  Keys
// and gamepad buttons are edge-detected; the left stick repeats while held.

#include <algorithm>
#include <vector>

#include "raylib.h"

namespace dash {

struct UiInput {
    bool up = false, down = false, left = false, right = false;
    bool confirm = false, cancel = false;
    bool prev = false, next = false;  // shoulder buttons / Q,E

    bool anyDirection() const { return up || down || left || right; }
};

// One instance per app; poll(dt, keys) once per frame with the keys raylib
// queued this frame (App drains GetKeyPressed into the list).
class InputTracker {
public:
    UiInput poll(float dt, const std::vector<int>& keys) {
        UiInput in;
        auto key = [&keys](int k) {
            return std::find(keys.begin(), keys.end(), k) != keys.end();
        };
        in.up = key(KEY_UP) || key(KEY_W);
        in.down = key(KEY_DOWN) || key(KEY_S);
        in.left = key(KEY_LEFT) || key(KEY_A);
        in.right = key(KEY_RIGHT) || key(KEY_D);
        in.confirm = key(KEY_ENTER) || key(KEY_KP_ENTER) || key(KEY_SPACE);
        in.cancel = key(KEY_ESCAPE) || key(KEY_BACKSPACE);
        in.prev = key(KEY_Q) || key(KEY_LEFT_BRACKET);
        in.next = key(KEY_E) || key(KEY_RIGHT_BRACKET);
        if (IsGamepadAvailable(0)) {
            in.up = in.up || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_UP);
            in.down = in.down || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_DOWN);
            in.left = in.left || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_LEFT);
            in.right = in.right || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_RIGHT);
            in.confirm = in.confirm || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
            in.cancel = in.cancel || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
            in.prev = in.prev || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_TRIGGER_1);
            in.next = in.next || IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_TRIGGER_1);
        }

        // Left stick: one step on a new direction, then hold-to-repeat.
        int dx = 0, dy = 0;
        if (IsGamepadAvailable(0)) {
            const float ax = GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_X);
            const float ay = GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_Y);
            if (ax > 0.5f) dx = 1;
            else if (ax < -0.5f) dx = -1;
            if (ay > 0.5f) dy = 1;
            else if (ay < -0.5f) dy = -1;
        }
        // Encode the four directions: 1 right, -1 left, 2 down, -2 up.
        const int dir = dx != 0 ? dx : dy * 2;
        if (dir == 0) {
            axisDir_ = 0;
            repeatT_ = 0.0f;
        } else {
            bool fire = false;
            if (dir != axisDir_) {
                axisDir_ = dir;
                repeatT_ = kFirstRepeat;
                fire = true;
            } else {
                repeatT_ -= dt;
                if (repeatT_ <= 0.0f) {
                    repeatT_ = kRepeat;
                    fire = true;
                }
            }
            if (fire) {
                if (dir == 1) in.right = true;
                else if (dir == -1) in.left = true;
                else if (dir == 2) in.down = true;
                else in.up = true;
            }
        }
        return in;
    }

private:
    static constexpr float kFirstRepeat = 0.35f;
    static constexpr float kRepeat = 0.12f;
    int axisDir_ = 0;
    float repeatT_ = 0.0f;
};

}  // namespace dash
