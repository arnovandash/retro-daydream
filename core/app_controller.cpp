#include "app_controller.h"

#include <dirent.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#ifdef __ANDROID__
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RetroDaydream", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RetroDaydream", __VA_ARGS__)
#else
#define LOGI(...) do { std::fprintf(stderr, __VA_ARGS__); std::fprintf(stderr, "\n"); } while (0)
#define LOGE(...) do { std::fprintf(stderr, __VA_ARGS__); std::fprintf(stderr, "\n"); } while (0)
#endif

#include "room_profile.h"
#include "screenshot.h"

namespace retro {

namespace {

constexpr uint32_t kMenuComboMask = (1u << 3) | (1u << 10) | (1u << 11);  // Start + L1 + R1

bool hasExt(const std::string& path, const std::vector<std::string>& exts) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const auto& e : exts) {
        if (ext == e) return true;
    }
    return false;
}

void scanFolder(const std::string& dir,
                const std::vector<std::string>& exts,
                const std::string& systemTag,
                const std::string& coreSoName,
                std::vector<std::string>& outNames,
                std::vector<std::string>& outPaths) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> found;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (ent->d_name[0] == '.') continue;
        std::string name(ent->d_name);
        if (hasExt(name, exts)) {
            found.push_back(name);
        }
    }
    closedir(d);
    std::sort(found.begin(), found.end());
    for (const auto& name : found) {
        outNames.push_back(name);
        outPaths.push_back(dir + "/" + name);
    }
    (void)systemTag;
    (void)coreSoName;
}

}  // namespace

AppController::AppController(std::string nativeLibDir,
                             std::string dataRootDir,
                             bool seeThroughSupported,
                             PlatformCallbacks callbacks)
    : nativeLibDir_(std::move(nativeLibDir)),
      dataRootDir_(std::move(dataRootDir)),
      callbacks_(std::move(callbacks)),
      startTime_(std::chrono::steady_clock::now()),
      lastFrameTime_(startTime_) {
    state_.seeThroughSupported = seeThroughSupported;
    LOGI("RetroDaydreamApp created (seeThroughSupported=%d, libDir=%s)",
         state_.seeThroughSupported ? 1 : 0, nativeLibDir_.c_str());

    libretro_.setDirectories(dataRootDir_ + "/bios", dataRootDir_ + "/saves");
    libretro_.setStatesDirectory(dataRootDir_ + "/states");
    libretro_.setConfigDirectory(dataRootDir_ + "/config");
    libretro_.setAudioCallback([this](const int16_t* samples, size_t frames, double rate) {
        if (callbacks_.pushAudio) {
            callbacks_.pushAudio(samples, frames, rate);
        }
    });

    state_.defaultProfileSlot = loadDefaultProfileSlot(dataRootDir_ + "/profiles");
    std::string defPath = dataRootDir_ + "/profiles/profile_" +
                          std::to_string(state_.defaultProfileSlot) + ".cfg";
    if (loadRoomProfile(defPath, state_)) {
        LOGI("Auto-loaded default room profile P%d", state_.defaultProfileSlot);
    }

    scanRoms();
    state_.menuOpen = true;
    if (roms_.empty()) {
        LOGI("No ROMs found in %s/roms/*", dataRootDir_.c_str());
    }
}

AppController::~AppController() {
    destroy();
}

bool AppController::initGl() {
    bool ok = true;
    if (!renderer_.init()) {
        LOGE("SceneRenderer::init failed!");
        ok = false;
    }
    if (!vrMenu_.init()) {
        LOGE("VrMenu::init failed!");
        ok = false;
    }
    if (callbacks_.setSeeThroughMode) {
        callbacks_.setSeeThroughMode(state_.envMode);
    }
    return ok;
}

void AppController::destroy() {
    libretro_.unload();
    vrMenu_.destroy();
}

void AppController::onResume() {
    appPaused_ = false;
    libretro_.setPaused(appPaused_ || state_.menuOpen);
    if (callbacks_.setSeeThroughMode) {
        callbacks_.setSeeThroughMode(state_.envMode);
    }
}

void AppController::onPause() {
    appPaused_ = true;
    libretro_.setPaused(true);
    if (callbacks_.clearAudio) {
        callbacks_.clearAudio();
    }
}

void AppController::setGamepadMask(uint32_t mask) {
    gamepadMask_.store(mask, std::memory_order_relaxed);
}

void AppController::showToast(const std::string& msg) {
    vrMenu_.showToast(msg);
}

void AppController::rescanRoms(bool autoLoadIfNone) {
    (void)autoLoadIfNone;
    scanRoms();
}

void AppController::updateFrame(const Mat4& headFromStart, const WandInput& wand) {
    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - lastFrameTime_).count();
    totalTime_ = std::chrono::duration<float>(now - startTime_).count();
    lastFrameTime_ = now;
    if (state_.triggerPulse > 0.0f) {
        state_.triggerPulse = std::max(0.0f, state_.triggerPulse - dt);
    }

    if (callbacks_.setSpatialAudio) {
        Vec3 tvRight, tvUp, tvNorm;
        quadBasis(state_.tvYaw, state_.tvPitch, tvRight, tvUp, tvNorm);
        float halfSpk = state_.tvWidth * state_.tvScale * 0.45f;
        Vec3 spkLWorld = state_.tvCenter - tvRight * halfSpk;
        Vec3 spkRWorld = state_.tvCenter + tvRight * halfSpk;
        auto toHead = [&](const Vec3& p, float out[3]) {
            out[0] = headFromStart.m[0] * p.x + headFromStart.m[4] * p.y + headFromStart.m[8] * p.z + headFromStart.m[12];
            out[1] = headFromStart.m[1] * p.x + headFromStart.m[5] * p.y + headFromStart.m[9] * p.z + headFromStart.m[13];
            out[2] = headFromStart.m[2] * p.x + headFromStart.m[6] * p.y + headFromStart.m[10] * p.z + headFromStart.m[14];
        };
        SpatialAudioTarget sp;
        sp.enabled = state_.spatialAudio;
        sp.roomWet = (state_.envMode == EnvMode::VOID) ? 0.0f : 0.13f;
        toHead(spkLWorld, sp.spkL);
        toHead(spkRWorld, sp.spkR);
        callbacks_.setSpatialAudio(sp);
    }

    if (libretro_.consumeVideoFrame(frameUploadBuf_, frameW_, frameH_)) {
        renderer_.updateVideoFrame(frameUploadBuf_.data(), frameW_, frameH_);
    }

    uint32_t gpMask = gamepadMask_.load(std::memory_order_relaxed);
    bool selectHeld = (gpMask & (1u << 2)) != 0;
    uint32_t prevMask = prevGpMask_;
    prevGpMask_ = gpMask;

    auto chordPressed = [&](int bit) -> bool {
        uint32_t m = (1u << bit);
        return selectHeld && ((gpMask & m) != 0) && ((prevMask & m) == 0);
    };

    bool legacyComboHeld = (gpMask & kMenuComboMask) == kMenuComboMask;
    bool legacyComboEdge = legacyComboHeld && !prevMenuComboHeld_;
    prevMenuComboHeld_ = legacyComboHeld;

    if (chordPressed(3) || legacyComboEdge) {  // Start + Select (or L1+R1+Start)
        state_.menuOpen = !state_.menuOpen;
        LOGI("Menu toggled via gamepad -> %d", state_.menuOpen ? 1 : 0);
    }

    if (!state_.menuOpen) {
        if (chordPressed(4)) {  // Select + D-Pad Up = Screenshot
            pendingScreenshot_ = true;
        }
        if (chordPressed(10)) {  // Select + L1 = Quickload
            bool ok = libretro_.loadState(state_.activeSaveSlot);
            vrMenu_.showToast(ok ? ("Loaded State Slot " + std::to_string(state_.activeSaveSlot))
                                 : ("No State in Slot " + std::to_string(state_.activeSaveSlot)));
        }
        if (chordPressed(11)) {  // Select + R1 = Save State
            bool ok = libretro_.saveState(state_.activeSaveSlot);
            vrMenu_.showToast(ok ? ("Saved State Slot " + std::to_string(state_.activeSaveSlot))
                                 : ("Save Failed (Slot " + std::to_string(state_.activeSaveSlot) + ")"));
        }
        if (chordPressed(6)) {  // Select + D-Pad Left = Prev Save Slot
            state_.activeSaveSlot = (state_.activeSaveSlot == 1) ? 5 : (state_.activeSaveSlot - 1);
            vrMenu_.showToast("Save Slot: " + std::to_string(state_.activeSaveSlot));
        }
        if (chordPressed(7)) {  // Select + D-Pad Right = Next Save Slot
            state_.activeSaveSlot = (state_.activeSaveSlot == 5) ? 1 : (state_.activeSaveSlot + 1);
            vrMenu_.showToast("Save Slot: " + std::to_string(state_.activeSaveSlot));
        }
    }

    bool pointerDown = false;
    float scrollDeltaY = 0.0f;
    updateWand(headFromStart, wand, pointerDown, scrollDeltaY);

    if (state_.menuOpen) {
        if (!wasMenuPaused_) {
            if (callbacks_.clearAudio) {
                callbacks_.clearAudio();
            }
            wasMenuPaused_ = true;
        }
        libretro_.setPaused(true);
        libretro_.setJoypadMask(0);
        auto coreOpts = libretro_.getCoreOptions();
        auto p0Devs = libretro_.getPortDevices(0);
        auto p1Devs = libretro_.getPortDevices(1);
        auto actions = vrMenu_.renderToTexture(
            state_,
            menuRoms_,
            roms_.empty() ? -1 : static_cast<int>(currentRomIdx_),
            coreOpts,
            p0Devs,
            libretro_.getSelectedPortDevice(0),
            p1Devs,
            libretro_.getSelectedPortDevice(1),
            gpMask,
            state_.controllerConnected && state_.hitMenu,
            state_.menuHitU,
            state_.menuHitV,
            pointerDown,
            state_.grabbing,
            scrollDeltaY,
            dt);
        handleMenuActions(actions);
    } else {
        wasMenuPaused_ = false;
        libretro_.setPaused(appPaused_);
        constexpr uint32_t kHotkeySecondaryMask =
            (1u << 3) | (1u << 4) | (1u << 6) | (1u << 7) | (1u << 10) | (1u << 11);
        uint32_t gameMask = selectHeld ? (gpMask & ~kHotkeySecondaryMask) : gpMask;
        libretro_.setJoypadMask(gameMask);
        updateLightgun(gameMask, wand);
    }

    if (hasActiveToast()) {
        vrMenu_.renderToastToTexture(dt);
    }
}

void AppController::clearFrame() {
    renderer_.clearFrame(state_.envMode);
}

void AppController::renderEye(const Mat4& viewProj, const Mat4& eyeProjView, bool drawToast) {
    renderer_.renderEye(viewProj, state_, totalTime_);
    if (state_.menuOpen) {
        renderer_.renderMenuQuad(viewProj, state_, vrMenu_.textureId());
    } else if (drawToast) {
        renderer_.renderToastQuad(eyeProjView, vrMenu_.textureId());
    }
}

void AppController::renderToastOnly(const Mat4& eyeProjView) {
    renderer_.renderToastQuad(eyeProjView, vrMenu_.textureId());
}

bool AppController::consumePendingScreenshot() {
    bool v = pendingScreenshot_;
    pendingScreenshot_ = false;
    return v;
}

void AppController::saveScreenshotRgba(const uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count();
    std::string path = dataRootDir_ + "/screenshots/shot_" + std::to_string(ms) + ".png";
    bool ok = saveRgbaPng(path, rgba, w, h, true);
    if (ok) {
        LOGI("Saved screenshot: %s (%dx%d)", path.c_str(), w, h);
        vrMenu_.setStatus("Screenshot Saved");
        vrMenu_.showToast("Screenshot Saved");
    } else {
        LOGE("Failed to save screenshot: %s", path.c_str());
        vrMenu_.setStatus("Screenshot Failed");
        vrMenu_.showToast("Screenshot Failed");
    }
}

void AppController::scanRoms() {
    roms_.clear();
    menuRoms_.clear();
    struct FolderSpec {
        const char* subDir;
        std::vector<std::string> exts;
        const char* tag;
        const char* coreSo;
    };
    const FolderSpec specs[] = {
        {"/roms/snes", {".zip", ".sfc", ".smc"}, "SNES", "libretro_snes9x.so"},
        {"/roms/genesis", {".zip", ".md", ".gen", ".bin"}, "GEN", "libretro_genesis_plus_gx.so"},
        {"/roms/segacd", {".chd", ".cue", ".m3u"}, "SCD", "libretro_genesis_plus_gx.so"},
        {"/roms/nes", {".zip", ".nes"}, "NES", "libretro_fceumm.so"},
        {"/roms/ps1", {".chd", ".cue", ".m3u"}, "PS1", "libretro_pcsx_rearmed.so"},
        {"/roms/ps1_lightgun", {".chd", ".cue", ".m3u"}, "PS1-LG", "libretro_pcsx_rearmed.so"},
    };
    for (const auto& s : specs) {
        std::vector<std::string> names, paths;
        scanFolder(dataRootDir_ + s.subDir, s.exts, s.tag, s.coreSo, names, paths);
        for (size_t i = 0; i < names.size(); ++i) {
            roms_.push_back({paths[i], names[i], s.tag, s.coreSo});
        }
    }
    for (const auto& r : roms_) {
        menuRoms_.push_back({r.fileName, r.systemTag});
    }
    LOGI("Scanned %zu ROM(s)", roms_.size());
}

void AppController::loadRomIndex(size_t idx) {
    if (roms_.empty()) return;
    currentRomIdx_ = idx % roms_.size();
    const auto& entry = roms_[currentRomIdx_];
    std::string corePath = nativeLibDir_ + "/" + entry.coreSoName;
    if (callbacks_.clearAudio) {
        callbacks_.clearAudio();
    }
    if (libretro_.loadGame(corePath, entry.romPath)) {
        autoSelectLightgun(entry);
        vrMenu_.setStatus("Loaded " + entry.fileName);
    } else {
        state_.lightgunMode = false;
        vrMenu_.setStatus("Failed: " + entry.fileName);
        LOGE("Failed to load ROM %s with %s", entry.romPath.c_str(), corePath.c_str());
    }
}

void AppController::autoSelectLightgun(const RomEntry& entry) {
    auto findBySubstring = [](const std::vector<ControllerDeviceOption>& devs,
                              const char* needle,
                              unsigned& outId) -> bool {
        for (const auto& d : devs) {
            std::string lower = d.desc;
            for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lower.find(needle) != std::string::npos) {
                outId = d.id;
                return true;
            }
        }
        return false;
    };

    state_.lightgunMode = false;
    if (entry.systemTag == "PS1-LG") {
        bool isDieHard = (entry.fileName.find("Die Hard") != std::string::npos);
        bool isHornedOwl = (entry.fileName.find("Horned Owl") != std::string::npos);
        if (isDieHard) {
            auto devs1 = libretro_.getPortDevices(1);
            unsigned id = 0;
            if (findBySubstring(devs1, "justifier", id) || findBySubstring(devs1, "konami", id)) {
                libretro_.setPortDevice(1, id);
                state_.lightgunMode = true;
            }
        } else {
            auto devs0 = libretro_.getPortDevices(0);
            unsigned id = 0;
            if (isHornedOwl && (findBySubstring(devs0, "justifier", id) || findBySubstring(devs0, "konami", id))) {
                libretro_.setPortDevice(0, id);
                state_.lightgunMode = true;
            } else if (findBySubstring(devs0, "guncon", id) ||
                       findBySubstring(devs0, "justifier", id) ||
                       findBySubstring(devs0, "konami", id)) {
                libretro_.setPortDevice(0, id);
                state_.lightgunMode = true;
            }
        }
    } else if (entry.systemTag == "SCD") {
        if (entry.fileName.find("Mad Dog") != std::string::npos ||
            entry.fileName.find("Johnny Rock") != std::string::npos) {
            auto devs0 = libretro_.getPortDevices(0);
            unsigned p0Id = 0;
            if (findBySubstring(devs0, "md joypad 3 button", p0Id) ||
                findBySubstring(devs0, "3 button", p0Id)) {
                libretro_.setPortDevice(0, p0Id);
            }
            auto devs1 = libretro_.getPortDevices(1);
            unsigned id = 0;
            if (findBySubstring(devs1, "justifier", id)) {
                libretro_.setPortDevice(1, id);
                state_.lightgunMode = true;
            }
        }
    }
}

void AppController::updateLightgun(uint32_t gpMask, const WandInput& wand) {
    if (!state_.lightgunMode || state_.tvMoveMode) return;

    LightgunState lg{};
    lg.offscreen = !state_.hitTv;

    if (state_.hitTv) {
        float u = state_.hitU;
        float v = state_.hitV;
        // Compensate for the CRT barrel warp in kCrtFragSrc so aim matches visible pixels.
        if (state_.screenMode == ScreenMode::CRT_TV) {
            float cx = u * 2.0f - 1.0f;
            float cy = v * 2.0f - 1.0f;
            float r2 = cx * cx + cy * cy;
            float warp = 1.0f + 0.045f * r2;
            u = std::clamp(cx * warp * 0.5f + 0.5f, 0.0f, 1.0f);
            v = std::clamp(cy * warp * 0.5f + 0.5f, 0.0f, 1.0f);
        }
        lg.screenX = static_cast<int16_t>(std::clamp((u * 2.0f - 1.0f) * 32767.0f, -32767.0f, 32767.0f));
        lg.screenY = static_cast<int16_t>(std::clamp((v * 2.0f - 1.0f) * 32767.0f, -32767.0f, 32767.0f));
    }

    if (state_.controllerConnected && wand.clickHeld) {
        if (wand.touching) {
            if (wand.touchY < 0.22f) {
                lg.start = true;
            } else if (wand.touchY > 0.78f) {
                lg.reload = true;
                lg.auxA = true;
            } else if (wand.touchX < 0.22f) {
                lg.auxA = true;
            } else if (wand.touchX > 0.78f) {
                lg.auxB = true;
            } else {
                lg.trigger = true;
                if (lg.offscreen) lg.reload = true;
            }
        } else {
            lg.trigger = true;
            if (lg.offscreen) lg.reload = true;
        }
    }

    // Also allow Xbox gamepad buttons alongside wand aiming.
    if (gpMask & (1u << 2)) lg.select = true;
    if (gpMask & (1u << 3)) lg.start = true;
    if (gpMask & ((1u << 0) | (1u << 10))) {
        lg.auxA = true;
        lg.reload = true;
    }
    if (gpMask & ((1u << 1) | (1u << 11))) lg.auxB = true;
    if (gpMask & (1u << 13)) {  // R2 = trigger / menu select
        lg.trigger = true;
        if (lg.offscreen) lg.reload = true;
    }

    libretro_.setLightgunState(lg);
}

void AppController::handleMenuActions(const MenuActions& actions) {
    if (actions.rescanRoms) {
        scanRoms();
        vrMenu_.setStatus("Found " + std::to_string(roms_.size()) + " ROM(s)");
    }
    if (actions.loadRomIdx >= 0 && actions.loadRomIdx < static_cast<int>(roms_.size())) {
        loadRomIndex(static_cast<size_t>(actions.loadRomIdx));
    }
    if (actions.saveSlot > 0) {
        state_.activeSaveSlot = actions.saveSlot;
        bool ok = libretro_.saveState(actions.saveSlot);
        std::string msg = ok ? ("Saved State Slot " + std::to_string(actions.saveSlot))
                             : ("Save Failed (Slot " + std::to_string(actions.saveSlot) + ")");
        vrMenu_.setStatus(msg);
        vrMenu_.showToast(msg);
    }
    if (actions.loadSlot > 0) {
        state_.activeSaveSlot = actions.loadSlot;
        bool ok = libretro_.loadState(actions.loadSlot);
        std::string msg = ok ? ("Loaded State Slot " + std::to_string(actions.loadSlot))
                             : ("No State in Slot " + std::to_string(actions.loadSlot));
        vrMenu_.setStatus(msg);
        vrMenu_.showToast(msg);
    }
    if (actions.takeScreenshot) {
        pendingScreenshot_ = true;
    }
    if (actions.resetGame) {
        libretro_.resetGame();
        vrMenu_.setStatus("Game reset");
    }
    if (actions.envModeChanged && callbacks_.setSeeThroughMode) {
        callbacks_.setSeeThroughMode(state_.envMode);
    }
    if (actions.recenterTv) {
        state_.tvCenter = {0.0f, 0.05f, -2.2f};
        state_.tvScale = 1.0f;
        state_.tvYaw = 0.0f;
        state_.tvPitch = 0.0f;
        vrMenu_.setStatus("TV position reset");
    }
    if (actions.saveProfileSlot > 0) {
        std::string path = dataRootDir_ + "/profiles/profile_" +
                           std::to_string(actions.saveProfileSlot) + ".cfg";
        bool ok = saveRoomProfile(path, state_);
        vrMenu_.setStatus(ok ? ("Saved Profile P" + std::to_string(actions.saveProfileSlot))
                             : ("Profile save failed"));
    }
    if (actions.loadProfileSlot > 0) {
        std::string path = dataRootDir_ + "/profiles/profile_" +
                           std::to_string(actions.loadProfileSlot) + ".cfg";
        bool ok = loadRoomProfile(path, state_);
        if (ok && callbacks_.setSeeThroughMode) {
            callbacks_.setSeeThroughMode(state_.envMode);
        }
        vrMenu_.setStatus(ok ? ("Loaded Profile P" + std::to_string(actions.loadProfileSlot))
                             : ("No Profile P" + std::to_string(actions.loadProfileSlot)));
    }
    if (actions.setDefaultProfileSlot > 0) {
        bool ok = saveDefaultProfileSlot(dataRootDir_ + "/profiles",
                                         actions.setDefaultProfileSlot);
        vrMenu_.setStatus(ok ? ("Default set to P" + std::to_string(actions.setDefaultProfileSlot))
                             : ("Failed to set default"));
    }
    if (!actions.setOptKey.empty() && actions.setOptValIdx >= 0) {
        libretro_.setCoreOption(actions.setOptKey, actions.setOptValIdx);
    }
    if (actions.saveCoreDefaults) {
        bool ok = libretro_.saveCoreOptionsGlobal();
        vrMenu_.setStatus(ok ? "Saved global core defaults" : "Failed saving core defaults");
    }
    if (actions.saveGameOverride) {
        bool ok = libretro_.saveCoreOptionsGame();
        vrMenu_.setStatus(ok ? "Saved game option override" : "Failed saving game override");
    }
    if (actions.clearGameOverride) {
        bool ok = libretro_.clearCoreOptionsGame();
        vrMenu_.setStatus(ok ? "Cleared game override" : "No game override to clear");
    }
    if (actions.setPortIdx >= 0) {
        libretro_.setPortDevice(static_cast<unsigned>(actions.setPortIdx),
                                actions.setPortDeviceId);
        state_.lightgunMode = libretro_.isAnyPortLightgun();
        vrMenu_.setStatus("Port " + std::to_string(actions.setPortIdx + 1) +
                          (state_.lightgunMode ? " -> Lightgun" : " -> Gamepad"));
    }
    if (actions.closeMenu) {
        state_.menuOpen = false;
    }
}

void AppController::updateWand(const Mat4& headFromStart,
                               const WandInput& wand,
                               bool& outPointerDown,
                               float& outScrollDeltaY) {
    outPointerDown = false;
    outScrollDeltaY = 0.0f;

    if (wandStatusInit_ && wand.connected != state_.controllerConnected) {
        vrMenu_.showToast(wand.connected ? "Daydream Wand Connected" : "Daydream Wand Disconnected");
    }
    wandStatusInit_ = true;
    state_.controllerConnected = wand.connected;

    if (!state_.controllerConnected) {
        grabTarget_ = GrabTarget::NONE;
        state_.grabbing = false;
        state_.hitMenu = false;
        state_.hitTv = false;
        state_.hitYawHandle = false;
        state_.hitPitchHandle = false;
        prevTouchValid_ = false;
        prevScrollValid_ = false;
        return;
    }

    if (wand.appButtonDown) {
        state_.menuOpen = !state_.menuOpen;
        if (!state_.menuOpen && grabTarget_ == GrabTarget::MENU) {
            grabTarget_ = GrabTarget::NONE;
            state_.grabbing = false;
        }
        LOGI("Menu toggled via App button -> %d", state_.menuOpen ? 1 : 0);
    }

    state_.controllerRay.origin = wand.origin;
    state_.controllerRay.dir = normalize(wand.dir);

    // Extract 6DoF world-space head position (-R^T * t) from column-major headFromStart.
    Vec3 headPos{
        -(headFromStart.m[0] * headFromStart.m[12] + headFromStart.m[1] * headFromStart.m[13] + headFromStart.m[2] * headFromStart.m[14]),
        -(headFromStart.m[4] * headFromStart.m[12] + headFromStart.m[5] * headFromStart.m[13] + headFromStart.m[6] * headFromStart.m[14]),
        -(headFromStart.m[8] * headFromStart.m[12] + headFromStart.m[9] * headFromStart.m[13] + headFromStart.m[10] * headFromStart.m[14]),
    };

    bool canEditTv = state_.menuOpen || state_.tvMoveMode;

    state_.hitMenu = state_.menuOpen && intersectRayOrientedQuad(
        state_.controllerRay,
        state_.menuCenter,
        state_.menuYaw,
        state_.menuPitch,
        state_.menuWidth,
        state_.menuHeight,
        state_.menuHitPoint,
        state_.menuHitNormal,
        state_.menuHitU,
        state_.menuHitV);

    state_.hitYawHandle = false;
    state_.hitPitchHandle = false;
    if (canEditTv && !state_.hitMenu && state_.screenMode != ScreenMode::NONE) {
        Vec3 tvRight, tvUp, tvNorm;
        quadBasis(state_.tvYaw, state_.tvPitch, tvRight, tvUp, tvNorm);

        float dummyU = 0.0f, dummyV = 0.0f;
        Vec3 yawPos = state_.tvCenter + tvRight * ((state_.tvWidth * 0.5f + 0.14f) * state_.tvScale);
        state_.hitYawHandle = intersectRayOrientedQuad(
            state_.controllerRay,
            yawPos,
            state_.tvYaw,
            state_.tvPitch,
            0.12f * state_.tvScale,
            0.46f * state_.tvScale,
            state_.handleHitPoint,
            state_.handleHitNormal,
            dummyU,
            dummyV);

        if (!state_.hitYawHandle) {
            Vec3 pitchPos = state_.tvCenter + tvUp * ((state_.tvHeight * 0.5f + 0.14f) * state_.tvScale);
            state_.hitPitchHandle = intersectRayOrientedQuad(
                state_.controllerRay,
                pitchPos,
                state_.tvYaw,
                state_.tvPitch,
                0.46f * state_.tvScale,
                0.12f * state_.tvScale,
                state_.handleHitPoint,
                state_.handleHitNormal,
                dummyU,
                dummyV);
        }
    }

    state_.hitTv = (!state_.hitMenu) && (!state_.hitYawHandle) && (!state_.hitPitchHandle) &&
                   (state_.screenMode != ScreenMode::NONE) &&
                   intersectRayOrientedQuad(
                       state_.controllerRay,
                       state_.tvCenter,
                       state_.tvYaw,
                       state_.tvPitch,
                       state_.tvWidth * state_.tvScale,
                       state_.tvHeight * state_.tvScale,
                       state_.hitPoint,
                       state_.hitNormal,
                       state_.hitU,
                       state_.hitV);

    // Refine ray intersection onto the curved CRT mesh surface (matches buildMeshes bulge).
    if (state_.hitTv && state_.screenMode == ScreenMode::CRT_TV) {
        Vec3 tvRight, tvUp, tvNorm;
        quadBasis(state_.tvYaw, state_.tvPitch, tvRight, tvUp, tvNorm);
        for (int iter = 0; iter < 3; ++iter) {
            float nx = state_.hitU * 2.0f - 1.0f;
            float ny = (1.0f - state_.hitV) * 2.0f - 1.0f;
            float bulge = 0.055f * (1.0f - 0.5f * (nx * nx + ny * ny)) * state_.tvScale;
            Vec3 curvedCenter = state_.tvCenter + tvNorm * bulge;
            if (!intersectRayOrientedQuad(
                    state_.controllerRay,
                    curvedCenter,
                    state_.tvYaw,
                    state_.tvPitch,
                    state_.tvWidth * state_.tvScale,
                    state_.tvHeight * state_.tvScale,
                    state_.hitPoint,
                    state_.hitNormal,
                    state_.hitU,
                    state_.hitV)) {
                break;
            }
        }
    }

    if (wand.clickDown) {
        state_.triggerPulse = 0.25f;
        if (state_.hitMenu && state_.menuHitV < 0.11f) {
            grabTarget_ = GrabTarget::MENU;
            Vec3 d = state_.menuHitPoint - state_.controllerRay.origin;
            grabDistance_ = std::sqrt(dot(d, d));
            grabOffset_ = state_.menuCenter - state_.menuHitPoint;
            prevTouchValid_ = false;
        } else if (canEditTv && state_.hitYawHandle) {
            grabTarget_ = GrabTarget::TV_YAW;
            grabStartYaw_ = state_.tvYaw;
            grabStartRayDir_ = state_.controllerRay.dir;
            prevTouchValid_ = false;
        } else if (canEditTv && state_.hitPitchHandle) {
            grabTarget_ = GrabTarget::TV_PITCH;
            grabStartPitch_ = state_.tvPitch;
            grabStartRayDir_ = state_.controllerRay.dir;
            prevTouchValid_ = false;
        } else if (canEditTv && !state_.hitMenu && state_.hitTv) {
            grabTarget_ = GrabTarget::TV;
            Vec3 d = state_.hitPoint - state_.controllerRay.origin;
            grabDistance_ = std::sqrt(dot(d, d));
            grabOffset_ = state_.tvCenter - state_.hitPoint;
            prevTouchValid_ = false;
        }
    }

    if (!wand.clickHeld) {
        grabTarget_ = GrabTarget::NONE;
        state_.grabbing = false;
        prevTouchValid_ = false;
    }

    if (grabTarget_ != GrabTarget::NONE && wand.clickHeld) {
        state_.grabbing = true;
        outPointerDown = false;
        prevScrollValid_ = false;

        if (grabTarget_ == GrabTarget::TV_YAW) {
            float a0 = std::atan2(grabStartRayDir_.x, -grabStartRayDir_.z);
            float a1 = std::atan2(state_.controllerRay.dir.x, -state_.controllerRay.dir.z);
            state_.tvYaw = grabStartYaw_ + (a1 - a0) * 1.8f;
            state_.hitYawHandle = true;
        } else if (grabTarget_ == GrabTarget::TV_PITCH) {
            float p0 = std::asin(std::clamp(grabStartRayDir_.y, -0.99f, 0.99f));
            float p1 = std::asin(std::clamp(state_.controllerRay.dir.y, -0.99f, 0.99f));
            state_.tvPitch = std::clamp(grabStartPitch_ - (p1 - p0) * 1.8f, -1.309f, 1.309f);
            state_.hitPitchHandle = true;
        } else {
            if (wand.touching) {
                if (prevTouchValid_) {
                    float dx = wand.touchX - prevTouchX_;
                    float dy = wand.touchY - prevTouchY_;
                    grabDistance_ -= dy * 2.5f;
                    if (grabTarget_ == GrabTarget::MENU) {
                        grabDistance_ = std::clamp(grabDistance_, 0.8f, 3.0f);
                    } else {
                        grabDistance_ = std::clamp(grabDistance_, 1.0f, 5.0f);
                        state_.tvScale = std::clamp(state_.tvScale + dx * 1.5f, 0.5f, 2.5f);
                    }
                }
                prevTouchX_ = wand.touchX;
                prevTouchY_ = wand.touchY;
                prevTouchValid_ = true;
            } else {
                prevTouchValid_ = false;
            }

            Vec3 targetPos = state_.controllerRay.origin +
                             state_.controllerRay.dir * grabDistance_ +
                             grabOffset_;
            Vec3 fromHead = targetPos - headPos;
            float distFromHead = std::sqrt(dot(fromHead, fromHead));
            if (distFromHead < 0.7f && distFromHead > 1e-4f) {
                targetPos = headPos + fromHead * (0.7f / distFromHead);
            }

            if (grabTarget_ == GrabTarget::MENU) {
                state_.menuCenter = targetPos;
                faceTargetAngles(targetPos, headPos, state_.menuYaw, state_.menuPitch);
                state_.hitMenu = true;
                state_.menuHitPoint = state_.controllerRay.origin + state_.controllerRay.dir * grabDistance_;
            } else {
                state_.tvCenter = targetPos;
                if (state_.faceOnDrag) {
                    faceTargetAngles(targetPos, headPos, state_.tvYaw, state_.tvPitch);
                }
                state_.hitTv = true;
                state_.hitPoint = state_.controllerRay.origin + state_.controllerRay.dir * grabDistance_;
            }
        }
    } else {
        state_.grabbing = false;
        outPointerDown = wand.clickHeld && state_.hitMenu;

        if (state_.hitMenu && !wand.clickHeld && wand.touching) {
            if (prevScrollValid_) {
                float dy = wand.touchY - prevScrollY_;
                outScrollDeltaY = dy * 14.0f;
            }
            prevScrollY_ = wand.touchY;
            prevScrollValid_ = true;
        } else {
            prevScrollValid_ = false;
        }
    }
}

}  // namespace retro
