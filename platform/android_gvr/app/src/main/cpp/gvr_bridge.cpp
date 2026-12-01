#include <GLES3/gl3.h>
#include <android/log.h>
#include <dirent.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <memory>
#include <string>
#include <vector>

#include "app_state.h"
#include "libretro_host.h"
#include "opensl_audio.h"
#include "room_profile.h"
#include "scene_renderer.h"
#include "screenshot.h"
#include "vec_math.h"
#include "vr/gvr/capi/include/gvr.h"
#include "vr/gvr/capi/include/gvr_beta.h"
#include "vr/gvr/capi/include/gvr_controller.h"
#include "vr_menu.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RetroDaydream", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RetroDaydream", __VA_ARGS__)

namespace {

constexpr float kZNear = 0.05f;
constexpr float kZFar = 30.0f;
constexpr uint64_t kPredictionTimeNanos = 50000000;  // 50 ms
constexpr uint32_t kMenuComboMask = (1u << 3) | (1u << 10) | (1u << 11);  // Start + L1 + R1

struct RomEntry {
    std::string romPath;
    std::string fileName;
    std::string systemTag;
    std::string coreSoName;
};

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
                std::vector<RomEntry>& out) {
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
        out.push_back({dir + "/" + name, name, systemTag, coreSoName});
    }
}

retro::Mat4 toMat4(const gvr::Mat4f& g) {
    retro::Mat4 r;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            r.m[col * 4 + row] = g.m[row][col];
        }
    }
    return r;
}

gvr::Mat4f perspectiveFromView(const gvr::Rectf& fov, float zNear, float zFar) {
    gvr::Mat4f r{};
    float xLeft = -std::tan(fov.left * static_cast<float>(M_PI) / 180.0f) * zNear;
    float xRight = std::tan(fov.right * static_cast<float>(M_PI) / 180.0f) * zNear;
    float yBottom = -std::tan(fov.bottom * static_cast<float>(M_PI) / 180.0f) * zNear;
    float yTop = std::tan(fov.top * static_cast<float>(M_PI) / 180.0f) * zNear;

    float x = (2.0f * zNear) / (xRight - xLeft);
    float y = (2.0f * zNear) / (yTop - yBottom);
    float a = (xRight + xLeft) / (xRight - xLeft);
    float b = (yTop + yBottom) / (yTop - yBottom);
    float c = (zNear + zFar) / (zNear - zFar);
    float d = (2.0f * zNear * zFar) / (zNear - zFar);

    r.m[0][0] = x;   r.m[0][2] = a;
    r.m[1][1] = y;   r.m[1][2] = b;
    r.m[2][2] = c;   r.m[2][3] = d;
    r.m[3][2] = -1.0f;
    return r;
}

class RetroDaydreamApp {
public:
    RetroDaydreamApp(gvr_context* gvrContext, std::string nativeLibDir)
        : context_(gvrContext),
          nativeLibDir_(std::move(nativeLibDir)),
          gvrApi_(gvr::GvrApi::WrapNonOwned(gvrContext)),
          seeThroughConfig_(gvr_beta_see_through_config_create(gvrContext)),
          startTime_(std::chrono::steady_clock::now()),
          lastFrameTime_(startTime_) {
        state_.seeThroughSupported = (seeThroughConfig_ != nullptr);
        LOGI("RetroDaydreamApp created (seeThroughSupported=%d, libDir=%s)",
             state_.seeThroughSupported ? 1 : 0, nativeLibDir_.c_str());

        audio_.init();
        libretro_.setDirectories("/sdcard/RetroDaydream/bios", "/sdcard/RetroDaydream/saves");
        libretro_.setStatesDirectory("/sdcard/RetroDaydream/states");
        libretro_.setConfigDirectory("/sdcard/RetroDaydream/config");
        libretro_.setAudioCallback([this](const int16_t* samples, size_t frames, double rate) {
            audio_.pushSamples(samples, frames, rate);
        });

        state_.defaultProfileSlot = retro::loadDefaultProfileSlot("/sdcard/RetroDaydream/profiles");
        std::string defPath = "/sdcard/RetroDaydream/profiles/profile_" +
                              std::to_string(state_.defaultProfileSlot) + ".cfg";
        if (retro::loadRoomProfile(defPath, state_)) {
            LOGI("Auto-loaded default room profile P%d", state_.defaultProfileSlot);
        }

        scanRoms();
        if (!roms_.empty()) {
            loadRomIndex(0);
        } else {
            state_.menuOpen = true;
            LOGI("No ROMs found in /sdcard/RetroDaydream/roms/*");
        }
    }

    ~RetroDaydreamApp() {
        libretro_.unload();
        audio_.destroy();
        vrMenu_.destroy();
        if (seeThroughConfig_) {
            gvr_beta_see_through_config_destroy(&seeThroughConfig_);
        }
    }

    void showToast(const std::string& msg) {
        vrMenu_.showToast(msg);
    }

    void setGamepadMask(uint32_t mask) {
        gamepadMask_.store(mask, std::memory_order_relaxed);
    }

    void onSurfaceCreated() {
        gvrApi_->InitializeGl();
        if (!renderer_.init()) {
            LOGE("SceneRenderer::init failed!");
        }
        if (!vrMenu_.init()) {
            LOGE("VrMenu::init failed!");
        }

        gvr::Sizei maxSize = gvrApi_->GetMaximumEffectiveRenderTargetSize();
        renderSize_.width = maxSize.width / 2;
        renderSize_.height = maxSize.height / 2;
        if (renderSize_.width < 512) renderSize_.width = maxSize.width;
        if (renderSize_.height < 512) renderSize_.height = maxSize.height;

        std::vector<gvr::BufferSpec> specs;
        specs.push_back(gvrApi_->CreateBufferSpec());
        specs[0].SetColorFormat(GVR_COLOR_FORMAT_RGBA_8888);
        specs[0].SetDepthStencilFormat(GVR_DEPTH_STENCIL_FORMAT_DEPTH_16);
        specs[0].SetSize(renderSize_);
        specs[0].SetSamples(2);
        swapChain_ = std::make_unique<gvr::SwapChain>(gvrApi_->CreateSwapChain(specs));

        viewportList_ = std::make_unique<gvr::BufferViewportList>(
            gvrApi_->CreateEmptyBufferViewportList());
        viewportLeft_ = std::make_unique<gvr::BufferViewport>(gvrApi_->CreateBufferViewport());
        viewportRight_ = std::make_unique<gvr::BufferViewport>(gvrApi_->CreateBufferViewport());

        if (!controllerApi_) {
            controllerApi_ = std::make_unique<gvr::ControllerApi>();
            int32_t opts = GVR_CONTROLLER_ENABLE_ORIENTATION |
                           GVR_CONTROLLER_ENABLE_TOUCH |
                           GVR_CONTROLLER_ENABLE_ARM_MODEL |
                           GVR_CONTROLLER_ENABLE_POSITION;
            if (!controllerApi_->Init(opts, context_)) {
                LOGE("ControllerApi::Init failed");
            }
            controllerApi_->Resume();
        }

        applySeeThroughMode();
        LOGI("Surface created: renderSize=%dx%d", renderSize_.width, renderSize_.height);
    }

    void onResume() {
        appPaused_ = false;
        gvrApi_->ResumeTracking();
        if (controllerApi_) controllerApi_->Resume();
        libretro_.setPaused(appPaused_ || state_.menuOpen);
        applySeeThroughMode();
    }

    void onPause() {
        appPaused_ = true;
        libretro_.setPaused(true);
        audio_.clear();
        gvrApi_->PauseTracking();
        if (controllerApi_) controllerApi_->Pause();
    }

    void onDrawFrame() {
        if (!swapChain_) return;

        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - lastFrameTime_).count();
        float totalTime = std::chrono::duration<float>(now - startTime_).count();
        lastFrameTime_ = now;
        if (state_.triggerPulse > 0.0f) {
            state_.triggerPulse = std::max(0.0f, state_.triggerPulse - dt);
        }

        if (libretro_.consumeVideoFrame(frameUploadBuf_, frameW_, frameH_)) {
            renderer_.updateVideoFrame(frameUploadBuf_.data(), frameW_, frameH_);
        }

        gvr::ClockTimePoint targetTime = gvr::GvrApi::GetTimePointNow();
        targetTime.monotonic_system_time_nanos += kPredictionTimeNanos;
        gvr::Mat4f headPose = gvrApi_->GetHeadSpaceFromStartSpaceRotation(targetTime);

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
        updateController(headPose, pointerDown, scrollDeltaY);

        if (state_.menuOpen) {
            if (!wasMenuPaused_) {
                audio_.clear();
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
            updateLightgun(gameMask);
        }

        bool drawToast = !state_.menuOpen && vrMenu_.hasActiveToast();
        if (drawToast) {
            vrMenu_.renderToastToTexture(dt);
        }

        viewportList_->SetToRecommendedBufferViewports();
        viewportList_->GetBufferViewport(0, viewportLeft_.get());
        viewportList_->GetBufferViewport(1, viewportRight_.get());

        gvr::Frame frame = swapChain_->AcquireFrame();
        frame.BindBuffer(0);

        renderer_.clearFrame(state_.envMode);

        renderEye(GVR_LEFT_EYE, *viewportLeft_, headPose, totalTime, false);
        if (pendingScreenshot_) {
            pendingScreenshot_ = false;
            captureScreenshot(*viewportLeft_);
        }
        if (drawToast) {
            renderEyeToast(GVR_LEFT_EYE, *viewportLeft_);
        }

        renderEye(GVR_RIGHT_EYE, *viewportRight_, headPose, totalTime, drawToast);

        frame.Unbind();
        frame.Submit(*viewportList_, headPose);
    }

private:
    void scanRoms() {
        roms_.clear();
        menuRoms_.clear();
        scanFolder("/sdcard/RetroDaydream/roms/snes", {".zip", ".sfc", ".smc"}, "SNES", "libretro_snes9x.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/genesis", {".zip", ".md", ".gen", ".bin"}, "GEN", "libretro_genesis_plus_gx.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/segacd", {".chd", ".cue", ".m3u"}, "SCD", "libretro_genesis_plus_gx.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/nes", {".zip", ".nes"}, "NES", "libretro_fceumm.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/ps1", {".chd", ".cue", ".m3u"}, "PS1", "libretro_pcsx_rearmed.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/ps1_lightgun", {".chd", ".cue", ".m3u"}, "PS1-LG", "libretro_pcsx_rearmed.so", roms_);
        for (const auto& r : roms_) {
            menuRoms_.push_back({r.fileName, r.systemTag});
        }
        LOGI("Scanned %zu ROM(s)", roms_.size());
    }

    void loadRomIndex(size_t idx) {
        if (roms_.empty()) return;
        currentRomIdx_ = idx % roms_.size();
        const auto& entry = roms_[currentRomIdx_];
        std::string corePath = nativeLibDir_ + "/" + entry.coreSoName;
        audio_.clear();
        if (libretro_.loadGame(corePath, entry.romPath)) {
            autoSelectLightgun(entry);
            vrMenu_.setStatus("Loaded " + entry.fileName);
        } else {
            state_.lightgunMode = false;
            vrMenu_.setStatus("Failed: " + entry.fileName);
            LOGE("Failed to load ROM %s with %s", entry.romPath.c_str(), corePath.c_str());
        }
    }

    void autoSelectLightgun(const RomEntry& entry) {
        auto findBySubstring = [](const std::vector<retro::ControllerDeviceOption>& devs,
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
                // Die Hard Trilogy requires Joypad on Port 1 for its menu; put Justifier on Port 2.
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
                auto devs = libretro_.getPortDevices(1);
                unsigned id = 0;
                if (findBySubstring(devs, "justifier", id)) {
                    libretro_.setPortDevice(1, id);
                    state_.lightgunMode = true;
                }
            }
        }
    }

    void updateLightgun(uint32_t gpMask) {
        if (!state_.lightgunMode || state_.tvMoveMode) return;

        retro::LightgunState lg{};
        lg.offscreen = !state_.hitTv;

        if (state_.hitTv) {
            float u = state_.hitU;
            float v = state_.hitV;
            // Compensate for the CRT barrel warp in kCrtFragSrc so aim matches visible pixels.
            if (state_.screenMode == retro::ScreenMode::CRT_TV) {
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

        if (state_.controllerConnected && controllerState_.GetButtonState(GVR_CONTROLLER_BUTTON_CLICK)) {
            if (controllerState_.IsTouching()) {
                auto tp = controllerState_.GetTouchPos();
                if (tp.y < 0.22f) {
                    lg.start = true;
                } else if (tp.y > 0.78f) {
                    lg.reload = true;
                    lg.auxA = true;
                } else if (tp.x < 0.22f) {
                    lg.auxA = true;
                } else if (tp.x > 0.78f) {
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

        libretro_.setLightgunState(lg);
    }

    void handleMenuActions(const retro::MenuActions& actions) {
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
        if (actions.envModeChanged) {
            applySeeThroughMode();
        }
        if (actions.recenterTv) {
            state_.tvCenter = {0.0f, 0.05f, -2.2f};
            state_.tvScale = 1.0f;
            state_.tvYaw = 0.0f;
            state_.tvPitch = 0.0f;
            vrMenu_.setStatus("TV position reset");
        }
        if (actions.saveProfileSlot > 0) {
            std::string path = "/sdcard/RetroDaydream/profiles/profile_" +
                               std::to_string(actions.saveProfileSlot) + ".cfg";
            bool ok = retro::saveRoomProfile(path, state_);
            vrMenu_.setStatus(ok ? ("Saved Profile P" + std::to_string(actions.saveProfileSlot))
                                 : ("Profile save failed"));
        }
        if (actions.loadProfileSlot > 0) {
            std::string path = "/sdcard/RetroDaydream/profiles/profile_" +
                               std::to_string(actions.loadProfileSlot) + ".cfg";
            bool ok = retro::loadRoomProfile(path, state_);
            if (ok) applySeeThroughMode();
            vrMenu_.setStatus(ok ? ("Loaded Profile P" + std::to_string(actions.loadProfileSlot))
                                 : ("No Profile P" + std::to_string(actions.loadProfileSlot)));
        }
        if (actions.setDefaultProfileSlot > 0) {
            bool ok = retro::saveDefaultProfileSlot("/sdcard/RetroDaydream/profiles",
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

    void applySeeThroughMode() {
        if (!seeThroughConfig_) return;
        if (state_.envMode == retro::EnvMode::PASSTHROUGH) {
            gvr_beta_see_through_config_set_camera_mode(
                seeThroughConfig_, GVR_BETA_SEE_THROUGH_CAMERA_MODE_RAW_IMAGE);
            gvr_beta_see_through_config_set_scene_type(
                seeThroughConfig_, GVR_BETA_SEE_THROUGH_SCENE_TYPE_AUGMENTED_SCENE);
        } else {
            gvr_beta_see_through_config_set_camera_mode(
                seeThroughConfig_, GVR_BETA_SEE_THROUGH_CAMERA_MODE_DISABLED);
            gvr_beta_see_through_config_set_scene_type(
                seeThroughConfig_, GVR_BETA_SEE_THROUGH_SCENE_TYPE_VIRTUAL_SCENE);
        }
        gvr_beta_set_see_through_config(context_, seeThroughConfig_);
    }

    enum class GrabTarget { NONE, MENU, TV, TV_YAW, TV_PITCH };

    void updateController(const gvr::Mat4f& headPose, bool& outPointerDown, float& outScrollDeltaY) {
        outPointerDown = false;
        outScrollDeltaY = 0.0f;
        if (!controllerApi_) return;
        controllerState_.Update(*controllerApi_);
        bool nowConn = (controllerState_.GetConnectionState() == GVR_CONTROLLER_CONNECTED);
        if (wandStatusInit_ && nowConn != state_.controllerConnected) {
            vrMenu_.showToast(nowConn ? "Daydream Wand Connected" : "Daydream Wand Disconnected");
        }
        wandStatusInit_ = true;
        state_.controllerConnected = nowConn;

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

        // App button toggles the world-space Dear ImGui menu.
        if (controllerState_.GetButtonDown(GVR_CONTROLLER_BUTTON_APP)) {
            state_.menuOpen = !state_.menuOpen;
            if (!state_.menuOpen && grabTarget_ == GrabTarget::MENU) {
                grabTarget_ = GrabTarget::NONE;
                state_.grabbing = false;
            }
            LOGI("Menu toggled via App button -> %d", state_.menuOpen ? 1 : 0);
        }

        gvr_mat4f headC = headPose;
        controllerApi_->ApplyArmModel(GVR_CONTROLLER_RIGHT_HANDED,
                                      GVR_ARM_MODEL_FOLLOW_GAZE,
                                      headC);

        gvr::Vec3f pos = controllerState_.GetPosition();
        gvr::Quatf q = controllerState_.GetOrientation();
        retro::Quat rq{q.qx, q.qy, q.qz, q.qw};

        state_.controllerRay.origin = {pos.x, pos.y, pos.z};
        state_.controllerRay.dir = retro::normalize(retro::rotateVec(rq, {0.0f, 0.0f, -1.0f}));

        // Extract 6DoF world-space head position (-R^T * t) from head-from-start matrix.
        retro::Vec3 headPos{
            -(headPose.m[0][0] * headPose.m[0][3] + headPose.m[1][0] * headPose.m[1][3] + headPose.m[2][0] * headPose.m[2][3]),
            -(headPose.m[0][1] * headPose.m[0][3] + headPose.m[1][1] * headPose.m[1][3] + headPose.m[2][1] * headPose.m[2][3]),
            -(headPose.m[0][2] * headPose.m[0][3] + headPose.m[1][2] * headPose.m[1][3] + headPose.m[2][2] * headPose.m[2][3]),
        };

        bool canEditTv = state_.menuOpen || state_.tvMoveMode;

        // Raycast against oriented menu first (if open), then TV handles, then TV.
        state_.hitMenu = state_.menuOpen && retro::intersectRayOrientedQuad(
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
        if (canEditTv && !state_.hitMenu && state_.screenMode != retro::ScreenMode::NONE) {
            retro::Vec3 tvRight, tvUp, tvNorm;
            retro::quadBasis(state_.tvYaw, state_.tvPitch, tvRight, tvUp, tvNorm);

            float dummyU = 0.0f, dummyV = 0.0f;
            retro::Vec3 yawPos = state_.tvCenter + tvRight * ((state_.tvWidth * 0.5f + 0.14f) * state_.tvScale);
            state_.hitYawHandle = retro::intersectRayOrientedQuad(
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
                retro::Vec3 pitchPos = state_.tvCenter + tvUp * ((state_.tvHeight * 0.5f + 0.14f) * state_.tvScale);
                state_.hitPitchHandle = retro::intersectRayOrientedQuad(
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
                       (state_.screenMode != retro::ScreenMode::NONE) &&
                       retro::intersectRayOrientedQuad(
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
        if (state_.hitTv && state_.screenMode == retro::ScreenMode::CRT_TV) {
            retro::Vec3 tvRight, tvUp, tvNorm;
            retro::quadBasis(state_.tvYaw, state_.tvPitch, tvRight, tvUp, tvNorm);
            for (int iter = 0; iter < 3; ++iter) {
                float nx = state_.hitU * 2.0f - 1.0f;
                float ny = (1.0f - state_.hitV) * 2.0f - 1.0f;
                float bulge = 0.055f * (1.0f - 0.5f * (nx * nx + ny * ny)) * state_.tvScale;
                retro::Vec3 curvedCenter = state_.tvCenter + tvNorm * bulge;
                if (!retro::intersectRayOrientedQuad(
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

        // Grab start on touchpad click down:
        // - Menu title bar (top 11% of menu quad) grabs the menu.
        // - Yaw/Pitch handles rotate the TV (when canEditTv).
        // - TV screen/bezel grabs the TV (ONLY when canEditTv).
        if (controllerState_.GetButtonDown(GVR_CONTROLLER_BUTTON_CLICK)) {
            state_.triggerPulse = 0.25f;
            if (state_.hitMenu && state_.menuHitV < 0.11f) {
                grabTarget_ = GrabTarget::MENU;
                retro::Vec3 d = state_.menuHitPoint - state_.controllerRay.origin;
                grabDistance_ = std::sqrt(retro::dot(d, d));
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
                retro::Vec3 d = state_.hitPoint - state_.controllerRay.origin;
                grabDistance_ = std::sqrt(retro::dot(d, d));
                grabOffset_ = state_.tvCenter - state_.hitPoint;
                prevTouchValid_ = false;
            }
        }

        bool clickHeld = controllerState_.GetButtonState(GVR_CONTROLLER_BUTTON_CLICK);
        if (!clickHeld) {
            grabTarget_ = GrabTarget::NONE;
            state_.grabbing = false;
            prevTouchValid_ = false;
        }

        if (grabTarget_ != GrabTarget::NONE && clickHeld) {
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
                if (controllerState_.IsTouching()) {
                    auto tp = controllerState_.GetTouchPos();
                    if (prevTouchValid_) {
                        float dx = tp.x - prevTouchX_;
                        float dy = tp.y - prevTouchY_;
                        grabDistance_ -= dy * 2.5f;
                        if (grabTarget_ == GrabTarget::MENU) {
                            grabDistance_ = std::clamp(grabDistance_, 0.8f, 3.0f);
                        } else {
                            grabDistance_ = std::clamp(grabDistance_, 1.0f, 5.0f);
                            state_.tvScale = std::clamp(state_.tvScale + dx * 1.5f, 0.5f, 2.5f);
                        }
                    }
                    prevTouchX_ = tp.x;
                    prevTouchY_ = tp.y;
                    prevTouchValid_ = true;
                } else {
                    prevTouchValid_ = false;
                }

                retro::Vec3 targetPos = state_.controllerRay.origin +
                                        state_.controllerRay.dir * grabDistance_ +
                                        grabOffset_;
                retro::Vec3 fromHead = targetPos - headPos;
                float distFromHead = std::sqrt(retro::dot(fromHead, fromHead));
                if (distFromHead < 0.7f && distFromHead > 1e-4f) {
                    targetPos = headPos + fromHead * (0.7f / distFromHead);
                }

                if (grabTarget_ == GrabTarget::MENU) {
                    state_.menuCenter = targetPos;
                    retro::faceTargetAngles(targetPos, headPos, state_.menuYaw, state_.menuPitch);
                    state_.hitMenu = true;
                    state_.menuHitPoint = state_.controllerRay.origin + state_.controllerRay.dir * grabDistance_;
                } else {
                    state_.tvCenter = targetPos;
                    if (state_.faceOnDrag) {
                        retro::faceTargetAngles(targetPos, headPos, state_.tvYaw, state_.tvPitch);
                    }
                    state_.hitTv = true;
                    state_.hitPoint = state_.controllerRay.origin + state_.controllerRay.dir * grabDistance_;
                }
            }
        } else {
            state_.grabbing = false;
            outPointerDown = clickHeld && state_.hitMenu;

            // Touchpad slide scrolling while pointing at the open menu.
            if (state_.hitMenu && !clickHeld && controllerState_.IsTouching()) {
                auto tp = controllerState_.GetTouchPos();
                if (prevScrollValid_) {
                    float dy = tp.y - prevScrollY_;
                    // Daydream touch.y: 0=top, 1=bottom. Swipe up (dy < 0) scrolls down (negative wheel? ImGui positive wheel = scroll up).
                    outScrollDeltaY = dy * 14.0f;
                }
                prevScrollY_ = tp.y;
                prevScrollValid_ = true;
            } else {
                prevScrollValid_ = false;
            }
        }
    }

    void captureScreenshot(const gvr::BufferViewport& viewport) {
        gvr::Rectf uv = viewport.GetSourceUv();
        int x = static_cast<int>(uv.left * renderSize_.width);
        int y = static_cast<int>(uv.bottom * renderSize_.height);
        int w = static_cast<int>((uv.right - uv.left) * renderSize_.width);
        int h = static_cast<int>((uv.top - uv.bottom) * renderSize_.height);
        if (w <= 0 || h <= 0) return;

        std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
        glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
        std::string path = "/sdcard/RetroDaydream/screenshots/shot_" + std::to_string(ms) + ".png";
        bool ok = retro::saveRgbaPng(path, pixels.data(), w, h, true);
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

    void renderEyeToast(gvr::Eye eye, const gvr::BufferViewport& viewport) {
        gvr::Rectf uv = viewport.GetSourceUv();
        int x = static_cast<int>(uv.left * renderSize_.width);
        int y = static_cast<int>(uv.bottom * renderSize_.height);
        int w = static_cast<int>((uv.right - uv.left) * renderSize_.width);
        int h = static_cast<int>((uv.top - uv.bottom) * renderSize_.height);
        glViewport(x, y, w, h);

        gvr::Mat4f eyeFromHead = gvrApi_->GetEyeFromHeadMatrix(eye);
        gvr::Mat4f projGvr = perspectiveFromView(viewport.GetSourceFov(), kZNear, kZFar);
        retro::Mat4 eyeProjView = retro::multiply(toMat4(projGvr), toMat4(eyeFromHead));
        renderer_.renderToastQuad(eyeProjView, vrMenu_.textureId());
    }

    void renderEye(gvr::Eye eye,
                   const gvr::BufferViewport& viewport,
                   const gvr::Mat4f& headPose,
                   float totalTime,
                   bool drawToast) {
        gvr::Rectf uv = viewport.GetSourceUv();
        int x = static_cast<int>(uv.left * renderSize_.width);
        int y = static_cast<int>(uv.bottom * renderSize_.height);
        int w = static_cast<int>((uv.right - uv.left) * renderSize_.width);
        int h = static_cast<int>((uv.top - uv.bottom) * renderSize_.height);
        glViewport(x, y, w, h);

        gvr::Mat4f eyeFromHead = gvrApi_->GetEyeFromHeadMatrix(eye);
        gvr::Mat4f projGvr = perspectiveFromView(viewport.GetSourceFov(), kZNear, kZFar);

        retro::Mat4 view = retro::multiply(toMat4(eyeFromHead), toMat4(headPose));
        retro::Mat4 viewProj = retro::multiply(toMat4(projGvr), view);

        renderer_.renderEye(viewProj, state_, totalTime);
        if (state_.menuOpen) {
            renderer_.renderMenuQuad(viewProj, state_, vrMenu_.textureId());
        } else if (drawToast) {
            retro::Mat4 eyeProjView = retro::multiply(toMat4(projGvr), toMat4(eyeFromHead));
            renderer_.renderToastQuad(eyeProjView, vrMenu_.textureId());
        }
    }

    gvr_context* context_;
    std::string nativeLibDir_;
    std::unique_ptr<gvr::GvrApi> gvrApi_;
    gvr_beta_see_through_config* seeThroughConfig_ = nullptr;

    std::unique_ptr<gvr::SwapChain> swapChain_;
    std::unique_ptr<gvr::BufferViewportList> viewportList_;
    std::unique_ptr<gvr::BufferViewport> viewportLeft_;
    std::unique_ptr<gvr::BufferViewport> viewportRight_;
    gvr::Sizei renderSize_{1024, 1024};

    std::unique_ptr<gvr::ControllerApi> controllerApi_;
    gvr::ControllerState controllerState_;

    retro::SceneRenderer renderer_;
    retro::VrMenu vrMenu_;
    retro::AppState state_;
    retro::OpenSlAudio audio_;
    retro::LibretroHost libretro_;

    std::vector<RomEntry> roms_;
    std::vector<retro::MenuRomItem> menuRoms_;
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
    retro::Vec3 grabOffset_{0.0f, 0.0f, 0.0f};
    float grabStartYaw_ = 0.0f;
    float grabStartPitch_ = 0.0f;
    retro::Vec3 grabStartRayDir_{0.0f, 0.0f, -1.0f};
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
};

}  // namespace

extern "C" {

JNIEXPORT jlong JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnCreate(
        JNIEnv* env, jobject /*thiz*/, jobject classLoader, jobject context,
        jlong nativeGvrContext, jstring nativeLibDir) {
    (void)classLoader; (void)context;
    const char* dirChars = env->GetStringUTFChars(nativeLibDir, nullptr);
    std::string libDir = dirChars ? dirChars : "";
    if (dirChars) env->ReleaseStringUTFChars(nativeLibDir, dirChars);

    auto* app = new RetroDaydreamApp(reinterpret_cast<gvr_context*>(nativeGvrContext), std::move(libDir));
    return reinterpret_cast<jlong>(app);
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnResume(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamApp*>(nativeApp)->onResume();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnPause(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamApp*>(nativeApp)->onPause();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnDestroy(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    delete reinterpret_cast<RetroDaydreamApp*>(nativeApp);
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnSurfaceCreated(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamApp*>(nativeApp)->onSurfaceCreated();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnDrawFrame(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamApp*>(nativeApp)->onDrawFrame();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeSetGamepadMask(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp, jint mask) {
    if (nativeApp) {
        reinterpret_cast<RetroDaydreamApp*>(nativeApp)->setGamepadMask(static_cast<uint32_t>(mask));
    }
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeShowToast(
        JNIEnv* env, jobject /*thiz*/, jlong nativeApp, jstring message) {
    if (!nativeApp || !message) return;
    const char* chars = env->GetStringUTFChars(message, nullptr);
    if (chars) {
        reinterpret_cast<RetroDaydreamApp*>(nativeApp)->showToast(chars);
        env->ReleaseStringUTFChars(message, chars);
    }
}

}  // extern "C"
