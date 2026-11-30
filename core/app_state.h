#pragma once

#include "vec_math.h"

namespace retro {

enum class EnvMode {
    LOUNGE = 0,
    VOID = 1,
    PASSTHROUGH = 2,
};

struct AppState {
    EnvMode envMode = EnvMode::LOUNGE;
    bool seeThroughSupported = false;
    bool crtScanlines = false;

    // Virtual 4:3 CRT TV placement in world space (meters).
    Vec3 tvCenter = {0.0f, 0.05f, -2.2f};
    float tvWidth = 1.6f;
    float tvHeight = 1.2f;

    // Controller laser & hit state.
    bool controllerConnected = false;
    Ray controllerRay = {{0.2f, -0.3f, -0.3f}, {0.0f, 0.0f, -1.0f}};
    bool hitTv = false;
    Vec3 hitPoint = {0.0f, 0.0f, -2.2f};
    float hitU = 0.5f;
    float hitV = 0.5f;

    // Visual pulse timer (seconds) on touchpad click for M1/M3 hit feedback.
    float triggerPulse = 0.0f;
};

}  // namespace retro
