#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "app_state.h"
#include "libretro_host.h"
#include "scene_renderer.h"
#include "vec_math.h"
#include "vr_menu.h"

namespace retro {

struct WandInput {
    bool connected = false;
    Vec3 origin = {0.2f, -0.3f, -0.3f};
    Vec3 dir = {0.0f, 0.0f, -1.0f};
    bool appButtonDown = false;
    bool clickDown = false;
    bool clickHeld = false;
    bool touching = false;
    float touchX = 0.5f;
    float touchY = 0.5f;
};

struct SpatialAudioTarget {
    bool enabled = false;
    float roomWet = 0.0f;
    float spkL[3] = {-0.72f, 0.0f, -2.2f};
    float spkR[3] = {0.72f, 0.0f, -2.2f};
};

struct PlatformCallbacks {
    std::function<void(const int16_t* samples, size_t frames, double sampleRate)> pushAudio;
    std::function<void()> clearAudio;
    std::function<void(const SpatialAudioTarget&)> setSpatialAudio;
    std::function<void(EnvMode)> setSeeThroughMode;
};

class AppController {
public:
    AppController(std::string nativeLibDir,
                  std::string dataRootDir,
                  bool seeThroughSupported,
                  PlatformCallbacks callbacks);
    ~AppController();

    AppController(const AppController&) = delete;
    AppController& operator=(const AppController&) = delete;

    bool initGl();
    void destroy();
    void onResume();
    void onPause();

    void setGamepadMask(uint32_t mask);
    void showToast(const std::string& msg);
    void rescanRoms(bool autoLoadIfNone = true);

    void updateFrame(const Mat4& headFromStart, const WandInput& wand);
    void clearFrame();
    void renderEye(const Mat4& viewProj, const Mat4& eyeProjView, bool drawToast);
    void renderToastOnly(const Mat4& eyeProjView);

    bool consumePendingScreenshot();
    void saveScreenshotRgba(const uint8_t* rgba, int w, int h);

    bool hasActiveToast() const { return !state_.menuOpen && vrMenu_.hasActiveToast(); }
    const AppState& state() const { return state_; }

private:
    struct RomEntry {
        std::string romPath;
        std::string fileName;
        std::string systemTag;
        std::string coreSoName;
    };

    enum class GrabTarget { NONE, MENU, TV, TV_YAW, TV_PITCH };

    void scanRoms();
    void loadRomIndex(size_t idx);
    void autoSelectLightgun(const RomEntry& entry);
    void updateLightgun(uint32_t gpMask, const WandInput& wand);
    void handleMenuActions(const MenuActions& actions);
    void updateWand(const Mat4& headFromStart,
                    const WandInput& wand,
                    bool& outPointerDown,
                    float& outScrollDeltaY);

    std::string nativeLibDir_;
    std::string dataRootDir_;
    PlatformCallbacks callbacks_;

    SceneRenderer renderer_;
    VrMenu vrMenu_;
    AppState state_;
    LibretroHost libretro_;

    std::vector<RomEntry> roms_;
    std::vector<MenuRomItem> menuRoms_;
    size_t currentRomIdx_ = 0;

    std::atomic<uint32_t> gamepadMask_{0};
    uint32_t prevGpMask_ = 0;
    bool prevMenuComboHeld_ = false;
    bool appPaused_ = false;
    bool wasMenuPaused_ = false;
    bool wandStatusInit_ = false;
    bool pendingScreenshot_ = false;

    GrabTarget grabTarget_ = GrabTarget::NONE;
    float grabDistance_ = 2.0f;
    Vec3 grabOffset_{0.0f, 0.0f, 0.0f};
    float grabStartYaw_ = 0.0f;
    float grabStartPitch_ = 0.0f;
    Vec3 grabStartRayDir_{0.0f, 0.0f, -1.0f};
    bool prevTouchValid_ = false;
    float prevTouchX_ = 0.0f;
    float prevTouchY_ = 0.0f;
    bool prevScrollValid_ = false;
    float prevScrollY_ = 0.0f;

    std::vector<uint8_t> frameUploadBuf_;
    int frameW_ = 0;
    int frameH_ = 0;

    std::chrono::steady_clock::time_point startTime_;
    std::chrono::steady_clock::time_point lastFrameTime_;
    float totalTime_ = 0.0f;
};

}  // namespace retro
