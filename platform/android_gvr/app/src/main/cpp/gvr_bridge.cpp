#include <GLES3/gl3.h>
#include <android/log.h>
#include <dirent.h>
#include <jni.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <memory>
#include <string>
#include <vector>

#include "app_state.h"
#include "libretro_host.h"
#include "opensl_audio.h"
#include "scene_renderer.h"
#include "vec_math.h"
#include "vr/gvr/capi/include/gvr.h"
#include "vr/gvr/capi/include/gvr_beta.h"
#include "vr/gvr/capi/include/gvr_controller.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RetroDaydream", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RetroDaydream", __VA_ARGS__)

namespace {

constexpr float kZNear = 0.05f;
constexpr float kZFar = 30.0f;
constexpr uint64_t kPredictionTimeNanos = 50000000;  // 50 ms

struct RomEntry {
    std::string romPath;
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
            found.push_back(dir + "/" + name);
        }
    }
    closedir(d);
    std::sort(found.begin(), found.end());
    for (auto& p : found) {
        out.push_back({std::move(p), coreSoName});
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
        libretro_.setAudioCallback([this](const int16_t* samples, size_t frames, double rate) {
            audio_.pushSamples(samples, frames, rate);
        });

        scanRoms();
        if (!roms_.empty()) {
            loadRomIndex(0);
        } else {
            LOGI("No ROMs found in /sdcard/RetroDaydream/roms/*");
        }
    }

    ~RetroDaydreamApp() {
        libretro_.unload();
        audio_.destroy();
        if (seeThroughConfig_) {
            gvr_beta_see_through_config_destroy(&seeThroughConfig_);
        }
    }

    void setGamepadMask(uint32_t mask) {
        libretro_.setJoypadMask(mask);
    }

    void onSurfaceCreated() {
        gvrApi_->InitializeGl();
        if (!renderer_.init()) {
            LOGE("SceneRenderer::init failed!");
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
        gvrApi_->ResumeTracking();
        if (controllerApi_) controllerApi_->Resume();
        libretro_.setPaused(false);
        applySeeThroughMode();
    }

    void onPause() {
        libretro_.setPaused(true);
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

        updateController(headPose);

        viewportList_->SetToRecommendedBufferViewports();
        viewportList_->GetBufferViewport(0, viewportLeft_.get());
        viewportList_->GetBufferViewport(1, viewportRight_.get());

        gvr::Frame frame = swapChain_->AcquireFrame();
        frame.BindBuffer(0);

        renderer_.clearFrame(state_.envMode);

        renderEye(GVR_LEFT_EYE, *viewportLeft_, headPose, totalTime);
        renderEye(GVR_RIGHT_EYE, *viewportRight_, headPose, totalTime);

        frame.Unbind();
        frame.Submit(*viewportList_, headPose);
    }

private:
    void scanRoms() {
        roms_.clear();
        scanFolder("/sdcard/RetroDaydream/roms/snes", {".zip", ".sfc", ".smc"}, "libretro_snes9x.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/genesis", {".zip", ".md", ".gen", ".bin"}, "libretro_genesis_plus_gx.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/nes", {".zip", ".nes"}, "libretro_fceumm.so", roms_);
        scanFolder("/sdcard/RetroDaydream/roms/ps1", {".chd", ".cue", ".m3u"}, "libretro_pcsx_rearmed.so", roms_);
        LOGI("Scanned %zu ROM(s)", roms_.size());
    }

    void loadRomIndex(size_t idx) {
        if (roms_.empty()) return;
        currentRomIdx_ = idx % roms_.size();
        const auto& entry = roms_[currentRomIdx_];
        std::string corePath = nativeLibDir_ + "/" + entry.coreSoName;
        audio_.clear();
        if (!libretro_.loadGame(corePath, entry.romPath)) {
            LOGE("Failed to load ROM %s with %s", entry.romPath.c_str(), corePath.c_str());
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

    void updateController(const gvr::Mat4f& headPose) {
        if (!controllerApi_) return;
        controllerState_.Update(*controllerApi_);
        state_.controllerConnected =
            (controllerState_.GetConnectionState() == GVR_CONTROLLER_CONNECTED);

        if (!state_.controllerConnected) return;

        // App button cycles EnvMode: LOUNGE -> VOID -> PASSTHROUGH -> LOUNGE.
        if (controllerState_.GetButtonDown(GVR_CONTROLLER_BUTTON_APP)) {
            int next = (static_cast<int>(state_.envMode) + 1) % 3;
            state_.envMode = static_cast<retro::EnvMode>(next);
            applySeeThroughMode();
            LOGI("EnvMode switched to %d", next);
        }

        // Touchpad click triggers pulse; clicking right edge (>0.7) cycles test ROMs in M2.1.
        if (controllerState_.GetButtonDown(GVR_CONTROLLER_BUTTON_CLICK)) {
            state_.triggerPulse = 0.25f;
            if (controllerState_.IsTouching() && controllerState_.GetTouchPos().x > 0.7f && roms_.size() > 1) {
                loadRomIndex(currentRomIdx_ + 1);
            } else if (state_.hitTv) {
                LOGI("Trigger hit TV at UV=(%.3f, %.3f)", state_.hitU, state_.hitV);
            }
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
        state_.hitTv = retro::intersectRayQuadZ(
            state_.controllerRay,
            state_.tvCenter,
            state_.tvWidth,
            state_.tvHeight,
            state_.hitPoint,
            state_.hitU,
            state_.hitV);
    }

    void renderEye(gvr::Eye eye,
                   const gvr::BufferViewport& viewport,
                   const gvr::Mat4f& headPose,
                   float totalTime) {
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
    retro::AppState state_;
    retro::OpenSlAudio audio_;
    retro::LibretroHost libretro_;

    std::vector<RomEntry> roms_;
    size_t currentRomIdx_ = 0;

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

}  // extern "C"
