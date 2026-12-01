#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "libretro.h"

namespace retro {

using AudioCallback = std::function<void(const int16_t* stereoSamples, size_t numFrames, double sampleRate)>;

struct CoreOption {
    std::string key;
    std::string desc;
    std::vector<std::string> values;
    int selectedIdx = 0;
};

struct ControllerDeviceOption {
    std::string desc;
    unsigned id = 0;
};

struct LightgunState {
    int16_t screenX = 0;
    int16_t screenY = 0;
    bool offscreen = true;
    bool trigger = false;
    bool reload = false;
    bool auxA = false;
    bool auxB = false;
    bool start = false;
    bool select = false;
};

class LibretroHost {
public:
    LibretroHost() = default;
    ~LibretroHost();

    LibretroHost(const LibretroHost&) = delete;
    LibretroHost& operator=(const LibretroHost&) = delete;

    void setDirectories(const std::string& systemDir, const std::string& saveDir);
    void setStatesDirectory(const std::string& statesDir);
    void setConfigDirectory(const std::string& configDir);
    void setAudioCallback(AudioCallback cb);

    std::vector<CoreOption> getCoreOptions() const;
    void setCoreOption(const std::string& key, int valueIdx);
    bool saveCoreOptionsGlobal();
    bool saveCoreOptionsGame();
    bool clearCoreOptionsGame();

    std::vector<ControllerDeviceOption> getPortDevices(unsigned port) const;
    unsigned getSelectedPortDevice(unsigned port) const;
    void setPortDevice(unsigned port, unsigned deviceId);
    bool isAnyPortLightgun() const;
    void setLightgunState(const LightgunState& lg);

    bool loadGame(const std::string& corePath, const std::string& romPath);
    void unload();

    void setPaused(bool paused);
    bool saveState(int slot);
    bool loadState(int slot);
    void resetGame();
    bool isLoaded() const { return loaded_.load(); }
    void setJoypadMask(uint32_t mask) { joypadMask_.store(mask, std::memory_order_relaxed); }

    // Copies latest emulator frame into outRgba if a new frame is ready.
    bool consumeVideoFrame(std::vector<uint8_t>& outRgba, int& outW, int& outH);

    double fps() const { return fps_; }
    double sampleRate() const { return sampleRate_; }
    std::string currentRomName() const { return romName_; }

private:
    static LibretroHost* sInstance_;

    static bool envCallback(unsigned cmd, void* data);
    static void videoCallback(const void* data, unsigned width, unsigned height, size_t pitch);
    static void audioSampleCallback(int16_t left, int16_t right);
    static size_t audioBatchCallback(const int16_t* data, size_t frames);
    static void inputPollCallback();
    static int16_t inputStateCallback(unsigned port, unsigned device, unsigned index, unsigned id);
    static void logCallback(enum retro_log_level level, const char* fmt, ...);

    void emuThreadFunc();
    void loadSram();
    void saveSram();

    void* dlHandle_ = nullptr;
    retro_system_info sysInfo_{};
    retro_system_av_info avInfo_{};

    // Core function pointers
    void (*fnInit_)() = nullptr;
    void (*fnDeinit_)() = nullptr;
    void (*fnGetSysInfo_)(struct retro_system_info*) = nullptr;
    void (*fnGetAvInfo_)(struct retro_system_av_info*) = nullptr;
    void (*fnSetEnv_)(retro_environment_t) = nullptr;
    void (*fnSetVideo_)(retro_video_refresh_t) = nullptr;
    void (*fnSetAudio_)(retro_audio_sample_t) = nullptr;
    void (*fnSetAudioBatch_)(retro_audio_sample_batch_t) = nullptr;
    void (*fnSetInputPoll_)(retro_input_poll_t) = nullptr;
    void (*fnSetInputState_)(retro_input_state_t) = nullptr;
    void (*fnSetControllerPort_)(unsigned, unsigned) = nullptr;
    void (*fnReset_)() = nullptr;
    void (*fnRun_)() = nullptr;
    bool (*fnLoadGame_)(const struct retro_game_info*) = nullptr;
    void (*fnUnloadGame_)() = nullptr;
    void* (*fnGetMemData_)(unsigned) = nullptr;
    size_t (*fnGetMemSize_)(unsigned) = nullptr;
    size_t (*fnSerializeSize_)() = nullptr;
    bool (*fnSerialize_)(void*, size_t) = nullptr;
    bool (*fnUnserialize_)(const void*, size_t) = nullptr;

    std::string systemDir_ = "/sdcard/RetroDaydream/bios";
    std::string saveDir_ = "/sdcard/RetroDaydream/saves";
    std::string statesDir_ = "/sdcard/RetroDaydream/states";
    std::string configDir_ = "/sdcard/RetroDaydream/config";
    std::string coreTag_;
    std::string romPath_;
    std::string romName_;

    mutable std::mutex optionsMutex_;
    std::vector<CoreOption> options_;
    std::atomic<bool> varsUpdated_{false};

    mutable std::mutex controllerMutex_;
    std::vector<ControllerDeviceOption> portDevices_[2];
    unsigned selectedPortDevice_[2] = {RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD};

    mutable std::mutex lightgunMutex_;
    LightgunState lightgunState_;
    std::atomic<bool> loggedFirstLightgunPoll_{false};
    std::atomic<bool> prevLoggedTrigger_{false};

    retro_pixel_format pixelFormat_ = RETRO_PIXEL_FORMAT_0RGB1555;
    double fps_ = 60.0;
    double sampleRate_ = 44100.0;

    std::atomic<bool> loaded_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::atomic<uint32_t> joypadMask_{0};

    std::thread emuThread_;
    std::mutex runMutex_;

    std::mutex videoMutex_;
    std::vector<uint8_t> videoRgba_;
    int videoW_ = 0;
    int videoH_ = 0;
    bool videoDirty_ = false;

    AudioCallback audioCb_;
};

}  // namespace retro
