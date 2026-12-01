#include "room_profile.h"

#include <sys/stat.h>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace retro {

namespace {

void ensureParentDir(const std::string& path) {
    size_t slash = path.find_last_of('/');
    if (slash != std::string::npos) {
        mkdir(path.substr(0, slash).c_str(), 0775);
    }
}

}  // namespace

bool saveRoomProfile(const std::string& path, const AppState& state) {
    ensureParentDir(path);
    std::ofstream f(path, std::ios::trunc);
    if (!f.is_open()) return false;

    f << "envMode=" << static_cast<int>(state.envMode) << "\n"
      << "screenMode=" << static_cast<int>(state.screenMode) << "\n"
      << "crtScanlines=" << (state.crtScanlines ? 1 : 0) << "\n"
      << "spatialAudio=" << (state.spatialAudio ? 1 : 0) << "\n"
      << "faceOnDrag=" << (state.faceOnDrag ? 1 : 0) << "\n"
      << "tvCenter.x=" << state.tvCenter.x << "\n"
      << "tvCenter.y=" << state.tvCenter.y << "\n"
      << "tvCenter.z=" << state.tvCenter.z << "\n"
      << "tvScale=" << state.tvScale << "\n"
      << "tvYaw=" << state.tvYaw << "\n"
      << "tvPitch=" << state.tvPitch << "\n"
      << "menuCenter.x=" << state.menuCenter.x << "\n"
      << "menuCenter.y=" << state.menuCenter.y << "\n"
      << "menuCenter.z=" << state.menuCenter.z << "\n"
      << "menuYaw=" << state.menuYaw << "\n"
      << "menuPitch=" << state.menuPitch << "\n";
    return f.good();
}

bool loadRoomProfile(const std::string& path, AppState& state) {
    std::ifstream f(path);
    if (!f.is_open()) return false;

    std::string line;
    while (std::getline(f, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);

        if (k == "envMode") {
            int m = std::atoi(v.c_str());
            if (m >= 0 && m <= 3) state.envMode = static_cast<EnvMode>(m);
        } else if (k == "screenMode") {
            int s = std::atoi(v.c_str());
            if (s >= 0 && s <= 2) state.screenMode = static_cast<ScreenMode>(s);
        } else if (k == "crtScanlines") {
            state.crtScanlines = (std::atoi(v.c_str()) != 0);
        } else if (k == "spatialAudio") {
            state.spatialAudio = (std::atoi(v.c_str()) != 0);
        } else if (k == "faceOnDrag") {
            state.faceOnDrag = (std::atoi(v.c_str()) != 0);
        } else if (k == "tvCenter.x") {
            state.tvCenter.x = std::strtof(v.c_str(), nullptr);
        } else if (k == "tvCenter.y") {
            state.tvCenter.y = std::strtof(v.c_str(), nullptr);
        } else if (k == "tvCenter.z") {
            state.tvCenter.z = std::strtof(v.c_str(), nullptr);
        } else if (k == "tvScale") {
            state.tvScale = std::strtof(v.c_str(), nullptr);
        } else if (k == "tvYaw") {
            state.tvYaw = std::strtof(v.c_str(), nullptr);
        } else if (k == "tvPitch") {
            state.tvPitch = std::strtof(v.c_str(), nullptr);
        } else if (k == "menuCenter.x") {
            state.menuCenter.x = std::strtof(v.c_str(), nullptr);
        } else if (k == "menuCenter.y") {
            state.menuCenter.y = std::strtof(v.c_str(), nullptr);
        } else if (k == "menuCenter.z") {
            state.menuCenter.z = std::strtof(v.c_str(), nullptr);
        } else if (k == "menuYaw") {
            state.menuYaw = std::strtof(v.c_str(), nullptr);
        } else if (k == "menuPitch") {
            state.menuPitch = std::strtof(v.c_str(), nullptr);
        }
    }
    return true;
}

int loadDefaultProfileSlot(const std::string& dir) {
    std::ifstream f(dir + "/default.cfg");
    if (!f.is_open()) return 1;
    int slot = 1;
    if (f >> slot && slot >= 1 && slot <= 4) {
        return slot;
    }
    return 1;
}

bool saveDefaultProfileSlot(const std::string& dir, int slot) {
    if (slot < 1 || slot > 4) return false;
    mkdir(dir.c_str(), 0775);
    std::ofstream f(dir + "/default.cfg", std::ios::trunc);
    if (!f.is_open()) return false;
    f << slot << "\n";
    return f.good();
}

}  // namespace retro
