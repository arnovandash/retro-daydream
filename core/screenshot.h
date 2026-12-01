#pragma once

#include <cstdint>
#include <string>

namespace retro {

bool saveRgbaPng(const std::string& path,
                 const uint8_t* rgba,
                 int width,
                 int height,
                 bool flipVertical = true);

}  // namespace retro
