#include "vr_menu.h"

#include <GLES3/gl3.h>
#include "imgui.h"
#include "imgui_impl_opengl3.h"

#include <algorithm>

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

MenuActions VrMenu::renderToTexture(
        AppState& state,
        const std::vector<MenuRomItem>& roms,
        int activeRomIdx,
        uint32_t gamepadMask,
        bool pointerActive,
        float pointerU,
        float pointerV,
        bool pointerDown,
        bool isGrabbing,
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
                        bool selected = (i == activeRomIdx);
                        std::string text = "[" + roms[i].systemTag + "] " + roms[i].label;
                        if (ImGui::Selectable(text.c_str(), selected)) {
                            actions.loadRomIdx = i;
                            actions.closeMenu = true;
                        }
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

                if (ImGui::Button("Resume", ImVec2(180, 0))) {
                    actions.closeMenu = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Reset Game", ImVec2(180, 0))) {
                    actions.resetGame = true;
                }

                ImGui::Spacing();
                ImGui::Text("Save State:");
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
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Display & Room")) {
                ImGui::Text("Environment:");
                int env = static_cast<int>(state.envMode);
                if (ImGui::RadioButton("Lounge", &env, 0)) {
                    state.envMode = EnvMode::LOUNGE;
                    actions.envModeChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("Void", &env, 1)) {
                    state.envMode = EnvMode::VOID;
                    actions.envModeChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("Passthrough", &env, 2)) {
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

                float dist = -state.tvCenter.z;
                if (ImGui::SliderFloat("Distance (m)", &dist, 1.2f, 4.5f, "%.2f")) {
                    state.tvCenter.z = -dist;
                }
                ImGui::SliderFloat("Scale", &state.tvScale, 0.6f, 2.2f, "%.2fx");
                ImGui::SliderFloat("Height (m)", &state.tvCenter.y, -0.6f, 0.8f, "%.2f");

                if (ImGui::Button("Reset TV Position")) {
                    actions.recenterTv = true;
                }
                ImGui::TextWrapped("Tip: Grab TV with wand click to move; slide up/down = depth, left/right = scale.");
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
