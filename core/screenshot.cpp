#include "screenshot.h"

#include <sys/stat.h>
#include <zlib.h>
#include <cstring>
#include <fstream>
#include <vector>

namespace retro {

namespace {

void ensureParentDir(const std::string& path) {
    size_t slash = path.find_last_of('/');
    if (slash != std::string::npos) {
        mkdir(path.substr(0, slash).c_str(), 0775);
    }
}

void writeBe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void writeChunk(std::vector<uint8_t>& out, const char* type, const uint8_t* data, size_t len) {
    writeBe32(out, static_cast<uint32_t>(len));
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0 && data) {
        out.insert(out.end(), data, data + len);
    }
    uint32_t crc = static_cast<uint32_t>(
        crc32(0L, out.data() + start, static_cast<uInt>(4 + len)));
    writeBe32(out, crc);
}

}  // namespace

bool saveRgbaPng(const std::string& path,
                 const uint8_t* rgba,
                 int width,
                 int height,
                 bool flipVertical) {
    if (!rgba || width <= 0 || height <= 0) return false;
    ensureParentDir(path);

    const size_t rowBytes = static_cast<size_t>(width) * 4;
    std::vector<uint8_t> raw(static_cast<size_t>(height) * (1 + rowBytes));

    for (int y = 0; y < height; ++y) {
        int srcY = flipVertical ? (height - 1 - y) : y;
        uint8_t* dstRow = &raw[static_cast<size_t>(y) * (1 + rowBytes)];
        dstRow[0] = 0;  // PNG filter: None
        std::memcpy(dstRow + 1, rgba + static_cast<size_t>(srcY) * rowBytes, rowBytes);
    }

    uLongf compSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> comp(compSize);
    if (compress2(comp.data(), &compSize, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) {
        return false;
    }

    static constexpr uint8_t kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    std::vector<uint8_t> png;
    png.reserve(64 + compSize);
    png.insert(png.end(), kPngSig, kPngSig + 8);

    std::vector<uint8_t> ihdr;
    ihdr.reserve(13);
    writeBe32(ihdr, static_cast<uint32_t>(width));
    writeBe32(ihdr, static_cast<uint32_t>(height));
    ihdr.push_back(8);  // Bit depth
    ihdr.push_back(6);  // Color type: RGBA
    ihdr.push_back(0);  // Compression
    ihdr.push_back(0);  // Filter
    ihdr.push_back(0);  // Interlace
    writeChunk(png, "IHDR", ihdr.data(), ihdr.size());

    writeChunk(png, "IDAT", comp.data(), compSize);
    writeChunk(png, "IEND", nullptr, 0);

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;
    f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return f.good();
}

}  // namespace retro
