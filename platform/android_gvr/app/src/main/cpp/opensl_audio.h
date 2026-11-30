#pragma once

#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>

#include <array>
#include <cstdint>
#include <mutex>
#include <vector>

namespace retro {

class OpenSlAudio {
public:
    OpenSlAudio() = default;
    ~OpenSlAudio();

    OpenSlAudio(const OpenSlAudio&) = delete;
    OpenSlAudio& operator=(const OpenSlAudio&) = delete;

    bool init();
    void destroy();

    void pushSamples(const int16_t* stereoSamples, size_t numFrames, double srcSampleRate);
    void clear();

private:
    static void bqCallback(SLAndroidSimpleBufferQueueItf bq, void* context);
    void enqueueNextBuffer();

    static constexpr int kOutRate = 44100;
    static constexpr size_t kBufferFrames = 512;
    static constexpr size_t kRingFrames = 16384;  // ~370 ms max ring

    SLObjectItf engineObj_ = nullptr;
    SLEngineItf engine_ = nullptr;
    SLObjectItf outputMixObj_ = nullptr;
    SLObjectItf playerObj_ = nullptr;
    SLPlayItf playerPlay_ = nullptr;
    SLAndroidSimpleBufferQueueItf playerBq_ = nullptr;

    std::array<std::vector<int16_t>, 2> buffers_;
    int activeBuf_ = 0;

    std::mutex ringMutex_;
    std::vector<int16_t> ring_;
    size_t ringRead_ = 0;
    size_t ringWrite_ = 0;
    size_t ringCount_ = 0;
    double resampleFrac_ = 0.0;
};

}  // namespace retro
