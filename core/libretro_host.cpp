#include "libretro_host.h"

#include <android/log.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RetroDaydream", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RetroDaydream", __VA_ARGS__)

namespace retro {

LibretroHost* LibretroHost::sInstance_ = nullptr;

namespace {

bool endsWithIgnoreCase(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[off + i])));
        char b = static_cast<char>(std::tolower(static_cast<unsigned char>(suffix[i])));
        if (a != b) return false;
    }
    return true;
}

uint16_t readU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Extracts the first non-directory entry from a .zip file in memory.
bool extractFirstZipEntry(const std::vector<uint8_t>& zipData,
                          std::vector<uint8_t>& outData,
                          std::string& outEntryName) {
    if (zipData.size() < 22) return false;

    // Locate End of Central Directory (0x06054b50) near end of buffer.
    size_t minOff = zipData.size() > 65557 ? zipData.size() - 65557 : 0;
    size_t eocdOff = std::string::npos;
    for (size_t i = zipData.size() - 22; ; --i) {
        if (zipData[i] == 0x50 && zipData[i + 1] == 0x4b &&
            zipData[i + 2] == 0x05 && zipData[i + 3] == 0x06) {
            eocdOff = i;
            break;
        }
        if (i == minOff) break;
    }
    if (eocdOff == std::string::npos) return false;

    uint16_t numEntries = readU16(&zipData[eocdOff + 10]);
    uint32_t cdOffset = readU32(&zipData[eocdOff + 16]);
    if (cdOffset >= zipData.size()) return false;

    size_t pos = cdOffset;
    for (uint16_t idx = 0; idx < numEntries && pos + 46 <= zipData.size(); ++idx) {
        if (readU32(&zipData[pos]) != 0x02014b50) break;

        uint16_t method = readU16(&zipData[pos + 10]);
        uint32_t compSize = readU32(&zipData[pos + 20]);
        uint32_t uncompSize = readU32(&zipData[pos + 24]);
        uint16_t nameLen = readU16(&zipData[pos + 28]);
        uint16_t extraLen = readU16(&zipData[pos + 30]);
        uint16_t commentLen = readU16(&zipData[pos + 32]);
        uint32_t localHeaderOff = readU32(&zipData[pos + 42]);

        if (pos + 46 + nameLen > zipData.size()) break;
        std::string name(reinterpret_cast<const char*>(&zipData[pos + 46]), nameLen);
        pos += 46 + nameLen + extraLen + commentLen;

        if (name.empty() || name.back() == '/') continue;
        if (localHeaderOff + 30 > zipData.size()) continue;
        if (readU32(&zipData[localHeaderOff]) != 0x04034b50) continue;

        uint16_t lNameLen = readU16(&zipData[localHeaderOff + 26]);
        uint16_t lExtraLen = readU16(&zipData[localHeaderOff + 28]);
        size_t dataOff = static_cast<size_t>(localHeaderOff) + 30 + lNameLen + lExtraLen;
        if (dataOff + compSize > zipData.size()) continue;

        outData.resize(uncompSize);
        if (method == 0) {
            if (compSize != uncompSize) continue;
            std::memcpy(outData.data(), &zipData[dataOff], uncompSize);
            outEntryName = name;
            return true;
        } else if (method == 8) {
            z_stream zs{};
            zs.next_in = const_cast<Bytef*>(&zipData[dataOff]);
            zs.avail_in = compSize;
            zs.next_out = outData.data();
            zs.avail_out = uncompSize;
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) continue;
            int ret = inflate(&zs, Z_FINISH);
            inflateEnd(&zs);
            if (ret == Z_STREAM_END || zs.total_out == uncompSize) {
                outEntryName = name;
                return true;
            }
        }
    }
    return false;
}

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    std::streamsize sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    return f.read(reinterpret_cast<char*>(out.data()), sz).good();
}

std::string baseName(const std::string& path) {
    size_t slash = path.find_last_of('/');
    return (slash == std::string::npos) ? path : path.substr(slash + 1);
}

std::string stripExtension(const std::string& name) {
    size_t dot = name.find_last_of('.');
    return (dot == std::string::npos) ? name : name.substr(0, dot);
}

}  // namespace

LibretroHost::~LibretroHost() {
    unload();
}

void LibretroHost::setDirectories(const std::string& systemDir, const std::string& saveDir) {
    systemDir_ = systemDir;
    saveDir_ = saveDir;
}

void LibretroHost::setStatesDirectory(const std::string& statesDir) {
    statesDir_ = statesDir;
}

void LibretroHost::setConfigDirectory(const std::string& configDir) {
    configDir_ = configDir;
}

void LibretroHost::setAudioCallback(AudioCallback cb) {
    audioCb_ = std::move(cb);
}

std::vector<CoreOption> LibretroHost::getCoreOptions() const {
    std::lock_guard<std::mutex> lock(optionsMutex_);
    return options_;
}

void LibretroHost::setCoreOption(const std::string& key, int valueIdx) {
    std::lock_guard<std::mutex> lock(optionsMutex_);
    for (auto& opt : options_) {
        if (opt.key == key && valueIdx >= 0 && valueIdx < static_cast<int>(opt.values.size())) {
            opt.selectedIdx = valueIdx;
            varsUpdated_.store(true);
            LOGI("Core option %s = %s", opt.key.c_str(), opt.values[valueIdx].c_str());
            break;
        }
    }
}

bool LibretroHost::saveCoreOptionsGlobal() {
    if (coreTag_.empty()) return false;
    mkdir(configDir_.c_str(), 0775);
    std::string path = configDir_ + "/core_" + coreTag_ + ".opt";
    std::ofstream f(path, std::ios::trunc);
    if (!f.is_open()) return false;
    std::lock_guard<std::mutex> lock(optionsMutex_);
    for (const auto& opt : options_) {
        if (!opt.values.empty()) {
            f << opt.key << "=" << opt.values[opt.selectedIdx] << "\n";
        }
    }
    LOGI("Saved global core options: %s", path.c_str());
    return f.good();
}

bool LibretroHost::saveCoreOptionsGame() {
    if (romName_.empty()) return false;
    mkdir(configDir_.c_str(), 0775);
    std::string path = configDir_ + "/game_" + stripExtension(romName_) + ".opt";
    std::ofstream f(path, std::ios::trunc);
    if (!f.is_open()) return false;
    std::lock_guard<std::mutex> lock(optionsMutex_);
    for (const auto& opt : options_) {
        if (!opt.values.empty()) {
            f << opt.key << "=" << opt.values[opt.selectedIdx] << "\n";
        }
    }
    LOGI("Saved game override options: %s", path.c_str());
    return f.good();
}

bool LibretroHost::clearCoreOptionsGame() {
    if (romName_.empty()) return false;
    std::string path = configDir_ + "/game_" + stripExtension(romName_) + ".opt";
    return std::remove(path.c_str()) == 0;
}

std::vector<ControllerDeviceOption> LibretroHost::getPortDevices(unsigned port) const {
    if (port > 1) return {};
    std::lock_guard<std::mutex> lock(controllerMutex_);
    return portDevices_[port];
}

unsigned LibretroHost::getSelectedPortDevice(unsigned port) const {
    if (port > 1) return RETRO_DEVICE_JOYPAD;
    std::lock_guard<std::mutex> lock(controllerMutex_);
    return selectedPortDevice_[port];
}

void LibretroHost::setPortDevice(unsigned port, unsigned deviceId) {
    if (port > 1) return;
    {
        std::lock_guard<std::mutex> lock(controllerMutex_);
        selectedPortDevice_[port] = deviceId;
    }
    if (loaded_.load() && fnSetControllerPort_) {
        std::lock_guard<std::mutex> lock(runMutex_);
        fnSetControllerPort_(port, deviceId);
        LOGI("Set port %u device = %u", port, deviceId);
    }
}

bool LibretroHost::isAnyPortLightgun() const {
    std::lock_guard<std::mutex> lock(controllerMutex_);
    return ((selectedPortDevice_[0] & RETRO_DEVICE_MASK) == RETRO_DEVICE_LIGHTGUN) ||
           ((selectedPortDevice_[1] & RETRO_DEVICE_MASK) == RETRO_DEVICE_LIGHTGUN);
}

void LibretroHost::setLightgunState(const LightgunState& lg) {
    std::lock_guard<std::mutex> lock(lightgunMutex_);
    lightgunState_ = lg;
}

bool LibretroHost::loadGame(const std::string& corePath, const std::string& romPath) {
    unload();
    sInstance_ = this;

    dlHandle_ = dlopen(corePath.c_str(), RTLD_LAZY);
    if (!dlHandle_) {
        LOGE("dlopen(%s) failed: %s", corePath.c_str(), dlerror());
        return false;
    }

    auto loadSym = [this](const char* name) -> void* {
        void* p = dlsym(dlHandle_, name);
        if (!p) LOGE("dlsym(%s) missing", name);
        return p;
    };

    fnInit_ = reinterpret_cast<void (*)()>(loadSym("retro_init"));
    fnDeinit_ = reinterpret_cast<void (*)()>(loadSym("retro_deinit"));
    fnGetSysInfo_ = reinterpret_cast<void (*)(struct retro_system_info*)>(loadSym("retro_get_system_info"));
    fnGetAvInfo_ = reinterpret_cast<void (*)(struct retro_system_av_info*)>(loadSym("retro_get_system_av_info"));
    fnSetEnv_ = reinterpret_cast<void (*)(retro_environment_t)>(loadSym("retro_set_environment"));
    fnSetVideo_ = reinterpret_cast<void (*)(retro_video_refresh_t)>(loadSym("retro_set_video_refresh"));
    fnSetAudio_ = reinterpret_cast<void (*)(retro_audio_sample_t)>(loadSym("retro_set_audio_sample"));
    fnSetAudioBatch_ = reinterpret_cast<void (*)(retro_audio_sample_batch_t)>(loadSym("retro_set_audio_sample_batch"));
    fnSetInputPoll_ = reinterpret_cast<void (*)(retro_input_poll_t)>(loadSym("retro_set_input_poll"));
    fnSetInputState_ = reinterpret_cast<void (*)(retro_input_state_t)>(loadSym("retro_set_input_state"));
    fnSetControllerPort_ = reinterpret_cast<void (*)(unsigned, unsigned)>(loadSym("retro_set_controller_port_device"));
    fnReset_ = reinterpret_cast<void (*)()>(loadSym("retro_reset"));
    fnRun_ = reinterpret_cast<void (*)()>(loadSym("retro_run"));
    fnLoadGame_ = reinterpret_cast<bool (*)(const struct retro_game_info*)>(loadSym("retro_load_game"));
    fnUnloadGame_ = reinterpret_cast<void (*)()>(loadSym("retro_unload_game"));
    fnGetMemData_ = reinterpret_cast<void* (*)(unsigned)>(loadSym("retro_get_memory_data"));
    fnGetMemSize_ = reinterpret_cast<size_t (*)(unsigned)>(loadSym("retro_get_memory_size"));
    fnSerializeSize_ = reinterpret_cast<size_t (*)()>(loadSym("retro_serialize_size"));
    fnSerialize_ = reinterpret_cast<bool (*)(void*, size_t)>(loadSym("retro_serialize"));
    fnUnserialize_ = reinterpret_cast<bool (*)(const void*, size_t)>(loadSym("retro_unserialize"));

    if (!fnInit_ || !fnDeinit_ || !fnGetSysInfo_ || !fnGetAvInfo_ || !fnSetEnv_ ||
        !fnSetVideo_ || !fnSetAudio_ || !fnSetAudioBatch_ || !fnSetInputPoll_ ||
        !fnSetInputState_ || !fnRun_ || !fnLoadGame_ || !fnUnloadGame_) {
        unload();
        return false;
    }

    romPath_ = romPath;
    romName_ = baseName(romPath);
    coreTag_ = stripExtension(baseName(corePath));
    {
        std::lock_guard<std::mutex> lock(optionsMutex_);
        options_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(controllerMutex_);
        portDevices_[0].clear();
        portDevices_[1].clear();
        selectedPortDevice_[0] = RETRO_DEVICE_JOYPAD;
        selectedPortDevice_[1] = RETRO_DEVICE_JOYPAD;
    }
    varsUpdated_.store(false);
    loggedFirstLightgunPoll_.store(false);
    prevLoggedTrigger_.store(false);

    pixelFormat_ = RETRO_PIXEL_FORMAT_0RGB1555;
    std::memset(&sysInfo_, 0, sizeof(sysInfo_));
    fnGetSysInfo_(&sysInfo_);

    fnSetEnv_(envCallback);
    fnSetVideo_(videoCallback);
    fnSetAudio_(audioSampleCallback);
    fnSetAudioBatch_(audioBatchCallback);
    fnSetInputPoll_(inputPollCallback);
    fnSetInputState_(inputStateCallback);

    fnInit_();

    retro_game_info gameInfo{};
    std::vector<uint8_t> romBytes;
    std::string innerName;
    std::string effectivePath = romPath;

    std::string tempExtractedPath;
    if (!sysInfo_.need_fullpath) {
        std::vector<uint8_t> raw;
        if (!readFileBytes(romPath, raw)) {
            LOGE("Failed to read ROM: %s", romPath.c_str());
            unload();
            return false;
        }
        if (endsWithIgnoreCase(romPath, ".zip")) {
            if (!extractFirstZipEntry(raw, romBytes, innerName)) {
                LOGE("Failed to extract ZIP ROM: %s", romPath.c_str());
                unload();
                return false;
            }
            effectivePath = innerName;
            LOGI("Extracted ZIP entry: %s (%zu bytes)", innerName.c_str(), romBytes.size());
        } else {
            romBytes = std::move(raw);
        }
        gameInfo.path = effectivePath.c_str();
        gameInfo.data = romBytes.data();
        gameInfo.size = romBytes.size();
    } else if (endsWithIgnoreCase(romPath, ".zip")) {
        std::vector<uint8_t> raw;
        if (!readFileBytes(romPath, raw) || !extractFirstZipEntry(raw, romBytes, innerName)) {
            LOGE("Failed to extract fullpath ZIP ROM: %s", romPath.c_str());
            unload();
            return false;
        }
        std::string tmpDir = saveDir_ + "/_tmp";
        mkdir(tmpDir.c_str(), 0775);
        tempExtractedPath = tmpDir + "/" + baseName(innerName);
        std::ofstream out(tempExtractedPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            LOGE("Failed to write temp extracted ROM: %s", tempExtractedPath.c_str());
            unload();
            return false;
        }
        out.write(reinterpret_cast<const char*>(romBytes.data()),
                  static_cast<std::streamsize>(romBytes.size()));
        out.close();
        LOGI("Extracted fullpath ZIP -> %s (%zu bytes)", tempExtractedPath.c_str(), romBytes.size());
        gameInfo.path = tempExtractedPath.c_str();
        gameInfo.data = nullptr;
        gameInfo.size = 0;
    } else {
        gameInfo.path = romPath.c_str();
        gameInfo.data = nullptr;
        gameInfo.size = 0;
    }

    if (!fnLoadGame_(&gameInfo)) {
        LOGE("retro_load_game failed for %s", romPath.c_str());
        unload();
        return false;
    }

    if (fnSetControllerPort_) {
        fnSetControllerPort_(0, RETRO_DEVICE_JOYPAD);
    }

    std::memset(&avInfo_, 0, sizeof(avInfo_));
    fnGetAvInfo_(&avInfo_);
    fps_ = (avInfo_.timing.fps > 1.0) ? avInfo_.timing.fps : 60.0;
    sampleRate_ = (avInfo_.timing.sample_rate > 1000.0) ? avInfo_.timing.sample_rate : 44100.0;

    loadSram();

    LOGI("Loaded %s (%s): %.2f fps, %.0f Hz audio, base=%ux%u",
         romName_.c_str(),
         sysInfo_.library_name ? sysInfo_.library_name : "core",
         fps_, sampleRate_,
         avInfo_.geometry.base_width, avInfo_.geometry.base_height);

    loaded_.store(true);
    paused_.store(false);
    running_.store(true);
    emuThread_ = std::thread(&LibretroHost::emuThreadFunc, this);
    return true;
}

void LibretroHost::unload() {
    running_.store(false);
    if (emuThread_.joinable()) {
        emuThread_.join();
    }
    if (loaded_.load()) {
        saveSram();
        if (fnUnloadGame_) fnUnloadGame_();
        loaded_.store(false);
    }
    if (fnDeinit_) {
        fnDeinit_();
    }
    if (dlHandle_) {
        dlclose(dlHandle_);
        dlHandle_ = nullptr;
    }

    fnInit_ = nullptr;
    fnDeinit_ = nullptr;
    fnGetSysInfo_ = nullptr;
    fnGetAvInfo_ = nullptr;
    fnSetEnv_ = nullptr;
    fnSetVideo_ = nullptr;
    fnSetAudio_ = nullptr;
    fnSetAudioBatch_ = nullptr;
    fnSetInputPoll_ = nullptr;
    fnSetInputState_ = nullptr;
    fnSetControllerPort_ = nullptr;
    fnReset_ = nullptr;
    fnRun_ = nullptr;
    fnLoadGame_ = nullptr;
    fnUnloadGame_ = nullptr;
    fnGetMemData_ = nullptr;
    fnGetMemSize_ = nullptr;
    fnSerializeSize_ = nullptr;
    fnSerialize_ = nullptr;
    fnUnserialize_ = nullptr;

    if (sInstance_ == this) sInstance_ = nullptr;
}

void LibretroHost::setPaused(bool paused) {
    paused_.store(paused);
}

bool LibretroHost::saveState(int slot) {
    if (!loaded_.load() || !fnSerializeSize_ || !fnSerialize_) return false;
    std::lock_guard<std::mutex> lock(runMutex_);
    size_t sz = fnSerializeSize_();
    if (sz == 0) return false;
    std::vector<uint8_t> buf(sz);
    if (!fnSerialize_(buf.data(), sz)) {
        LOGE("retro_serialize failed for slot %d", slot);
        return false;
    }
    std::string path = statesDir_ + "/" + stripExtension(romName_) + ".state" + std::to_string(slot);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        LOGE("Failed to open state file for write: %s", path.c_str());
        return false;
    }
    f.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(sz));
    LOGI("Saved state slot %d (%zu bytes) -> %s", slot, sz, path.c_str());
    return f.good();
}

bool LibretroHost::loadState(int slot) {
    if (!loaded_.load() || !fnUnserialize_) return false;
    std::string path = statesDir_ + "/" + stripExtension(romName_) + ".state" + std::to_string(slot);
    std::vector<uint8_t> buf;
    if (!readFileBytes(path, buf)) {
        LOGE("State slot %d not found: %s", slot, path.c_str());
        return false;
    }
    std::lock_guard<std::mutex> lock(runMutex_);
    bool ok = fnUnserialize_(buf.data(), buf.size());
    LOGI("Loaded state slot %d (%zu bytes): %s", slot, buf.size(), ok ? "OK" : "FAIL");
    return ok;
}

void LibretroHost::resetGame() {
    if (!loaded_.load() || !fnReset_) return;
    std::lock_guard<std::mutex> lock(runMutex_);
    fnReset_();
    LOGI("Reset game: %s", romName_.c_str());
}

bool LibretroHost::consumeVideoFrame(std::vector<uint8_t>& outRgba, int& outW, int& outH) {
    std::lock_guard<std::mutex> lock(videoMutex_);
    if (!videoDirty_ || videoW_ <= 0 || videoH_ <= 0) return false;
    outRgba = videoRgba_;
    outW = videoW_;
    outH = videoH_;
    videoDirty_ = false;
    return true;
}

void LibretroHost::emuThreadFunc() {
    const auto framePeriod = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(1.0 / fps_));
    auto nextTick = std::chrono::steady_clock::now();

    while (running_.load()) {
        if (paused_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            nextTick = std::chrono::steady_clock::now();
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(runMutex_);
            fnRun_();
        }
        nextTick += framePeriod;
        auto now = std::chrono::steady_clock::now();
        if (nextTick > now) {
            std::this_thread::sleep_until(nextTick);
        } else if (now - nextTick > framePeriod * 4) {
            nextTick = now;
        }
    }
}

void LibretroHost::loadSram() {
    if (!fnGetMemData_ || !fnGetMemSize_) return;
    void* ptr = fnGetMemData_(RETRO_MEMORY_SAVE_RAM);
    size_t sz = fnGetMemSize_(RETRO_MEMORY_SAVE_RAM);
    if (!ptr || sz == 0) return;

    std::string srmPath = saveDir_ + "/" + stripExtension(romName_) + ".srm";
    std::ifstream f(srmPath, std::ios::binary);
    if (!f.is_open()) return;
    f.read(reinterpret_cast<char*>(ptr), static_cast<std::streamsize>(sz));
    LOGI("Loaded SRAM: %s (%zu bytes)", srmPath.c_str(), sz);
}

void LibretroHost::saveSram() {
    if (!fnGetMemData_ || !fnGetMemSize_) return;
    void* ptr = fnGetMemData_(RETRO_MEMORY_SAVE_RAM);
    size_t sz = fnGetMemSize_(RETRO_MEMORY_SAVE_RAM);
    if (!ptr || sz == 0) return;

    std::string srmPath = saveDir_ + "/" + stripExtension(romName_) + ".srm";
    std::ofstream f(srmPath, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return;
    f.write(reinterpret_cast<const char*>(ptr), static_cast<std::streamsize>(sz));
    LOGI("Saved SRAM: %s (%zu bytes)", srmPath.c_str(), sz);
}

bool LibretroHost::envCallback(unsigned cmd, void* data) {
    auto* self = sInstance_;
    if (!self) return false;

    switch (cmd) {
        case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
            if (!data) return false;
            self->pixelFormat_ = *reinterpret_cast<const retro_pixel_format*>(data);
            return true;
        }
        case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: {
            if (!data) return false;
            *reinterpret_cast<const char**>(data) = self->systemDir_.c_str();
            return true;
        }
        case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: {
            if (!data) return false;
            *reinterpret_cast<const char**>(data) = self->saveDir_.c_str();
            return true;
        }
        case RETRO_ENVIRONMENT_GET_CAN_DUPE: {
            if (!data) return false;
            *reinterpret_cast<bool*>(data) = true;
            return true;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: {
            if (data) *reinterpret_cast<bool*>(data) = self->varsUpdated_.exchange(false);
            return true;
        }
        case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: {
            if (data) *reinterpret_cast<unsigned*>(data) = 2;
            return true;
        }
        case RETRO_ENVIRONMENT_SET_VARIABLES:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
        case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL: {
            if (!data) return false;
            std::lock_guard<std::mutex> lock(self->optionsMutex_);
            self->options_.clear();

            auto selectValue = [](CoreOption& opt, const char* val) {
                if (!val) return;
                for (int i = 0; i < static_cast<int>(opt.values.size()); ++i) {
                    if (opt.values[i] == val) {
                        opt.selectedIdx = i;
                        return;
                    }
                }
            };

            if (cmd == RETRO_ENVIRONMENT_SET_VARIABLES) {
                const auto* vars = reinterpret_cast<const struct retro_variable*>(data);
                for (int i = 0; vars[i].key && vars[i].value; ++i) {
                    CoreOption opt;
                    opt.key = vars[i].key;
                    std::string raw(vars[i].value);
                    size_t semi = raw.find("; ");
                    std::string list = raw;
                    if (semi != std::string::npos) {
                        opt.desc = raw.substr(0, semi);
                        list = raw.substr(semi + 2);
                    } else {
                        opt.desc = opt.key;
                    }
                    size_t start = 0;
                    while (start <= list.size()) {
                        size_t bar = list.find('|', start);
                        std::string item = (bar == std::string::npos)
                            ? list.substr(start)
                            : list.substr(start, bar - start);
                        if (!item.empty()) opt.values.push_back(item);
                        if (bar == std::string::npos) break;
                        start = bar + 1;
                    }
                    if (!opt.values.empty()) self->options_.push_back(std::move(opt));
                }
            } else if (cmd == RETRO_ENVIRONMENT_SET_CORE_OPTIONS ||
                       cmd == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL) {
                const struct retro_core_option_definition* defs =
                    (cmd == RETRO_ENVIRONMENT_SET_CORE_OPTIONS)
                        ? reinterpret_cast<const struct retro_core_option_definition*>(data)
                        : reinterpret_cast<const struct retro_core_options_intl*>(data)->us;
                if (defs) {
                    for (int i = 0; defs[i].key; ++i) {
                        CoreOption opt;
                        opt.key = defs[i].key;
                        opt.desc = defs[i].desc ? defs[i].desc : opt.key;
                        for (int j = 0; j < RETRO_NUM_CORE_OPTION_VALUES_MAX && defs[i].values[j].value; ++j) {
                            opt.values.emplace_back(defs[i].values[j].value);
                        }
                        selectValue(opt, defs[i].default_value);
                        if (!opt.values.empty()) self->options_.push_back(std::move(opt));
                    }
                }
            } else {
                const struct retro_core_option_v2_definition* defs =
                    (cmd == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2)
                        ? reinterpret_cast<const struct retro_core_options_v2*>(data)->definitions
                        : reinterpret_cast<const struct retro_core_options_v2_intl*>(data)->us->definitions;
                if (defs) {
                    for (int i = 0; defs[i].key; ++i) {
                        CoreOption opt;
                        opt.key = defs[i].key;
                        opt.desc = defs[i].desc ? defs[i].desc : opt.key;
                        for (int j = 0; j < RETRO_NUM_CORE_OPTION_VALUES_MAX && defs[i].values[j].value; ++j) {
                            opt.values.emplace_back(defs[i].values[j].value);
                        }
                        selectValue(opt, defs[i].default_value);
                        if (!opt.values.empty()) self->options_.push_back(std::move(opt));
                    }
                }
            }

            // Built-in defaults: show PS1 BIOS boot logo and enable Genesis Plus GX lightgun mode + crosshair.
            for (auto& opt : self->options_) {
                if (opt.key == "pcsx_rearmed_show_bios_bootlogo") {
                    selectValue(opt, "enabled");
                } else if (opt.key == "genesis_plus_gx_gun_input") {
                    selectValue(opt, "lightgun");
                } else if (opt.key == "genesis_plus_gx_gun_cursor") {
                    selectValue(opt, "enabled");
                }
            }

            // Apply saved global core defaults, then per-game overrides.
            auto applyOptFile = [&](const std::string& path) {
                std::ifstream f(path);
                if (!f.is_open()) return;
                std::string line;
                while (std::getline(f, line)) {
                    size_t eq = line.find('=');
                    if (eq == std::string::npos) continue;
                    std::string k = line.substr(0, eq);
                    std::string v = line.substr(eq + 1);
                    for (auto& opt : self->options_) {
                        if (opt.key == k) {
                            selectValue(opt, v.c_str());
                            break;
                        }
                    }
                }
            };
            if (!self->coreTag_.empty()) {
                applyOptFile(self->configDir_ + "/core_" + self->coreTag_ + ".opt");
            }
            if (!self->romName_.empty()) {
                applyOptFile(self->configDir_ + "/game_" + stripExtension(self->romName_) + ".opt");
            }

            LOGI("Registered %zu core option(s) for %s", self->options_.size(), self->coreTag_.c_str());
            return true;
        }
        case RETRO_ENVIRONMENT_GET_VARIABLE: {
            if (!data) return false;
            auto* var = reinterpret_cast<struct retro_variable*>(data);
            if (!var->key) return false;
            std::lock_guard<std::mutex> lock(self->optionsMutex_);
            for (const auto& opt : self->options_) {
                if (opt.key == var->key && !opt.values.empty()) {
                    var->value = opt.values[opt.selectedIdx].c_str();
                    return true;
                }
            }
            return false;
        }
        case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO: {
            if (!data) return false;
            const auto* info = reinterpret_cast<const struct retro_controller_info*>(data);
            std::lock_guard<std::mutex> lock(self->controllerMutex_);
            for (unsigned p = 0; p < 2; ++p) {
                if (!info[p].types || info[p].num_types == 0) break;
                self->portDevices_[p].clear();
                for (unsigned i = 0; i < info[p].num_types; ++i) {
                    if (info[p].types[i].desc) {
                        self->portDevices_[p].push_back({info[p].types[i].desc, info[p].types[i].id});
                        LOGI("  Port %u option: '%s' (id=%u)", p + 1, info[p].types[i].desc, info[p].types[i].id);
                    }
                }
                LOGI("Port %u controller info: %zu device(s)", p + 1, self->portDevices_[p].size());
            }
            return true;
        }
        case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: {
            if (!data) return false;
            auto* cb = reinterpret_cast<struct retro_log_callback*>(data);
            cb->log = logCallback;
            return true;
        }
        default:
            return false;
    }
}

void LibretroHost::videoCallback(const void* data, unsigned width, unsigned height, size_t pitch) {
    auto* self = sInstance_;
    if (!self || !data || width == 0 || height == 0) return;

    std::lock_guard<std::mutex> lock(self->videoMutex_);
    self->videoW_ = static_cast<int>(width);
    self->videoH_ = static_cast<int>(height);
    self->videoRgba_.resize(static_cast<size_t>(width) * height * 4);

    const uint8_t* srcBytes = static_cast<const uint8_t*>(data);
    uint8_t* dst = self->videoRgba_.data();

    if (self->pixelFormat_ == RETRO_PIXEL_FORMAT_RGB565) {
        for (unsigned y = 0; y < height; ++y) {
            const uint16_t* row = reinterpret_cast<const uint16_t*>(srcBytes + y * pitch);
            for (unsigned x = 0; x < width; ++x) {
                uint16_t px = row[x];
                uint8_t r = static_cast<uint8_t>(((px >> 11) & 0x1F) * 255 / 31);
                uint8_t g = static_cast<uint8_t>(((px >> 5) & 0x3F) * 255 / 63);
                uint8_t b = static_cast<uint8_t>((px & 0x1F) * 255 / 31);
                size_t di = (static_cast<size_t>(y) * width + x) * 4;
                dst[di + 0] = r;
                dst[di + 1] = g;
                dst[di + 2] = b;
                dst[di + 3] = 255;
            }
        }
    } else if (self->pixelFormat_ == RETRO_PIXEL_FORMAT_XRGB8888) {
        for (unsigned y = 0; y < height; ++y) {
            const uint32_t* row = reinterpret_cast<const uint32_t*>(srcBytes + y * pitch);
            for (unsigned x = 0; x < width; ++x) {
                uint32_t px = row[x];
                size_t di = (static_cast<size_t>(y) * width + x) * 4;
                dst[di + 0] = static_cast<uint8_t>((px >> 16) & 0xFF);
                dst[di + 1] = static_cast<uint8_t>((px >> 8) & 0xFF);
                dst[di + 2] = static_cast<uint8_t>(px & 0xFF);
                dst[di + 3] = 255;
            }
        }
    } else {
        // 0RGB1555
        for (unsigned y = 0; y < height; ++y) {
            const uint16_t* row = reinterpret_cast<const uint16_t*>(srcBytes + y * pitch);
            for (unsigned x = 0; x < width; ++x) {
                uint16_t px = row[x];
                uint8_t r = static_cast<uint8_t>(((px >> 10) & 0x1F) * 255 / 31);
                uint8_t g = static_cast<uint8_t>(((px >> 5) & 0x1F) * 255 / 31);
                uint8_t b = static_cast<uint8_t>((px & 0x1F) * 255 / 31);
                size_t di = (static_cast<size_t>(y) * width + x) * 4;
                dst[di + 0] = r;
                dst[di + 1] = g;
                dst[di + 2] = b;
                dst[di + 3] = 255;
            }
        }
    }
    self->videoDirty_ = true;
}

void LibretroHost::audioSampleCallback(int16_t left, int16_t right) {
    auto* self = sInstance_;
    if (!self || !self->audioCb_) return;
    int16_t frame[2] = {left, right};
    self->audioCb_(frame, 1, self->sampleRate_);
}

size_t LibretroHost::audioBatchCallback(const int16_t* data, size_t frames) {
    auto* self = sInstance_;
    if (self && self->audioCb_ && data && frames > 0) {
        self->audioCb_(data, frames, self->sampleRate_);
    }
    return frames;
}

void LibretroHost::inputPollCallback() {}

int16_t LibretroHost::inputStateCallback(unsigned port, unsigned device, unsigned /*index*/, unsigned id) {
    auto* self = sInstance_;
    if (!self) return 0;

    if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_JOYPAD) {
        if (id >= 16) return 0;
        bool p0Lg = false;
        bool p1Lg = false;
        {
            std::lock_guard<std::mutex> lock(self->controllerMutex_);
            p0Lg = (self->selectedPortDevice_[0] & RETRO_DEVICE_MASK) == RETRO_DEVICE_LIGHTGUN;
            p1Lg = (self->selectedPortDevice_[1] & RETRO_DEVICE_MASK) == RETRO_DEVICE_LIGHTGUN;
        }
        bool routeToPort = (port == 0 && !p0Lg) || (port == 1 && p0Lg && !p1Lg);
        if (!routeToPort) return 0;
        uint32_t mask = self->joypadMask_.load(std::memory_order_relaxed);
        return (mask & (1u << id)) ? 1 : 0;
    }

    if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_LIGHTGUN) {
        if (port > 1) {
            return (id == RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN) ? 1 : 0;
        }
        LightgunState lg;
        {
            std::lock_guard<std::mutex> lock(self->lightgunMutex_);
            lg = self->lightgunState_;
        }
        if (!self->loggedFirstLightgunPoll_.exchange(true)) {
            LOGI("Lightgun poll active: port=%u device=%u id=%u", port, device, id);
        }
        if (id == RETRO_DEVICE_ID_LIGHTGUN_TRIGGER) {
            bool prevTrig = self->prevLoggedTrigger_.exchange(lg.trigger);
            if (lg.trigger && !prevTrig) {
                LOGI("Lightgun trigger DOWN: port=%u x=%d y=%d offscreen=%d start=%d",
                     port, lg.screenX, lg.screenY, lg.offscreen ? 1 : 0, lg.start ? 1 : 0);
            }
        }
        uint32_t mask = self->joypadMask_.load(std::memory_order_relaxed);
        switch (id) {
            case RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X: return lg.screenX;
            case RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y: return lg.screenY;
            case RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN: return lg.offscreen ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_TRIGGER: return lg.trigger ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_RELOAD: return lg.reload ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_AUX_A: return lg.auxA ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_AUX_B: return lg.auxB ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_START: return lg.start ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_SELECT: return lg.select ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_DPAD_UP: return (mask & (1u << 4)) ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_DPAD_DOWN: return (mask & (1u << 5)) ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_DPAD_LEFT: return (mask & (1u << 6)) ? 1 : 0;
            case RETRO_DEVICE_ID_LIGHTGUN_DPAD_RIGHT: return (mask & (1u << 7)) ? 1 : 0;
            default: return 0;
        }
    }

    if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_POINTER) {
        if (port > 1) return 0;
        LightgunState lg;
        {
            std::lock_guard<std::mutex> lock(self->lightgunMutex_);
            lg = self->lightgunState_;
        }
        if (!self->loggedFirstLightgunPoll_.exchange(true)) {
            LOGI("Pointer poll active: port=%u device=%u id=%u", port, device, id);
        }
        switch (id) {
            case RETRO_DEVICE_ID_POINTER_X: return lg.offscreen ? 0 : lg.screenX;
            case RETRO_DEVICE_ID_POINTER_Y: return lg.offscreen ? 0 : lg.screenY;
            case RETRO_DEVICE_ID_POINTER_PRESSED: return lg.trigger ? 1 : 0;
            case RETRO_DEVICE_ID_POINTER_COUNT: return lg.trigger ? 1 : 0;
            default: return 0;
        }
    }
    return 0;
}

void LibretroHost::logCallback(enum retro_log_level level, const char* fmt, ...) {
    if (level < RETRO_LOG_INFO) return;
    va_list args;
    va_start(args, fmt);
    __android_log_vprint(ANDROID_LOG_INFO, "LibretroCore", fmt, args);
    va_end(args);
}

}  // namespace retro
