#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "app_state.h"
#include "libretro_host.h"

namespace retro {

struct MenuRomItem {
    std::string label;
    std::string systemTag;
};

struct MenuActions {
    int loadRomIdx = -1;
    bool rescanRoms = false;
    int saveSlot = -1;
    int loadSlot = -1;
    int saveProfileSlot = -1;
    int loadProfileSlot = -1;
    int setDefaultProfileSlot = -1;
    bool resetGame = false;
    bool takeScreenshot = false;
    bool closeMenu = false;
    bool envModeChanged = false;
    bool recenterTv = false;
    std::string setOptKey;
    int setOptValIdx = -1;
    bool saveCoreDefaults = false;
    bool saveGameOverride = false;
    bool clearGameOverride = false;
    int setPortIdx = -1;
    unsigned setPortDeviceId = 0;
};

class VrMenu {
public:
    static constexpr int kWidth = 800;
    static constexpr int kHeight = 600;

    VrMenu() = default;
    ~VrMenu();

    VrMenu(const VrMenu&) = delete;
    VrMenu& operator=(const VrMenu&) = delete;

    bool init();
    void destroy();

    void setStatus(const std::string& msg);
    void showToast(const std::string& msg, float durationSec = 2.6f);
    bool hasActiveToast() const;
    void renderToastToTexture(float dt);

    MenuActions renderToTexture(
        AppState& state,
        const std::vector<MenuRomItem>& roms,
        int activeRomIdx,
        const std::vector<CoreOption>& coreOptions,
        const std::vector<ControllerDeviceOption>& port0Devices,
        unsigned port0Selected,
        const std::vector<ControllerDeviceOption>& port1Devices,
        unsigned port1Selected,
        uint32_t gamepadMask,
        bool pointerActive,
        float pointerU,
        float pointerV,
        bool pointerDown,
        bool isGrabbing,
        float scrollDeltaY,
        float dt);

    unsigned int textureId() const { return tex_; }

private:
    bool initialized_ = false;
    unsigned int fbo_ = 0;
    unsigned int tex_ = 0;

    std::string statusMsg_ = "Ready";
    float statusTimer_ = 0.0f;

    mutable std::mutex toastMutex_;
    std::string toastMsg_;
    float toastTimer_ = 0.0f;
};

}  // namespace retro
