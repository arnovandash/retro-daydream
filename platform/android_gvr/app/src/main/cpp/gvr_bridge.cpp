#include <GLES3/gl3.h>
#include <android/log.h>
#include <jni.h>

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "app_controller.h"
#include "opensl_audio.h"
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

class RetroDaydreamGvrBridge {
public:
    RetroDaydreamGvrBridge(gvr_context* gvrContext, std::string nativeLibDir)
        : context_(gvrContext),
          gvrApi_(gvr::GvrApi::WrapNonOwned(gvrContext)),
          seeThroughConfig_(gvr_beta_see_through_config_create(gvrContext)),
          app_(std::move(nativeLibDir),
               "/sdcard/RetroDaydream",
               seeThroughConfig_ != nullptr,
               makeCallbacks()) {
        audio_.init();
    }

    ~RetroDaydreamGvrBridge() {
        app_.destroy();
        audio_.destroy();
        if (seeThroughConfig_) {
            gvr_beta_see_through_config_destroy(&seeThroughConfig_);
        }
    }

    void showToast(const std::string& msg) { app_.showToast(msg); }
    void rescanRoms() { app_.rescanRoms(true); }
    void setGamepadMask(uint32_t mask) { app_.setGamepadMask(mask); }

    void onResume() {
        gvrApi_->ResumeTracking();
        if (controllerApi_) controllerApi_->Resume();
        app_.onResume();
    }

    void onPause() {
        app_.onPause();
        gvrApi_->PauseTracking();
        if (controllerApi_) controllerApi_->Pause();
    }

    void onSurfaceCreated() {
        gvrApi_->InitializeGl();
        app_.initGl();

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

        applySeeThroughMode(app_.state().envMode);
        LOGI("Surface created: renderSize=%dx%d", renderSize_.width, renderSize_.height);
    }

    void onDrawFrame() {
        if (!swapChain_) return;

        gvr::ClockTimePoint targetTime = gvr::GvrApi::GetTimePointNow();
        targetTime.monotonic_system_time_nanos += kPredictionTimeNanos;
        gvr::Mat4f headPose = gvrApi_->GetHeadSpaceFromStartSpaceRotation(targetTime);

        retro::WandInput wand = pollWand(headPose);
        app_.updateFrame(toMat4(headPose), wand);

        bool drawToast = app_.hasActiveToast();

        viewportList_->SetToRecommendedBufferViewports();
        viewportList_->GetBufferViewport(0, viewportLeft_.get());
        viewportList_->GetBufferViewport(1, viewportRight_.get());

        gvr::Frame frame = swapChain_->AcquireFrame();
        frame.BindBuffer(0);

        app_.clearFrame();

        renderEye(GVR_LEFT_EYE, *viewportLeft_, headPose, false);
        if (app_.consumePendingScreenshot()) {
            captureScreenshot(*viewportLeft_);
        }
        if (drawToast) {
            renderEyeToast(GVR_LEFT_EYE, *viewportLeft_);
        }

        renderEye(GVR_RIGHT_EYE, *viewportRight_, headPose, drawToast);

        frame.Unbind();
        frame.Submit(*viewportList_, headPose);
    }

private:
    retro::PlatformCallbacks makeCallbacks() {
        retro::PlatformCallbacks cb;
        cb.pushAudio = [this](const int16_t* samples, size_t frames, double rate) {
            audio_.pushSamples(samples, frames, rate);
        };
        cb.clearAudio = [this]() {
            audio_.clear();
        };
        cb.setSpatialAudio = [this](const retro::SpatialAudioTarget& t) {
            retro::OpenSlAudio::SpatialParams sp;
            sp.enabled = t.enabled;
            sp.roomWet = t.roomWet;
            std::memcpy(sp.spkL, t.spkL, sizeof(sp.spkL));
            std::memcpy(sp.spkR, t.spkR, sizeof(sp.spkR));
            audio_.setSpatialParams(sp);
        };
        cb.setSeeThroughMode = [this](retro::EnvMode mode) {
            applySeeThroughMode(mode);
        };
        return cb;
    }

    retro::WandInput pollWand(const gvr::Mat4f& headPose) {
        retro::WandInput wand;
        if (!controllerApi_) return wand;

        controllerState_.Update(*controllerApi_);
        wand.connected = (controllerState_.GetConnectionState() == GVR_CONTROLLER_CONNECTED);
        if (!wand.connected) return wand;

        wand.appButtonDown = controllerState_.GetButtonDown(GVR_CONTROLLER_BUTTON_APP);
        wand.clickDown = controllerState_.GetButtonDown(GVR_CONTROLLER_BUTTON_CLICK);
        wand.clickHeld = controllerState_.GetButtonState(GVR_CONTROLLER_BUTTON_CLICK);
        wand.touching = controllerState_.IsTouching();
        if (wand.touching) {
            auto tp = controllerState_.GetTouchPos();
            wand.touchX = tp.x;
            wand.touchY = tp.y;
        }

        gvr_mat4f headC = headPose;
        controllerApi_->ApplyArmModel(GVR_CONTROLLER_RIGHT_HANDED,
                                      GVR_ARM_MODEL_FOLLOW_GAZE,
                                      headC);

        gvr::Vec3f pos = controllerState_.GetPosition();
        gvr::Quatf q = controllerState_.GetOrientation();
        retro::Quat rq{q.qx, q.qy, q.qz, q.qw};
        wand.origin = {pos.x, pos.y, pos.z};
        wand.dir = retro::normalize(retro::rotateVec(rq, {0.0f, 0.0f, -1.0f}));
        return wand;
    }

    void applySeeThroughMode(retro::EnvMode envMode) {
        if (!seeThroughConfig_) return;
        if (envMode == retro::EnvMode::PASSTHROUGH) {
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

    void setEyeViewport(const gvr::BufferViewport& viewport) const {
        gvr::Rectf uv = viewport.GetSourceUv();
        int x = static_cast<int>(uv.left * renderSize_.width);
        int y = static_cast<int>(uv.bottom * renderSize_.height);
        int w = static_cast<int>((uv.right - uv.left) * renderSize_.width);
        int h = static_cast<int>((uv.top - uv.bottom) * renderSize_.height);
        glViewport(x, y, w, h);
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
        app_.saveScreenshotRgba(pixels.data(), w, h);
    }

    void renderEyeToast(gvr::Eye eye, const gvr::BufferViewport& viewport) {
        setEyeViewport(viewport);
        gvr::Mat4f eyeFromHead = gvrApi_->GetEyeFromHeadMatrix(eye);
        gvr::Mat4f projGvr = perspectiveFromView(viewport.GetSourceFov(), kZNear, kZFar);
        retro::Mat4 eyeProjView = retro::multiply(toMat4(projGvr), toMat4(eyeFromHead));
        app_.renderToastOnly(eyeProjView);
    }

    void renderEye(gvr::Eye eye,
                   const gvr::BufferViewport& viewport,
                   const gvr::Mat4f& headPose,
                   bool drawToast) {
        setEyeViewport(viewport);
        gvr::Mat4f eyeFromHead = gvrApi_->GetEyeFromHeadMatrix(eye);
        gvr::Mat4f projGvr = perspectiveFromView(viewport.GetSourceFov(), kZNear, kZFar);
        retro::Mat4 eyeProjView = retro::multiply(toMat4(projGvr), toMat4(eyeFromHead));
        retro::Mat4 view = retro::multiply(toMat4(eyeFromHead), toMat4(headPose));
        retro::Mat4 viewProj = retro::multiply(toMat4(projGvr), view);
        app_.renderEye(viewProj, eyeProjView, drawToast);
    }

    gvr_context* context_;
    std::unique_ptr<gvr::GvrApi> gvrApi_;
    gvr_beta_see_through_config* seeThroughConfig_ = nullptr;

    std::unique_ptr<gvr::SwapChain> swapChain_;
    std::unique_ptr<gvr::BufferViewportList> viewportList_;
    std::unique_ptr<gvr::BufferViewport> viewportLeft_;
    std::unique_ptr<gvr::BufferViewport> viewportRight_;
    gvr::Sizei renderSize_{1024, 1024};

    std::unique_ptr<gvr::ControllerApi> controllerApi_;
    gvr::ControllerState controllerState_;

    retro::OpenSlAudio audio_;
    retro::AppController app_;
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

    auto* app = new RetroDaydreamGvrBridge(reinterpret_cast<gvr_context*>(nativeGvrContext), std::move(libDir));
    return reinterpret_cast<jlong>(app);
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnResume(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp)->onResume();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnPause(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp)->onPause();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnDestroy(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    delete reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp);
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnSurfaceCreated(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp)->onSurfaceCreated();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeOnDrawFrame(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp)->onDrawFrame();
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeSetGamepadMask(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp, jint mask) {
    if (nativeApp) {
        reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp)->setGamepadMask(static_cast<uint32_t>(mask));
    }
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeShowToast(
        JNIEnv* env, jobject /*thiz*/, jlong nativeApp, jstring message) {
    if (!nativeApp || !message) return;
    const char* chars = env->GetStringUTFChars(message, nullptr);
    if (chars) {
        reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp)->showToast(chars);
        env->ReleaseStringUTFChars(message, chars);
    }
}

JNIEXPORT void JNICALL
Java_com_retrodaydream_app_RetroDaydreamActivity_nativeRescanRoms(
        JNIEnv* /*env*/, jobject /*thiz*/, jlong nativeApp) {
    if (nativeApp) {
        reinterpret_cast<RetroDaydreamGvrBridge*>(nativeApp)->rescanRoms();
    }
}

}  // extern "C"
