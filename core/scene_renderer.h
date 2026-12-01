#pragma once

#include "app_state.h"
#include "vec_math.h"

namespace retro {

class SceneRenderer {
public:
    SceneRenderer() = default;
    ~SceneRenderer();

    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    bool init();
    void destroy();

    void clearFrame(EnvMode mode);
    void updateVideoFrame(const uint8_t* rgba, int width, int height);
    void renderEye(const Mat4& viewProj, const AppState& state, float timeSeconds);
    void renderMenuQuad(const Mat4& viewProj, const AppState& state, unsigned int menuTexId);
    void renderToastQuad(const Mat4& eyeProjView, unsigned int texId);

private:
    bool buildShaders();
    void buildMeshes();
    void buildTestPatternTexture();

    unsigned int crtProg_ = 0;
    int crtMvpLoc_ = -1;
    int crtTexLoc_ = -1;
    int crtTimeLoc_ = -1;
    int crtScanlinesLoc_ = -1;
    int crtCurvatureLoc_ = -1;

    unsigned int uiProg_ = 0;
    int uiMvpLoc_ = -1;
    int uiTexLoc_ = -1;

    unsigned int solidProg_ = 0;
    int solidMvpLoc_ = -1;
    int solidColorLoc_ = -1;

    unsigned int floorProg_ = 0;
    int floorMvpLoc_ = -1;
    int floorGlowLoc_ = -1;
    int floorNeonLoc_ = -1;

    unsigned int crtVao_ = 0, crtVbo_ = 0, crtIbo_ = 0;
    int crtIndexCount_ = 0;

    unsigned int projectorVao_ = 0, projectorVbo_ = 0;
    unsigned int uiQuadVao_ = 0, uiQuadVbo_ = 0;

    unsigned int bezelVao_ = 0, bezelVbo_ = 0, bezelIbo_ = 0;
    int bezelIndexCount_ = 0;

    unsigned int floorVao_ = 0, floorVbo_ = 0;
    unsigned int roomVao_ = 0, roomVbo_ = 0;
    unsigned int neonRoomVao_ = 0, neonRoomVbo_ = 0;
    int neonRoomVertCount_ = 0;
    unsigned int neonPinkVao_ = 0, neonPinkVbo_ = 0;
    int neonPinkVertCount_ = 0;
    unsigned int neonCyanVao_ = 0, neonCyanVbo_ = 0;
    int neonCyanVertCount_ = 0;
    unsigned int handleVao_ = 0, handleVbo_ = 0, handleIbo_ = 0;
    unsigned int lineVao_ = 0, lineVbo_ = 0;
    unsigned int reticleVao_ = 0, reticleVbo_ = 0;

    unsigned int testTex_ = 0;
    int texW_ = 0;
    int texH_ = 0;
};

}  // namespace retro
