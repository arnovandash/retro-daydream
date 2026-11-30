cmake_minimum_required(VERSION 3.22.1)
project(retro_daydream_jni LANGUAGES CXX)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../")
set(GVR_ROOT "${REPO_ROOT}/third_party/gvr")

add_library(gvr SHARED IMPORTED)
set_target_properties(gvr PROPERTIES
    IMPORTED_LOCATION "${GVR_ROOT}/jni/${ANDROID_ABI}/libgvr.so"
)

add_library(retro_daydream_jni SHARED
    gvr_bridge.cpp
    opensl_audio.cpp
    "${REPO_ROOT}/core/scene_renderer.cpp"
    "${REPO_ROOT}/core/libretro_host.cpp"
)

target_include_directories(retro_daydream_jni PRIVATE
    "${REPO_ROOT}/core"
    "${GVR_ROOT}/headers"
    "${REPO_ROOT}/third_party/libretro"
)

target_link_libraries(retro_daydream_jni
    gvr
    GLESv3
    EGL
    OpenSLES
    z
    log
    android
)
