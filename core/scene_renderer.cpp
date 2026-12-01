#include "scene_renderer.h"

#include <GLES3/gl3.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace retro {

namespace {

constexpr int kCrtGridX = 16;
constexpr int kCrtGridY = 12;

const char* kCrtVertSrc = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
uniform mat4 uMvp;
out vec2 vUv;
void main() {
    vUv = aUv;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kCrtFragSrc = R"(#version 300 es
precision mediump float;
in vec2 vUv;
uniform sampler2D uTex;
uniform float uTime;
uniform float uScanlines;
uniform float uCurvature;
out vec4 fragColor;

void main() {
    vec2 centered = vUv * 2.0 - 1.0;
    float r2 = dot(centered, centered);
    vec2 uv = centered * (1.0 + 0.045 * uCurvature * r2) * 0.5 + 0.5;

    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        fragColor = vec4(0.02, 0.02, 0.025, 1.0);
        return;
    }

    vec3 col = texture(uTex, uv).rgb;
    float scan = mix(1.0, 0.88 + 0.12 * sin(uv.y * 240.0 * 3.14159265 * 2.0), uScanlines);
    float mask = mix(1.0, 0.95 + 0.05 * sin(uv.x * 320.0 * 3.14159265 * 2.0), uScanlines);
    float vig = mix(1.0, clamp(1.0 - 0.18 * r2, 0.0, 1.0), uCurvature);
    float flicker = mix(1.0, 0.99 + 0.01 * sin(uTime * 12.0), uCurvature);
    fragColor = vec4(col * scan * mask * vig * flicker, 1.0);
}
)";

const char* kUiFragSrc = R"(#version 300 es
precision mediump float;
in vec2 vUv;
uniform sampler2D uTex;
out vec4 fragColor;
void main() {
    fragColor = texture(uTex, vUv);
}
)";

const char* kSolidVertSrc = R"(#version 300 es
layout(location = 0) in vec3 aPos;
uniform mat4 uMvp;
void main() {
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kSolidFragSrc = R"(#version 300 es
precision mediump float;
uniform vec4 uColor;
out vec4 fragColor;
void main() {
    fragColor = uColor;
}
)";

const char* kFloorVertSrc = R"(#version 300 es
layout(location = 0) in vec3 aPos;
uniform mat4 uMvp;
out vec3 vWorld;
void main() {
    vWorld = aPos;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kFloorFragSrc = R"(#version 300 es
precision mediump float;
in vec3 vWorld;
uniform float uGlow;
out vec4 fragColor;

void main() {
    vec2 gx = abs(fract(vWorld.xz * 1.0 - 0.5) - 0.5) / fwidth(vWorld.xz * 1.0);
    float line = 1.0 - min(min(gx.x, gx.y), 1.0);

    float distTv = length(vWorld.xz - vec2(0.0, -2.0));
    float bounce = exp(-distTv * 0.45) * 0.18 * uGlow;

    float distOrigin = length(vWorld.xz);
    float fade = clamp(1.0 - distOrigin / 10.0, 0.0, 1.0);

    vec3 base = vec3(0.025, 0.027, 0.036);
    vec3 gridCol = vec3(0.08, 0.10, 0.15) * line * 0.45;
    vec3 glowCol = vec3(0.35, 0.45, 0.65) * bounce;
    fragColor = vec4((base + gridCol + glowCol) * fade, 1.0);
}
)";

unsigned int compileShader(GLenum type, const char* src) {
    unsigned int s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    int ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(s);
        return 0;
    }
    return s;
}

unsigned int linkProgram(const char* vs, const char* fs) {
    unsigned int v = compileShader(GL_VERTEX_SHADER, vs);
    unsigned int f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) {
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        return 0;
    }
    unsigned int p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    int ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

}  // namespace

SceneRenderer::~SceneRenderer() {
    destroy();
}

bool SceneRenderer::init() {
    if (!buildShaders()) return false;
    buildMeshes();
    buildTestPatternTexture();
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    return true;
}

void SceneRenderer::destroy() {
    auto delProg = [](unsigned int& p) { if (p) { glDeleteProgram(p); p = 0; } };
    auto delVao = [](unsigned int& v) { if (v) { glDeleteVertexArrays(1, &v); v = 0; } };
    auto delBuf = [](unsigned int& b) { if (b) { glDeleteBuffers(1, &b); b = 0; } };

    delProg(crtProg_);
    delProg(uiProg_);
    delProg(solidProg_);
    delProg(floorProg_);

    delVao(crtVao_); delBuf(crtVbo_); delBuf(crtIbo_);
    delVao(projectorVao_); delBuf(projectorVbo_);
    delVao(uiQuadVao_); delBuf(uiQuadVbo_);
    delVao(bezelVao_); delBuf(bezelVbo_); delBuf(bezelIbo_);
    delVao(floorVao_); delBuf(floorVbo_);
    delVao(roomVao_); delBuf(roomVbo_);
    delVao(lineVao_); delBuf(lineVbo_);
    delVao(reticleVao_); delBuf(reticleVbo_);

    if (testTex_) {
        glDeleteTextures(1, &testTex_);
        testTex_ = 0;
    }
}

bool SceneRenderer::buildShaders() {
    crtProg_ = linkProgram(kCrtVertSrc, kCrtFragSrc);
    uiProg_ = linkProgram(kCrtVertSrc, kUiFragSrc);
    solidProg_ = linkProgram(kSolidVertSrc, kSolidFragSrc);
    floorProg_ = linkProgram(kFloorVertSrc, kFloorFragSrc);
    if (!crtProg_ || !uiProg_ || !solidProg_ || !floorProg_) return false;

    crtMvpLoc_ = glGetUniformLocation(crtProg_, "uMvp");
    crtTexLoc_ = glGetUniformLocation(crtProg_, "uTex");
    crtTimeLoc_ = glGetUniformLocation(crtProg_, "uTime");
    crtScanlinesLoc_ = glGetUniformLocation(crtProg_, "uScanlines");
    crtCurvatureLoc_ = glGetUniformLocation(crtProg_, "uCurvature");

    uiMvpLoc_ = glGetUniformLocation(uiProg_, "uMvp");
    uiTexLoc_ = glGetUniformLocation(uiProg_, "uTex");

    solidMvpLoc_ = glGetUniformLocation(solidProg_, "uMvp");
    solidColorLoc_ = glGetUniformLocation(solidProg_, "uColor");

    floorMvpLoc_ = glGetUniformLocation(floorProg_, "uMvp");
    floorGlowLoc_ = glGetUniformLocation(floorProg_, "uGlow");
    return true;
}

void SceneRenderer::buildMeshes() {
    struct VertUv { float x, y, z, u, v; };
    std::vector<VertUv> crtVerts;
    std::vector<uint16_t> crtIdx;

    for (int iy = 0; iy <= kCrtGridY; ++iy) {
        float fy = static_cast<float>(iy) / kCrtGridY;
        float ny = fy * 2.0f - 1.0f;
        for (int ix = 0; ix <= kCrtGridX; ++ix) {
            float fx = static_cast<float>(ix) / kCrtGridX;
            float nx = fx * 2.0f - 1.0f;
            float bulge = 0.055f * (1.0f - 0.5f * (nx * nx + ny * ny));
            crtVerts.push_back({
                nx * 0.8f,
                ny * 0.6f,
                bulge,
                fx,
                1.0f - fy,
            });
        }
    }

    for (int iy = 0; iy < kCrtGridY; ++iy) {
        for (int ix = 0; ix < kCrtGridX; ++ix) {
            uint16_t a = static_cast<uint16_t>(iy * (kCrtGridX + 1) + ix);
            uint16_t b = static_cast<uint16_t>(a + 1);
            uint16_t c = static_cast<uint16_t>(a + (kCrtGridX + 1));
            uint16_t d = static_cast<uint16_t>(c + 1);
            crtIdx.push_back(a); crtIdx.push_back(b); crtIdx.push_back(d);
            crtIdx.push_back(a); crtIdx.push_back(d); crtIdx.push_back(c);
        }
    }
    crtIndexCount_ = static_cast<int>(crtIdx.size());

    glGenVertexArrays(1, &crtVao_);
    glGenBuffers(1, &crtVbo_);
    glGenBuffers(1, &crtIbo_);
    glBindVertexArray(crtVao_);
    glBindBuffer(GL_ARRAY_BUFFER, crtVbo_);
    glBufferData(GL_ARRAY_BUFFER, crtVerts.size() * sizeof(VertUv), crtVerts.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, crtIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, crtIdx.size() * sizeof(uint16_t), crtIdx.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(VertUv), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(VertUv), reinterpret_cast<void*>(3 * sizeof(float)));

    const float bw = 0.90f, bh = 0.70f, bzFront = 0.01f, bzBack = -0.55f;
    const float bezelVerts[] = {
        -bw, -bh, bzFront,  bw, -bh, bzFront,  bw,  bh, bzFront, -bw,  bh, bzFront,
        -bw, -bh, bzBack,   bw, -bh, bzBack,   bw,  bh, bzBack,  -bw,  bh, bzBack,
    };
    const uint16_t bezelIdx[] = {
        0, 1, 2,  0, 2, 3,
        4, 6, 5,  4, 7, 6,
        0, 4, 5,  0, 5, 1,
        3, 2, 6,  3, 6, 7,
        0, 3, 7,  0, 7, 4,
        1, 5, 6,  1, 6, 2,
    };
    bezelIndexCount_ = 36;

    glGenVertexArrays(1, &bezelVao_);
    glGenBuffers(1, &bezelVbo_);
    glGenBuffers(1, &bezelIbo_);
    glBindVertexArray(bezelVao_);
    glBindBuffer(GL_ARRAY_BUFFER, bezelVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(bezelVerts), bezelVerts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bezelIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(bezelIdx), bezelIdx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    const float fy = -1.25f, fs = 8.0f;
    const float floorVerts[] = {
        -fs, fy, -fs,   fs, fy, -fs,   fs, fy,  fs,
        -fs, fy, -fs,   fs, fy,  fs,  -fs, fy,  fs,
    };
    glGenVertexArrays(1, &floorVao_);
    glGenBuffers(1, &floorVbo_);
    glBindVertexArray(floorVao_);
    glBindBuffer(GL_ARRAY_BUFFER, floorVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(floorVerts), floorVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    const float wy0 = -1.25f, wy1 = 2.4f, wx = 4.5f, wzFront = -4.2f, wzBack = 3.5f;
    const float roomVerts[] = {
        -wx, wy0, wzFront,   wx, wy0, wzFront,   wx, wy1, wzFront,
        -wx, wy0, wzFront,   wx, wy1, wzFront,  -wx, wy1, wzFront,
        -wx, wy0, wzBack,   -wx, wy0, wzFront,  -wx, wy1, wzFront,
        -wx, wy0, wzBack,   -wx, wy1, wzFront,  -wx, wy1, wzBack,
         wx, wy0, wzFront,   wx, wy0, wzBack,    wx, wy1, wzBack,
         wx, wy0, wzFront,   wx, wy1, wzBack,    wx, wy1, wzFront,
    };
    glGenVertexArrays(1, &roomVao_);
    glGenBuffers(1, &roomVbo_);
    glBindVertexArray(roomVao_);
    glBindBuffer(GL_ARRAY_BUFFER, roomVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(roomVerts), roomVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    glGenVertexArrays(1, &lineVao_);
    glGenBuffers(1, &lineVbo_);
    glBindVertexArray(lineVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
    glBufferData(GL_ARRAY_BUFFER, 6 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    const float retVerts[] = {
        -1.0f, -1.0f, 0.0f,   1.0f, -1.0f, 0.0f,   1.0f,  1.0f, 0.0f,
        -1.0f, -1.0f, 0.0f,   1.0f,  1.0f, 0.0f,  -1.0f,  1.0f, 0.0f,
    };
    glGenVertexArrays(1, &reticleVao_);
    glGenBuffers(1, &reticleVbo_);
    glBindVertexArray(reticleVao_);
    glBindBuffer(GL_ARRAY_BUFFER, reticleVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(retVerts), retVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    // 7. Flat 4:3 projector quad (1.6m x 1.2m).
    const VertUv projVerts[] = {
        {-0.8f, -0.6f, 0.0f, 0.0f, 1.0f},
        { 0.8f, -0.6f, 0.0f, 1.0f, 1.0f},
        { 0.8f,  0.6f, 0.0f, 1.0f, 0.0f},
        {-0.8f, -0.6f, 0.0f, 0.0f, 1.0f},
        { 0.8f,  0.6f, 0.0f, 1.0f, 0.0f},
        {-0.8f,  0.6f, 0.0f, 0.0f, 0.0f},
    };
    glGenVertexArrays(1, &projectorVao_);
    glGenBuffers(1, &projectorVbo_);
    glBindVertexArray(projectorVao_);
    glBindBuffer(GL_ARRAY_BUFFER, projectorVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(projVerts), projVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(VertUv), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(VertUv), reinterpret_cast<void*>(3 * sizeof(float)));

    // 8. Unit UI quad (-0.5..0.5) for ImGui FBO (OpenGL FBO UV y=0 is bottom).
    const VertUv uiVerts[] = {
        {-0.5f, -0.5f, 0.0f, 0.0f, 0.0f},
        { 0.5f, -0.5f, 0.0f, 1.0f, 0.0f},
        { 0.5f,  0.5f, 0.0f, 1.0f, 1.0f},
        {-0.5f, -0.5f, 0.0f, 0.0f, 0.0f},
        { 0.5f,  0.5f, 0.0f, 1.0f, 1.0f},
        {-0.5f,  0.5f, 0.0f, 0.0f, 1.0f},
    };
    glGenVertexArrays(1, &uiQuadVao_);
    glGenBuffers(1, &uiQuadVbo_);
    glBindVertexArray(uiQuadVao_);
    glBindBuffer(GL_ARRAY_BUFFER, uiQuadVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(uiVerts), uiVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(VertUv), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(VertUv), reinterpret_cast<void*>(3 * sizeof(float)));

    glBindVertexArray(0);
}

void SceneRenderer::buildTestPatternTexture() {
    constexpr int W = 512;
    constexpr int H = 384;
    std::vector<uint8_t> pixels(W * H * 4);

    const uint8_t bars[7][3] = {
        {204, 204, 204},
        {204, 204,   0},
        {  0, 204, 204},
        {  0, 204,   0},
        {204,   0, 204},
        {204,   0,   0},
        {  0,   0, 204},
    };

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            size_t idx = static_cast<size_t>((y * W + x) * 4);
            uint8_t r = 20, g = 20, b = 26;

            if (y < (H * 2) / 3) {
                int bar = (x * 7) / W;
                if (bar > 6) bar = 6;
                r = bars[bar][0];
                g = bars[bar][1];
                b = bars[bar][2];
            } else if (y < (H * 3) / 4) {
                int bar = (x * 7) / W;
                if (bar % 2 == 0) {
                    int inv = 6 - bar;
                    r = bars[inv][0] / 2;
                    g = bars[inv][1] / 2;
                    b = bars[inv][2] / 2;
                }
            } else {
                uint8_t ramp = static_cast<uint8_t>((x * 255) / W);
                r = ramp; g = ramp; b = ramp;
            }

            if (x < 4 || x >= W - 4 || y < 4 || y >= H - 4 ||
                (std::abs(x - W / 2) <= 1 && std::abs(y - H / 2) < 28) ||
                (std::abs(y - H / 2) <= 1 && std::abs(x - W / 2) < 28)) {
                r = 255; g = 255; b = 255;
            }

            pixels[idx + 0] = r;
            pixels[idx + 1] = g;
            pixels[idx + 2] = b;
            pixels[idx + 3] = 255;
        }
    }

    glGenTextures(1, &testTex_);
    glBindTexture(GL_TEXTURE_2D, testTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    texW_ = W;
    texH_ = H;
}

void SceneRenderer::updateVideoFrame(const uint8_t* rgba, int width, int height) {
    if (!testTex_ || !rgba || width <= 0 || height <= 0) return;
    glBindTexture(GL_TEXTURE_2D, testTex_);
    if (width != texW_ || height != texH_) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        texW_ = width;
        texH_ = height;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                        GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

void SceneRenderer::clearFrame(EnvMode mode) {
    if (mode == EnvMode::PASSTHROUGH) {
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    } else if (mode == EnvMode::VOID) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    } else {
        glClearColor(0.015f, 0.017f, 0.024f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void SceneRenderer::renderEye(const Mat4& viewProj, const AppState& state, float timeSeconds) {
    if (state.envMode == EnvMode::LOUNGE) {
        glUseProgram(floorProg_);
        glUniformMatrix4fv(floorMvpLoc_, 1, GL_FALSE, viewProj.m);
        glUniform1f(floorGlowLoc_, 0.9f + 0.1f * std::sin(timeSeconds * 3.0f));
        glBindVertexArray(floorVao_);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        glUseProgram(solidProg_);
        glUniformMatrix4fv(solidMvpLoc_, 1, GL_FALSE, viewProj.m);
        glUniform4f(solidColorLoc_, 0.025f, 0.027f, 0.036f, 1.0f);
        glBindVertexArray(roomVao_);
        glDrawArrays(GL_TRIANGLES, 0, 18);
    }

    if (state.screenMode != ScreenMode::NONE) {
        Mat4 tvModel = multiply(
            Mat4::translation(state.tvCenter.x, state.tvCenter.y, state.tvCenter.z),
            Mat4::scale(state.tvScale, state.tvScale, state.tvScale));
        Mat4 tvMvp = multiply(viewProj, tvModel);

        if (state.screenMode == ScreenMode::CRT_TV) {
            glUseProgram(solidProg_);
            glUniformMatrix4fv(solidMvpLoc_, 1, GL_FALSE, tvMvp.m);
            glUniform4f(solidColorLoc_, 0.07f, 0.075f, 0.085f, 1.0f);
            glBindVertexArray(bezelVao_);
            glDrawElements(GL_TRIANGLES, bezelIndexCount_, GL_UNSIGNED_SHORT, nullptr);

            glUseProgram(crtProg_);
            glUniformMatrix4fv(crtMvpLoc_, 1, GL_FALSE, tvMvp.m);
            glUniform1f(crtTimeLoc_, timeSeconds);
            glUniform1f(crtScanlinesLoc_, state.crtScanlines ? 1.0f : 0.0f);
            glUniform1f(crtCurvatureLoc_, 1.0f);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, testTex_);
            glUniform1i(crtTexLoc_, 0);
            glBindVertexArray(crtVao_);
            glDrawElements(GL_TRIANGLES, crtIndexCount_, GL_UNSIGNED_SHORT, nullptr);
        } else {
            glUseProgram(crtProg_);
            glUniformMatrix4fv(crtMvpLoc_, 1, GL_FALSE, tvMvp.m);
            glUniform1f(crtTimeLoc_, timeSeconds);
            glUniform1f(crtScanlinesLoc_, 0.0f);
            glUniform1f(crtCurvatureLoc_, 0.0f);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, testTex_);
            glUniform1i(crtTexLoc_, 0);
            glBindVertexArray(projectorVao_);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }

    if (state.controllerConnected) {
        bool hasHit = (state.menuOpen && state.hitMenu) || (!state.menuOpen && state.hitTv);
        Vec3 hitPos = (state.menuOpen && state.hitMenu) ? state.menuHitPoint : state.hitPoint;
        Vec3 endPt = hasHit
            ? hitPos
            : (state.controllerRay.origin + state.controllerRay.dir * 4.5f);

        float lineVerts[6] = {
            state.controllerRay.origin.x, state.controllerRay.origin.y, state.controllerRay.origin.z,
            endPt.x, endPt.y, endPt.z,
        };

        glUseProgram(solidProg_);
        glUniformMatrix4fv(solidMvpLoc_, 1, GL_FALSE, viewProj.m);
        if (state.grabbing) {
            glUniform4f(solidColorLoc_, 1.0f, 0.65f, 0.15f, 0.95f);
        } else if (state.triggerPulse > 0.0f) {
            glUniform4f(solidColorLoc_, 0.3f, 1.0f, 0.45f, 0.95f);
        } else {
            glUniform4f(solidColorLoc_, 0.35f, 0.75f, 1.0f, 0.75f);
        }
        glBindVertexArray(lineVao_);
        glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(lineVerts), lineVerts);
        glLineWidth(3.0f);
        glDrawArrays(GL_LINES, 0, 2);

        if (hasHit) {
            float sz = (state.triggerPulse > 0.0f || state.grabbing) ? 0.028f : 0.015f;
            float zOffset = (state.menuOpen && state.hitMenu) ? 0.015f : (0.065f * state.tvScale);
            Mat4 retModel = multiply(
                Mat4::translation(hitPos.x, hitPos.y, hitPos.z + zOffset),
                Mat4::scale(sz, sz, 1.0f));
            Mat4 retMvp = multiply(viewProj, retModel);
            glUniformMatrix4fv(solidMvpLoc_, 1, GL_FALSE, retMvp.m);
            if (state.grabbing) {
                glUniform4f(solidColorLoc_, 1.0f, 0.65f, 0.15f, 1.0f);
            } else if (state.triggerPulse > 0.0f) {
                glUniform4f(solidColorLoc_, 1.0f, 0.95f, 0.25f, 1.0f);
            } else {
                glUniform4f(solidColorLoc_, 0.2f, 0.9f, 1.0f, 0.95f);
            }
            glBindVertexArray(reticleVao_);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }

    glBindVertexArray(0);
}

void SceneRenderer::renderMenuQuad(const Mat4& viewProj, const AppState& state, unsigned int menuTexId) {
    if (!state.menuOpen || !menuTexId || !uiProg_) return;
    Mat4 model = multiply(
        Mat4::translation(state.menuCenter.x, state.menuCenter.y, state.menuCenter.z),
        Mat4::scale(state.menuWidth, state.menuHeight, 1.0f));
    Mat4 mvp = multiply(viewProj, model);

    glUseProgram(uiProg_);
    glUniformMatrix4fv(uiMvpLoc_, 1, GL_FALSE, mvp.m);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, menuTexId);
    glUniform1i(uiTexLoc_, 0);
    glBindVertexArray(uiQuadVao_);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
}

}  // namespace retro
