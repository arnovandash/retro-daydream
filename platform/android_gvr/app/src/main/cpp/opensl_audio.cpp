#include "opensl_audio.h"

#include <android/log.h>
#include <algorithm>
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

    const SLInterfaceID ids[1] = {SL_IID_BUFFERQUEUE};
    const SLboolean req[1] = {SL_BOOLEAN_TRUE};
    res = (*engine_)->CreateAudioPlayer(engine_, &playerObj_, &audioSrc, &audioSnk, 1, ids, req);
    if (res != SL_RESULT_SUCCESS) {
        LOGE("CreateAudioPlayer failed: %d", res);
        return false;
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
    std::lock_guard<std::mutex> lock(ringMutex_);
    ringRead_ = 0;
    ringWrite_ = 0;
    ringCount_ = 0;
    resampleFrac_ = 0.0;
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
        return;
    }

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

    (*playerBq_)->Enqueue(playerBq_, buf.data(), static_cast<SLuint32>(kBufferFrames * 2 * sizeof(int16_t)));
}

}  // namespace retro
