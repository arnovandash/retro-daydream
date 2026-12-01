#pragma once

#include <string>
#include "app_state.h"

namespace retro {

bool saveRoomProfile(const std::string& path, const AppState& state);
bool loadRoomProfile(const std::string& path, AppState& state);

int loadDefaultProfileSlot(const std::string& dir);
bool saveDefaultProfileSlot(const std::string& dir, int slot);

}  // namespace retro
