#pragma once

#include "vec_math.h"

namespace retro {

enum class EnvMode {
    LOUNGE = 0,
    NEON_BEDROOM = 1,
    VOID = 2,
    PASSTHROUGH = 3,
};

enum class ScreenMode {
    CRT_TV = 0,
    PROJECTOR = 1,
    NONE = 2,
};

struct AppState {
    EnvMode envMode = EnvMode::LOUNGE;
    ScreenMode screenMode = ScreenMode::CRT_TV;
    bool seeThroughSupported = false;
    bool crtScanlines = false;
    bool spatialAudio = true;

    // Virtual 4:3 CRT TV / Projector placement in world space (meters).
    Vec3 tvCenter = {0.0f, 0.05f, -2.2f};
    float tvWidth = 1.6f;
    float tvHeight = 1.2f;
    float tvScale = 1.0f;
    float tvYaw = 0.0f;
    float tvPitch = 0.0f;
    bool faceOnDrag = true;
    bool tvMoveMode = false;
    bool lightgunMode = false;
    bool lightgunCrosshair = true;
    int defaultProfileSlot = 1;
    int activeSaveSlot = 1;

    // World-space floating Dear ImGui menu quad.
    bool menuOpen = false;
    Vec3 menuCenter = {0.0f, 0.05f, -1.55f};
    float menuWidth = 1.2f;
    float menuHeight = 0.9f;
    float menuYaw = 0.0f;
    float menuPitch = 0.0f;
    bool hitMenu = false;
    Vec3 menuHitPoint = {0.0f, 0.05f, -1.55f};
    Vec3 menuHitNormal = {0.0f, 0.0f, 1.0f};
    float menuHitU = 0.5f;
    float menuHitV = 0.5f;

    // Controller laser & hit state.
    bool controllerConnected = false;
    Ray controllerRay = {{0.2f, -0.3f, -0.3f}, {0.0f, 0.0f, -1.0f}};
    bool hitTv = false;
    Vec3 hitPoint = {0.0f, 0.0f, -2.2f};
    Vec3 hitNormal = {0.0f, 0.0f, 1.0f};
    float hitU = 0.5f;
    float hitV = 0.5f;

    // Visual pulse timer (seconds) on touchpad click for M1/M3 hit feedback.
    float triggerPulse = 0.0f;
    bool grabbing = false;

    // 3D rotation handle hover state (active when menuOpen || tvMoveMode).
    bool hitYawHandle = false;
    bool hitPitchHandle = false;
    Vec3 handleHitPoint = {0.0f, 0.0f, -2.2f};
    Vec3 handleHitNormal = {0.0f, 0.0f, 1.0f};
};

}  // namespace retro
