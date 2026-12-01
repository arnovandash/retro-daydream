#include "vr_menu.h"

#include <GLES3/gl3.h>
#include "imgui.h"
#include "imgui_impl_opengl3.h"

#include <algorithm>
#include <cmath>

namespace retro {

namespace {

// Matches RetroDaydreamActivity.java bit indices
constexpr int kBitB = 0;       // Xbox A (South)
constexpr int kBitY = 1;       // Xbox X (West)
constexpr int kBitSelect = 2;
constexpr int kBitStart = 3;
constexpr int kBitUp = 4;
constexpr int kBitDown = 5;
constexpr int kBitLeft = 6;
constexpr int kBitRight = 7;
constexpr int kBitA = 8;       // Xbox B (East)
constexpr int kBitX = 9;       // Xbox Y (North)
constexpr int kBitL1 = 10;
constexpr int kBitR1 = 11;

}  // namespace

VrMenu::~VrMenu() {
    destroy();
}

bool VrMenu::init() {
    if (initialized_) return true;

    glGenTextures(1, &tex_);
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth, kHeight, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        destroy();
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.DisplaySize = ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight));
    io.FontGlobalScale = 1.85f;

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 10.0f;
    style.FrameRounding = 6.0f;
    style.GrabRounding = 6.0f;
    style.FramePadding = ImVec2(10.0f, 8.0f);
    style.ItemSpacing = ImVec2(10.0f, 10.0f);
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.07f, 0.10f, 0.94f);
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.14f, 0.24f, 0.42f, 1.0f);

    if (!ImGui_ImplOpenGL3_Init("#version 300 es")) {
        ImGui::DestroyContext();
        destroy();
        return false;
    }

    initialized_ = true;
    return true;
}

void VrMenu::destroy() {
    if (initialized_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext();
        initialized_ = false;
    }
    if (fbo_) {
        glDeleteFramebuffers(1, &fbo_);
        fbo_ = 0;
    }
    if (tex_) {
        glDeleteTextures(1, &tex_);
        tex_ = 0;
    }
}

void VrMenu::setStatus(const std::string& msg) {
    statusMsg_ = msg;
    statusTimer_ = 4.0f;
}

void VrMenu::showToast(const std::string& msg, float durationSec) {
    std::lock_guard<std::mutex> lock(toastMutex_);
    toastMsg_ = msg;
    toastTimer_ = durationSec;
}

bool VrMenu::hasActiveToast() const {
    std::lock_guard<std::mutex> lock(toastMutex_);
    return toastTimer_ > 0.0f && !toastMsg_.empty();
}

void VrMenu::renderToastToTexture(float dt) {
    if (!initialized_) return;
    std::string msg;
    {
        std::lock_guard<std::mutex> lock(toastMutex_);
        if (toastTimer_ <= 0.0f || toastMsg_.empty()) return;
        toastTimer_ = std::max(0.0f, toastTimer_ - dt);
        msg = toastMsg_;
    }

    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = (dt > 0.0001f && dt < 0.2f) ? dt : (1.0f / 75.0f);
    io.DisplaySize = ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight));
    io.AddMouseButtonEvent(0, false);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    ImVec2 textSz = ImGui::CalcTextSize(msg.c_str());
    float pillW = std::min(static_cast<float>(kWidth) - 40.0f, textSz.x + 56.0f);
    float pillH = textSz.y + 32.0f;
    ImGui::SetNextWindowPos(
        ImVec2((static_cast<float>(kWidth) - pillW) * 0.5f, static_cast<float>(kHeight) - pillH - 24.0f),
        ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(pillW, pillH), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.14f, 0.90f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.25f, 0.78f, 1.0f, 0.90f));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoNav |
                             ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##Toast", nullptr, flags)) {
        ImGui::SetCursorPosX((pillW - textSz.x) * 0.5f);
        ImGui::SetCursorPosY((pillH - textSz.y) * 0.5f);
        ImGui::TextUnformatted(msg.c_str());
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();

    ImGui::Render();

    GLint prevFbo = 0;
    GLint prevViewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, kWidth, kHeight);
    glDisable(GL_DEPTH_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glEnable(GL_DEPTH_TEST);

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
}

MenuActions VrMenu::renderToTexture(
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
        float dt) {
    MenuActions actions;
    if (!initialized_) return actions;

    if (statusTimer_ > 0.0f) {
        statusTimer_ = std::max(0.0f, statusTimer_ - dt);
        if (statusTimer_ <= 0.0f) statusMsg_ = "Ready";
    }

    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = (dt > 0.0001f && dt < 0.2f) ? dt : (1.0f / 75.0f);
    io.DisplaySize = ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight));

    if (pointerActive && !isGrabbing) {
        io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
        io.AddMousePosEvent(pointerU * static_cast<float>(kWidth),
                            pointerV * static_cast<float>(kHeight));
        io.AddMouseButtonEvent(0, pointerDown);
        if (std::fabs(scrollDeltaY) > 1e-4f) {
            io.AddMouseWheelEvent(0.0f, scrollDeltaY);
        }
    } else {
        io.AddMouseButtonEvent(0, false);
    }

    auto bit = [gamepadMask](int b) -> bool {
        return (gamepadMask & (1u << b)) != 0;
    };
    io.AddKeyEvent(ImGuiKey_GamepadDpadUp, bit(kBitUp));
    io.AddKeyEvent(ImGuiKey_GamepadDpadDown, bit(kBitDown));
    io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, bit(kBitLeft));
    io.AddKeyEvent(ImGuiKey_GamepadDpadRight, bit(kBitRight));
    io.AddKeyEvent(ImGuiKey_GamepadFaceDown, bit(kBitB));
    io.AddKeyEvent(ImGuiKey_GamepadFaceRight, bit(kBitA));
    io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, bit(kBitY));
    io.AddKeyEvent(ImGuiKey_GamepadFaceUp, bit(kBitX));
    io.AddKeyEvent(ImGuiKey_GamepadL1, bit(kBitL1));
    io.AddKeyEvent(ImGuiKey_GamepadR1, bit(kBitR1));
    io.AddKeyEvent(ImGuiKey_GamepadStart, bit(kBitStart));
    io.AddKeyEvent(ImGuiKey_GamepadBack, bit(kBitSelect));

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight)), ImGuiCond_Always);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoCollapse;

    if (ImGui::Begin("Retro Daydream  (Drag Title Bar to Move)", nullptr, flags)) {
        if (ImGui::BeginTabBar("MainTabs")) {
            if (ImGui::TabItemButton("  [o]  ", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
                actions.takeScreenshot = true;
            }
            {
                ImVec2 rMin = ImGui::GetItemRectMin();
                ImVec2 rMax = ImGui::GetItemRectMax();
                ImVec2 c((rMin.x + rMax.x) * 0.5f, (rMin.y + rMax.y) * 0.5f);
                ImDrawList* dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(rMin, rMax, IM_COL32(36, 56, 92, 230), 6.0f);
                dl->AddRect(ImVec2(c.x - 14.0f, c.y - 9.0f), ImVec2(c.x + 14.0f, c.y + 11.0f), IM_COL32(220, 240, 255, 255), 3.0f, 0, 2.2f);
                dl->AddRectFilled(ImVec2(c.x - 6.0f, c.y - 13.0f), ImVec2(c.x + 6.0f, c.y - 9.0f), IM_COL32(220, 240, 255, 255), 2.0f);
                dl->AddCircle(ImVec2(c.x, c.y + 1.0f), 5.5f, IM_COL32(90, 210, 255, 255), 16, 2.2f);
            }
            if (ImGui::BeginTabItem("Library")) {
                if (ImGui::Button("Rescan ROMs")) {
                    actions.rescanRoms = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Close Menu")) {
                    actions.closeMenu = true;
                }
                ImGui::Separator();

                ImGui::BeginChild("RomList", ImVec2(0.0f, -44.0f), true);
                if (roms.empty()) {
                    ImGui::TextWrapped("No ROMs found under /sdcard/RetroDaydream/roms/{snes,genesis,nes,ps1}");
                } else {
                    for (int i = 0; i < static_cast<int>(roms.size()); ++i) {
                        ImGui::PushID(i);
                        bool selected = (i == activeRomIdx);
                        std::string label = roms[i].label;
                        if (label.size() > 46) {
                            label = label.substr(0, 43) + "...";
                        }
                        std::string text = "[" + roms[i].systemTag + "] " + label;
                        if (ImGui::Selectable(text.c_str(), selected)) {
                            actions.loadRomIdx = i;
                            actions.closeMenu = true;
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Game")) {
                if (activeRomIdx >= 0 && activeRomIdx < static_cast<int>(roms.size())) {
                    ImGui::Text("Playing: [%s] %s",
                                roms[activeRomIdx].systemTag.c_str(),
                                roms[activeRomIdx].label.c_str());
                } else {
                    ImGui::Text("No game loaded");
                }
                ImGui::Separator();

                if (ImGui::Button("Resume", ImVec2(170, 0))) {
                    actions.closeMenu = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Reset Game", ImVec2(170, 0))) {
                    actions.resetGame = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Screenshot", ImVec2(170, 0))) {
                    actions.takeScreenshot = true;
                    actions.closeMenu = true;
                }

                ImGui::Spacing();
                ImGui::Text("Save State (Active Hotkey Slot: %d):", state.activeSaveSlot);
                for (int slot = 1; slot <= 5; ++slot) {
                    if (slot > 1) ImGui::SameLine();
                    std::string lbl = "Save " + std::to_string(slot);
                    if (ImGui::Button(lbl.c_str(), ImVec2(130, 0))) {
                        actions.saveSlot = slot;
                    }
                }

                ImGui::Spacing();
                ImGui::Text("Load State:");
                for (int slot = 1; slot <= 5; ++slot) {
                    if (slot > 1) ImGui::SameLine();
                    std::string lbl = "Load " + std::to_string(slot);
                    if (ImGui::Button(lbl.c_str(), ImVec2(130, 0))) {
                        actions.loadSlot = slot;
                    }
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Checkbox("Lightgun Mode", &state.lightgunMode);
                ImGui::SameLine();
                ImGui::Checkbox("Show Crosshair", &state.lightgunCrosshair);

                auto drawPortPicker = [&](int portIdx,
                                          const char* label,
                                          const std::vector<ControllerDeviceOption>& devs,
                                          unsigned curId) {
                    if (devs.empty()) return;
                    int curIdx = 0;
                    for (int i = 0; i < static_cast<int>(devs.size()); ++i) {
                        if (devs[i].id == curId) {
                            curIdx = i;
                            break;
                        }
                    }
                    ImGui::PushID(portIdx + 500);
                    ImGui::Text("%s", label);
                    ImGui::SameLine();
                    int n = static_cast<int>(devs.size());
                    if (ImGui::Button("<", ImVec2(42, 0))) {
                        actions.setPortIdx = portIdx;
                        actions.setPortDeviceId = devs[(curIdx - 1 + n) % n].id;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button(devs[curIdx].desc.c_str(), ImVec2(240, 0))) {
                        actions.setPortIdx = portIdx;
                        actions.setPortDeviceId = devs[(curIdx + 1) % n].id;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button(">", ImVec2(42, 0))) {
                        actions.setPortIdx = portIdx;
                        actions.setPortDeviceId = devs[(curIdx + 1) % n].id;
                    }
                    ImGui::PopID();
                };
                drawPortPicker(0, "Port 1:", port0Devices, port0Selected);
                drawPortPicker(1, "Port 2:", port1Devices, port1Selected);
                ImGui::TextWrapped("Lightgun: Click=Shoot, Offscreen/Bottom=Reload, Top=Start, L/R=Aux A/B");
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Display & Room")) {
                ImGui::BeginChild("DisplayScroll", ImVec2(0.0f, -44.0f), false);

                ImGui::Text("Environment:");
                int env = static_cast<int>(state.envMode);
                if (ImGui::RadioButton("Lounge", &env, 0)) {
                    state.envMode = EnvMode::LOUNGE;
                    actions.envModeChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("Neon Lounge", &env, 1)) {
                    state.envMode = EnvMode::NEON_BEDROOM;
                    actions.envModeChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("Void", &env, 2)) {
                    state.envMode = EnvMode::VOID;
                    actions.envModeChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("Passthrough", &env, 3)) {
                    state.envMode = EnvMode::PASSTHROUGH;
                    actions.envModeChanged = true;
                }

                ImGui::Spacing();
                ImGui::Text("Screen:");
                int scr = static_cast<int>(state.screenMode);
                if (ImGui::RadioButton("Curved CRT", &scr, 0)) {
                    state.screenMode = ScreenMode::CRT_TV;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("Flat Projector", &scr, 1)) {
                    state.screenMode = ScreenMode::PROJECTOR;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("No Screen", &scr, 2)) {
                    state.screenMode = ScreenMode::NONE;
                }

                ImGui::Checkbox("CRT Scanlines", &state.crtScanlines);
                ImGui::SameLine();
                ImGui::Checkbox("Face Me on Drag", &state.faceOnDrag);
                ImGui::Checkbox("Spatial Audio (TV-Anchored)", &state.spatialAudio);
                ImGui::SameLine();
                ImGui::Checkbox("TV Move / Rotate Mode (Outside Menu)", &state.tvMoveMode);

                float horizDist = std::hypot(state.tvCenter.x, state.tvCenter.z);
                if (ImGui::SliderFloat("Distance (m)", &horizDist, 1.0f, 4.5f, "%.2f")) {
                    float cur = std::hypot(state.tvCenter.x, state.tvCenter.z);
                    if (cur > 0.01f) {
                        float k = horizDist / cur;
                        state.tvCenter.x *= k;
                        state.tvCenter.z *= k;
                    } else {
                        state.tvCenter.z = -horizDist;
                    }
                }
                ImGui::SliderFloat("Scale", &state.tvScale, 0.5f, 2.5f, "%.2fx");
                ImGui::SliderFloat("Height (m)", &state.tvCenter.y, -0.8f, 1.5f, "%.2f");

                constexpr float kRadToDeg = 57.2957795f;
                constexpr float kDegToRad = 0.0174532925f;
                float yawDeg = state.tvYaw * kRadToDeg;
                if (ImGui::SliderFloat("TV Yaw (deg)", &yawDeg, -180.0f, 180.0f, "%.0f")) {
                    state.tvYaw = yawDeg * kDegToRad;
                }
                float pitchDeg = state.tvPitch * kRadToDeg;
                if (ImGui::SliderFloat("TV Pitch (deg)", &pitchDeg, -75.0f, 75.0f, "%.0f")) {
                    state.tvPitch = pitchDeg * kDegToRad;
                }

                if (ImGui::Button("Reset TV Position")) {
                    actions.recenterTv = true;
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Text("Room Profiles (Saves TV, Menu & Room):");
                for (int slot = 1; slot <= 4; ++slot) {
                    if (slot > 1) ImGui::SameLine();
                    std::string lbl = "Save P" + std::to_string(slot);
                    if (ImGui::Button(lbl.c_str(), ImVec2(145, 0))) {
                        actions.saveProfileSlot = slot;
                    }
                }
                for (int slot = 1; slot <= 4; ++slot) {
                    if (slot > 1) ImGui::SameLine();
                    std::string lbl = "Load P" + std::to_string(slot);
                    if (ImGui::Button(lbl.c_str(), ImVec2(145, 0))) {
                        actions.loadProfileSlot = slot;
                    }
                }
                ImGui::Text("Startup Default:");
                for (int slot = 1; slot <= 4; ++slot) {
                    ImGui::SameLine();
                    std::string lbl = "P" + std::to_string(slot);
                    if (ImGui::RadioButton(lbl.c_str(), &state.defaultProfileSlot, slot)) {
                        actions.setDefaultProfileSlot = slot;
                    }
                }

                ImGui::TextWrapped("Tip: Swipe touchpad while pointing to scroll. Drag cyan (Yaw) / pink (Pitch) handles around TV to rotate.");
                ImGui::EndChild();
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Core Options")) {
                if (ImGui::Button("Save Core Defaults", ImVec2(235, 0))) {
                    actions.saveCoreDefaults = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Save Game Override", ImVec2(245, 0))) {
                    actions.saveGameOverride = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Clear Game", ImVec2(165, 0))) {
                    actions.clearGameOverride = true;
                }
                ImGui::Text("Some options (like PS1 BIOS logo) apply after Reset Game.");
                ImGui::Separator();

                ImGui::BeginChild("CoreOptsScroll", ImVec2(0.0f, -44.0f), false);
                if (coreOptions.empty()) {
                    ImGui::Text("No options exposed by current core.");
                } else {
                    for (int i = 0; i < static_cast<int>(coreOptions.size()); ++i) {
                        const auto& opt = coreOptions[i];
                        if (opt.values.empty()) continue;
                        ImGui::PushID(i);
                        int n = static_cast<int>(opt.values.size());
                        if (ImGui::Button("<", ImVec2(42, 0))) {
                            actions.setOptKey = opt.key;
                            actions.setOptValIdx = (opt.selectedIdx - 1 + n) % n;
                        }
                        ImGui::SameLine();
                        std::string valLabel = opt.values[opt.selectedIdx];
                        if (ImGui::Button(valLabel.c_str(), ImVec2(170, 0))) {
                            actions.setOptKey = opt.key;
                            actions.setOptValIdx = (opt.selectedIdx + 1) % n;
                        }
                        ImGui::SameLine();
                        if (ImGui::Button(">", ImVec2(42, 0))) {
                            actions.setOptKey = opt.key;
                            actions.setOptValIdx = (opt.selectedIdx + 1) % n;
                        }
                        ImGui::SameLine();
                        ImGui::TextWrapped("%s", opt.desc.c_str());
                        ImGui::PopID();
                    }
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        ImGui::SetCursorPosY(static_cast<float>(kHeight) - 38.0f);
        ImGui::Separator();
        ImGui::Text("Status: %s   |   Menu: App Btn or L1+R1+Start", statusMsg_.c_str());
    }
    ImGui::End();

    ImGui::Render();

    GLint prevFbo = 0;
    GLint prevViewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, kWidth, kHeight);
    glDisable(GL_DEPTH_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glEnable(GL_DEPTH_TEST);

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);

    return actions;
}

}  // namespace retro
