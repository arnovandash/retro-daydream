#include "opensl_audio.h"

#include <android/log.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RetroDaydream", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RetroDaydream", __VA_ARGS__)

namespace retro {

OpenSlAudio::~OpenSlAudio() {
    destroy();
}

bool OpenSlAudio::init() {
    if (engineObj_) return true;

    ring_.assign(kRingFrames * 2, 0);
    buffers_[0].assign(kBufferFrames * 2, 0);
    buffers_[1].assign(kBufferFrames * 2, 0);

    SLresult res = slCreateEngine(&engineObj_, 0, nullptr, 0, nullptr, nullptr);
    if (res != SL_RESULT_SUCCESS) {
        LOGE("slCreateEngine failed: %d", res);
        return false;
    }
    res = (*engineObj_)->Realize(engineObj_, SL_BOOLEAN_FALSE);
    if (res != SL_RESULT_SUCCESS) return false;

    res = (*engineObj_)->GetInterface(engineObj_, SL_IID_ENGINE, &engine_);
    if (res != SL_RESULT_SUCCESS) return false;

    res = (*engine_)->CreateOutputMix(engine_, &outputMixObj_, 0, nullptr, nullptr);
    if (res != SL_RESULT_SUCCESS) return false;
    res = (*outputMixObj_)->Realize(outputMixObj_, SL_BOOLEAN_FALSE);
    if (res != SL_RESULT_SUCCESS) return false;

    SLDataLocator_AndroidSimpleBufferQueue locBufq{SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, 2};
    SLDataFormat_PCM fmtPcm{
        SL_DATAFORMAT_PCM,
        2,
        SL_SAMPLINGRATE_44_1,
        SL_PCMSAMPLEFORMAT_FIXED_16,
        SL_PCMSAMPLEFORMAT_FIXED_16,
        SL_SPEAKER_FRONT_LEFT | SL_SPEAKER_FRONT_RIGHT,
        SL_BYTEORDER_LITTLEENDIAN,
    };
    SLDataSource audioSrc{&locBufq, &fmtPcm};
    SLDataLocator_OutputMix locOutmix{SL_DATALOCATOR_OUTPUTMIX, outputMixObj_};
    SLDataSink audioSnk{&locOutmix, nullptr};

    const SLInterfaceID ids[2] = {SL_IID_BUFFERQUEUE, SL_IID_ANDROIDCONFIGURATION};
    const SLboolean req[2] = {SL_BOOLEAN_TRUE, SL_BOOLEAN_FALSE};
    res = (*engine_)->CreateAudioPlayer(engine_, &playerObj_, &audioSrc, &audioSnk, 2, ids, req);
    if (res != SL_RESULT_SUCCESS) {
        LOGE("CreateAudioPlayer failed: %d", res);
        return false;
    }
    SLAndroidConfigurationItf androidCfg = nullptr;
    if ((*playerObj_)->GetInterface(playerObj_, SL_IID_ANDROIDCONFIGURATION, &androidCfg) == SL_RESULT_SUCCESS &&
        androidCfg != nullptr) {
        SLint32 streamType = SL_ANDROID_STREAM_MEDIA;
        (*androidCfg)->SetConfiguration(androidCfg, SL_ANDROID_KEY_STREAM_TYPE, &streamType, sizeof(streamType));
        SLuint32 perfMode = SL_ANDROID_PERFORMANCE_LATENCY;
        (*androidCfg)->SetConfiguration(androidCfg, SL_ANDROID_KEY_PERFORMANCE_MODE, &perfMode, sizeof(perfMode));
    }
    res = (*playerObj_)->Realize(playerObj_, SL_BOOLEAN_FALSE);
    if (res != SL_RESULT_SUCCESS) return false;

    res = (*playerObj_)->GetInterface(playerObj_, SL_IID_PLAY, &playerPlay_);
    if (res != SL_RESULT_SUCCESS) return false;

    res = (*playerObj_)->GetInterface(playerObj_, SL_IID_BUFFERQUEUE, &playerBq_);
    if (res != SL_RESULT_SUCCESS) return false;

    res = (*playerBq_)->RegisterCallback(playerBq_, bqCallback, this);
    if (res != SL_RESULT_SUCCESS) return false;

    res = (*playerPlay_)->SetPlayState(playerPlay_, SL_PLAYSTATE_PLAYING);
    if (res != SL_RESULT_SUCCESS) return false;

    enqueueNextBuffer();
    enqueueNextBuffer();
    LOGI("OpenSL ES audio initialized (%d Hz stereo)", kOutRate);
    return true;
}

void OpenSlAudio::destroy() {
    if (playerPlay_) {
        (*playerPlay_)->SetPlayState(playerPlay_, SL_PLAYSTATE_STOPPED);
    }
    if (playerObj_) {
        (*playerObj_)->Destroy(playerObj_);
        playerObj_ = nullptr;
        playerPlay_ = nullptr;
        playerBq_ = nullptr;
    }
    if (outputMixObj_) {
        (*outputMixObj_)->Destroy(outputMixObj_);
        outputMixObj_ = nullptr;
    }
    if (engineObj_) {
        (*engineObj_)->Destroy(engineObj_);
        engineObj_ = nullptr;
        engine_ = nullptr;
    }
}

void OpenSlAudio::clear() {
    {
        std::lock_guard<std::mutex> lock(ringMutex_);
        ringRead_ = 0;
        ringWrite_ = 0;
        ringCount_ = 0;
        resampleFrac_ = 0.0;
    }
    std::memset(itdBufL_, 0, sizeof(itdBufL_));
    std::memset(itdBufR_, 0, sizeof(itdBufR_));
    std::memset(roomBufL_, 0, sizeof(roomBufL_));
    std::memset(roomBufR_, 0, sizeof(roomBufR_));
    std::memset(tailBufL_, 0, sizeof(tailBufL_));
    std::memset(tailBufR_, 0, sizeof(tailBufR_));
    roomLpL_ = 0.0f;
    roomLpR_ = 0.0f;
    tailIdxL_ = 0;
    tailIdxR_ = 0;
    tailLpL_ = 0.0f;
    tailLpR_ = 0.0f;
    dspL_.zL = 0.0f;
    dspL_.zR = 0.0f;
    dspR_.zL = 0.0f;
    dspR_.zR = 0.0f;
}

void OpenSlAudio::setSpatialParams(const SpatialParams& params) {
    std::lock_guard<std::mutex> lock(spatialMutex_);
    targetSpatial_ = params;
}

void OpenSlAudio::pushSamples(const int16_t* stereoSamples, size_t numFrames, double srcSampleRate) {
    if (!stereoSamples || numFrames == 0 || srcSampleRate < 1000.0) return;

    std::lock_guard<std::mutex> lock(ringMutex_);
    const double step = srcSampleRate / static_cast<double>(kOutRate);

    if (std::abs(step - 1.0) < 0.002) {
        for (size_t i = 0; i < numFrames; ++i) {
            if (ringCount_ >= kRingFrames) break;
            ring_[ringWrite_ * 2 + 0] = stereoSamples[i * 2 + 0];
            ring_[ringWrite_ * 2 + 1] = stereoSamples[i * 2 + 1];
            ringWrite_ = (ringWrite_ + 1) % kRingFrames;
            ++ringCount_;
        }
    } else {
        double pos = resampleFrac_;
        while (pos < static_cast<double>(numFrames)) {
            if (ringCount_ >= kRingFrames) break;
            size_t i0 = static_cast<size_t>(pos);
            size_t i1 = std::min(i0 + 1, numFrames - 1);
            float frac = static_cast<float>(pos - static_cast<double>(i0));

            float l = static_cast<float>(stereoSamples[i0 * 2 + 0]) * (1.0f - frac) +
                      static_cast<float>(stereoSamples[i1 * 2 + 0]) * frac;
            float r = static_cast<float>(stereoSamples[i0 * 2 + 1]) * (1.0f - frac) +
                      static_cast<float>(stereoSamples[i1 * 2 + 1]) * frac;

            ring_[ringWrite_ * 2 + 0] = static_cast<int16_t>(l);
            ring_[ringWrite_ * 2 + 1] = static_cast<int16_t>(r);
            ringWrite_ = (ringWrite_ + 1) % kRingFrames;
            ++ringCount_;
            pos += step;
        }
        resampleFrac_ = pos - static_cast<double>(numFrames);
        if (resampleFrac_ < 0.0) resampleFrac_ = 0.0;
    }

    if (ringCount_ > kMaxRingLatencyFrames) {
        size_t drop = ringCount_ - kMaxRingLatencyFrames;
        ringRead_ = (ringRead_ + drop) % kRingFrames;
        ringCount_ = kMaxRingLatencyFrames;
    }
}

void OpenSlAudio::bqCallback(SLAndroidSimpleBufferQueueItf /*bq*/, void* context) {
    reinterpret_cast<OpenSlAudio*>(context)->enqueueNextBuffer();
}

void OpenSlAudio::enqueueNextBuffer() {
    auto& buf = buffers_[activeBuf_];
    activeBuf_ = 1 - activeBuf_;

    {
        std::lock_guard<std::mutex> lock(ringMutex_);
        size_t avail = std::min(ringCount_, kBufferFrames);
        for (size_t i = 0; i < avail; ++i) {
            buf[i * 2 + 0] = ring_[ringRead_ * 2 + 0];
            buf[i * 2 + 1] = ring_[ringRead_ * 2 + 1];
            ringRead_ = (ringRead_ + 1) % kRingFrames;
        }
        ringCount_ -= avail;
        if (avail < kBufferFrames) {
            std::memset(&buf[avail * 2], 0, (kBufferFrames - avail) * 2 * sizeof(int16_t));
        }
    }

    SpatialParams spatial;
    {
        std::lock_guard<std::mutex> lock(spatialMutex_);
        spatial = targetSpatial_;
    }

    if (spatial.enabled) {
        auto computeSpeakerTargets = [](const float pos[3],
                                        float& outGL,
                                        float& outGR,
                                        float& outDL,
                                        float& outDR,
                                        float& outLpL,
                                        float& outLpR) {
            float dist = std::sqrt(pos[0] * pos[0] + pos[1] * pos[1] + pos[2] * pos[2]);
            float safeDist = std::clamp(dist, 0.55f, 10.0f);
            float dx = (dist > 1e-4f) ? (pos[0] / dist) : 0.0f;
            float dz = (dist > 1e-4f) ? (pos[2] / dist) : -1.0f;

            // True inverse-distance rolloff (unity ~1.8m, clearly quieter as you walk away) + air absorption.
            float distGain = std::clamp(1.8f / (0.35f + 0.80f * safeDist), 0.14f, 1.45f);
            float airLp = std::clamp(1.0f - 0.08f * std::max(0.0f, safeDist - 1.5f), 0.35f, 1.0f);
            float back = std::max(0.0f, dz);
            float backGain = 1.0f - 0.18f * back;
            float backLp = 1.0f - 0.68f * back;

            outGL = distGain * backGain * (0.72f - 0.44f * dx);
            outGR = distGain * backGain * (0.72f + 0.44f * dx);

            float shadowL = 1.0f - 0.72f * std::max(0.0f, dx);
            float shadowR = 1.0f - 0.72f * std::max(0.0f, -dx);
            outLpL = std::clamp(std::min({shadowL, backLp, airLp}), 0.20f, 1.0f);
            outLpR = std::clamp(std::min({shadowR, backLp, airLp}), 0.20f, 1.0f);

            float itd = 28.0f * std::clamp(dx, -1.0f, 1.0f);
            outDL = (itd > 0.0f) ? itd : 0.0f;
            outDR = (itd < 0.0f) ? -itd : 0.0f;
        };

        auto readItd = [](const float* delayBuf, size_t writeIdx, float delay) -> float {
            size_t d0 = static_cast<size_t>(delay);
            float frac = delay - static_cast<float>(d0);
            float s0 = delayBuf[(writeIdx - d0) & (kItdDelayLen - 1)];
            float s1 = delayBuf[(writeIdx - d0 - 1) & (kItdDelayLen - 1)];
            return s0 + frac * (s1 - s0);
        };

        float tGL0 = 0.0f, tGR0 = 0.0f, tDL0 = 0.0f, tDR0 = 0.0f, tLpL0 = 1.0f, tLpR0 = 1.0f;
        float tGL1 = 0.0f, tGR1 = 0.0f, tDL1 = 0.0f, tDR1 = 0.0f, tLpL1 = 1.0f, tLpR1 = 1.0f;
        computeSpeakerTargets(spatial.spkL, tGL0, tGR0, tDL0, tDR0, tLpL0, tLpR0);
        computeSpeakerTargets(spatial.spkR, tGL1, tGR1, tDL1, tDR1, tLpL1, tLpR1);

        // TVCorner acoustic room parameters: mean TV distance & azimuth drive DRR + 8-tap early reflections.
        float dL = std::sqrt(spatial.spkL[0] * spatial.spkL[0] + spatial.spkL[1] * spatial.spkL[1] + spatial.spkL[2] * spatial.spkL[2]);
        float dR = std::sqrt(spatial.spkR[0] * spatial.spkR[0] + spatial.spkR[1] * spatial.spkR[1] + spatial.spkR[2] * spatial.spkR[2]);
        float avgDist = std::clamp(0.5f * (dL + dR), 0.55f, 10.0f);
        float azL = (dL > 1e-4f) ? (spatial.spkL[0] / dL) : 0.0f;
        float azR = (dR > 1e-4f) ? (spatial.spkR[0] / dR) : 0.0f;
        float avgAz = std::clamp(0.5f * (azL + azR), -1.0f, 1.0f);
        float roomDistGain = std::clamp(1.8f / (1.0f + 0.28f * avgDist), 0.30f, 1.15f);
        float roomScale = std::clamp(avgDist / 3.0f, 0.7f, 1.5f);

        static constexpr size_t kEarlyDelays[8] = {198, 344, 503, 714, 948, 1191, 1477, 1808};
        static constexpr float kEarlyNear[8] = {0.32f, 0.25f, 0.23f, 0.18f, 0.16f, 0.12f, 0.10f, 0.08f};
        static constexpr float kEarlyFar[8] = {0.24f, 0.29f, 0.19f, 0.21f, 0.14f, 0.15f, 0.09f, 0.09f};
        size_t tapD[8]{};
        float tapGL[8]{};
        float tapGR[8]{};
        float bias = 0.5f * std::abs(avgAz);
        for (int t = 0; t < 8; ++t) {
            tapD[t] = std::clamp(static_cast<size_t>(kEarlyDelays[t] * roomScale), size_t{1}, kRoomDelayLen - 1);
            float midG = 0.5f * (kEarlyNear[t] + kEarlyFar[t]);
            float nG = midG + (kEarlyNear[t] - midG) * (bias * 2.0f);
            float fG = midG + (kEarlyFar[t] - midG) * (bias * 2.0f);
            tapGL[t] = (avgAz <= 0.0f) ? nG : fG;
            tapGR[t] = (avgAz <= 0.0f) ? fG : nG;
        }

        constexpr float kSmooth = 0.0025f;
        for (size_t i = 0; i < kBufferFrames; ++i) {
            float inL = static_cast<float>(buf[i * 2 + 0]) * (1.0f / 32768.0f);
            float inR = static_cast<float>(buf[i * 2 + 1]) * (1.0f / 32768.0f);

            dspL_.gL += kSmooth * (tGL0 - dspL_.gL);
            dspL_.gR += kSmooth * (tGR0 - dspL_.gR);
            dspL_.dL += kSmooth * (tDL0 - dspL_.dL);
            dspL_.dR += kSmooth * (tDR0 - dspL_.dR);
            dspL_.lpL += kSmooth * (tLpL0 - dspL_.lpL);
            dspL_.lpR += kSmooth * (tLpR0 - dspL_.lpR);

            dspR_.gL += kSmooth * (tGL1 - dspR_.gL);
            dspR_.gR += kSmooth * (tGR1 - dspR_.gR);
            dspR_.dL += kSmooth * (tDL1 - dspR_.dL);
            dspR_.dR += kSmooth * (tDR1 - dspR_.dR);
            dspR_.lpL += kSmooth * (tLpL1 - dspR_.lpL);
            dspR_.lpR += kSmooth * (tLpR1 - dspR_.lpR);

            itdWrite_ = (itdWrite_ + 1) & (kItdDelayLen - 1);
            itdBufL_[itdWrite_] = inL;
            itdBufR_[itdWrite_] = inR;

            float sLL = readItd(itdBufL_, itdWrite_, dspL_.dL);
            float sLR = readItd(itdBufL_, itdWrite_, dspL_.dR);
            dspL_.zL += dspL_.lpL * (sLL - dspL_.zL);
            dspL_.zR += dspL_.lpR * (sLR - dspL_.zR);

            float sRL = readItd(itdBufR_, itdWrite_, dspR_.dL);
            float sRR = readItd(itdBufR_, itdWrite_, dspR_.dR);
            dspR_.zL += dspR_.lpL * (sRL - dspR_.zL);
            dspR_.zR += dspR_.lpR * (sRR - dspR_.zR);

            float outL = dspL_.zL * dspL_.gL + dspR_.zL * dspR_.gL;
            float outR = dspL_.zR * dspL_.gR + dspR_.zR * dspR_.gR;

            if (spatial.roomWet > 0.001f) {
                float roomIn = 0.5f * (inL + inR) * roomDistGain;
                roomWrite_ = (roomWrite_ + 1) & (kRoomDelayLen - 1);
                roomBufL_[roomWrite_] = roomIn;
                roomBufR_[roomWrite_] = roomIn;

                float earlyL = 0.0f;
                float earlyR = 0.0f;
                for (int t = 0; t < 8; ++t) {
                    size_t idx = (roomWrite_ - tapD[t]) & (kRoomDelayLen - 1);
                    earlyL += roomBufL_[idx] * tapGL[t];
                    earlyR += roomBufR_[idx] * tapGR[t];
                }
                roomLpL_ += 0.45f * (earlyL - roomLpL_);
                roomLpR_ += 0.45f * (earlyR - roomLpR_);

                // Cross-coupled damped diffuse stereo tail (TVCorner living-room style).
                float dTailL = tailBufL_[tailIdxL_];
                float dTailR = tailBufR_[tailIdxR_];
                tailLpL_ += 0.45f * (dTailL - tailLpL_);
                tailLpR_ += 0.45f * (dTailR - tailLpR_);
                tailBufL_[tailIdxL_] = roomLpL_ * 0.45f + tailLpR_ * 0.48f;
                tailBufR_[tailIdxR_] = roomLpR_ * 0.45f + tailLpL_ * 0.48f;
                tailIdxL_ = (tailIdxL_ + 1) % kTailLenL;
                tailIdxR_ = (tailIdxR_ + 1) % kTailLenR;

                outL += (roomLpL_ * 0.42f + tailLpL_ * 0.35f) * spatial.roomWet;
                outR += (roomLpR_ * 0.42f + tailLpR_ * 0.35f) * spatial.roomWet;
            }

            buf[i * 2 + 0] = static_cast<int16_t>(std::clamp(outL, -1.0f, 1.0f) * 32767.0f);
            buf[i * 2 + 1] = static_cast<int16_t>(std::clamp(outR, -1.0f, 1.0f) * 32767.0f);
        }
    }

    (*playerBq_)->Enqueue(playerBq_, buf.data(), static_cast<SLuint32>(kBufferFrames * 2 * sizeof(int16_t)));
}

}  // namespace retro
