cmake_minimum_required(VERSION 3.22.1)
project(retro_daydream_jni LANGUAGES CXX)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../")
set(GVR_ROOT "${REPO_ROOT}/third_party/gvr")
set(IMGUI_ROOT "${REPO_ROOT}/third_party/imgui")

add_library(gvr SHARED IMPORTED)
set_target_properties(gvr PROPERTIES
    IMPORTED_LOCATION "${GVR_ROOT}/jni/${ANDROID_ABI}/libgvr.so"
)

add_library(retro_daydream_jni SHARED
    gvr_bridge.cpp
    opensl_audio.cpp
    "${REPO_ROOT}/core/app_controller.cpp"
    "${REPO_ROOT}/core/scene_renderer.cpp"
    "${REPO_ROOT}/core/libretro_host.cpp"
    "${REPO_ROOT}/core/vr_menu.cpp"
    "${REPO_ROOT}/core/room_profile.cpp"
    "${REPO_ROOT}/core/screenshot.cpp"
    "${IMGUI_ROOT}/imgui.cpp"
    "${IMGUI_ROOT}/imgui_draw.cpp"
    "${IMGUI_ROOT}/imgui_tables.cpp"
    "${IMGUI_ROOT}/imgui_widgets.cpp"
    "${IMGUI_ROOT}/backends/imgui_impl_opengl3.cpp"
)

target_compile_definitions(retro_daydream_jni PRIVATE
    IMGUI_IMPL_OPENGL_ES3
)

target_include_directories(retro_daydream_jni PRIVATE
    "${REPO_ROOT}/core"
    "${GVR_ROOT}/headers"
    "${REPO_ROOT}/third_party/libretro"
    "${IMGUI_ROOT}"
    "${IMGUI_ROOT}/backends"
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
