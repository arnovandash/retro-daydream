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

    struct SpatialParams {
        bool enabled = false;
        float roomWet = 0.0f;  // 0.0 in Void, ~0.13 in Lounge/Neon/Passthrough
        // Left and right TV speaker positions in GVR head space (+X right, +Y up, -Z forward), meters.
        float spkL[3] = {-0.72f, 0.0f, -2.2f};
        float spkR[3] = {0.72f, 0.0f, -2.2f};
    };
    void setSpatialParams(const SpatialParams& params);

private:
    static void bqCallback(SLAndroidSimpleBufferQueueItf bq, void* context);
    void enqueueNextBuffer();

    static constexpr int kOutRate = 44100;
    static constexpr size_t kBufferFrames = 256;
    static constexpr size_t kRingFrames = 16384;  // ~370 ms max ring
    static constexpr size_t kMaxRingLatencyFrames = 3072;  // ~70 ms latency cap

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

    struct SpeakerDsp {
        float gL = 0.7f;
        float gR = 0.7f;
        float dL = 0.0f;
        float dR = 0.0f;
        float lpL = 1.0f;
        float lpR = 1.0f;
        float zL = 0.0f;
        float zR = 0.0f;
    };

    std::mutex spatialMutex_;
    SpatialParams targetSpatial_;
    static constexpr size_t kItdDelayLen = 64;
    float itdBufL_[kItdDelayLen]{};
    float itdBufR_[kItdDelayLen]{};
    size_t itdWrite_ = 0;
    SpeakerDsp dspL_;
    SpeakerDsp dspR_;

    static constexpr size_t kRoomDelayLen = 4096;  // ~93 ms @ 44.1 kHz
    float roomBufL_[kRoomDelayLen]{};
    float roomBufR_[kRoomDelayLen]{};
    size_t roomWrite_ = 0;
    float roomLpL_ = 0.0f;
    float roomLpR_ = 0.0f;

    static constexpr size_t kTailLenL = 1499;
    static constexpr size_t kTailLenR = 1787;
    float tailBufL_[kTailLenL]{};
    float tailBufR_[kTailLenR]{};
    size_t tailIdxL_ = 0;
    size_t tailIdxR_ = 0;
    float tailLpL_ = 0.0f;
    float tailLpR_ = 0.0f;
};

}  // namespace retro
