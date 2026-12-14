#pragma once

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#ifndef VICERADIO_NO_MF
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#endif

namespace vice_radio {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct SpatialParams {
    float gain = 1.0f;     // Final master gain 0..1
    float pan = 0.0f;      // -1 left .. +1 right
    float muffle = 0.0f;   // 0 clear cabin .. 1 heavily muffled outside car
    float distance = 0.0f; // Distance to vehicle in meters
    bool audible = true;
};

inline SpatialParams computeSpatialParams(bool inVehicle,
                                          bool vehExists,
                                          Vec3 playerPos,
                                          Vec3 vehPos,
                                          Vec3 camPos,
                                          float camYawDeg,
                                          float userVolume01,
                                          float outsideRangeMeters) {
    SpatialParams out{};
    float vol = std::clamp(userVolume01, 0.0f, 1.0f);
    if (inVehicle) {
        out.gain = vol;
        out.pan = 0.0f;
        out.muffle = 0.0f;
        out.distance = 0.0f;
        out.audible = (vol > 0.001f);
        return out;
    }

    if (!vehExists || outsideRangeMeters <= 0.5f) {
        out.gain = 0.0f;
        out.pan = 0.0f;
        out.muffle = 1.0f;
        out.distance = 999.0f;
        out.audible = false;
        return out;
    }

    float pdx = vehPos.x - playerPos.x;
    float pdy = vehPos.y - playerPos.y;
    float pdz = vehPos.z - playerPos.z;
    float dist = std::sqrt(pdx * pdx + pdy * pdy + pdz * pdz);
    out.distance = dist;

    constexpr float kOutsideBase = 0.44f;  // Car cabin doors/glass soften exterior level
    constexpr float kNearFlatDist = 2.5f;
    float atten = 0.0f;
    if (dist >= outsideRangeMeters) {
        atten = 0.0f;
    } else if (dist <= kNearFlatDist) {
        atten = 1.0f;
    } else {
        float t = (dist - kNearFlatDist) / std::max(0.5f, outsideRangeMeters - kNearFlatDist);
        t = std::clamp(t, 0.0f, 1.0f);
        atten = (1.0f - t) * (1.0f - t);
    }

    out.gain = vol * kOutsideBase * atten;

    float muffleT = std::clamp((dist - kNearFlatDist) / std::max(1.0f, outsideRangeMeters - kNearFlatDist), 0.0f, 1.0f);
    out.muffle = 0.78f + 0.20f * muffleT;

    // RAGE yaw (deg): 0 = North (+Y), +90 = West (-X). Right vector = (cos(yaw), sin(yaw)).
    constexpr float kDegToRad = 3.14159265f / 180.0f;
    float yawRad = camYawDeg * kDegToRad;
    float rightX = std::cos(yawRad);
    float rightY = std::sin(yawRad);

    float cdx = vehPos.x - camPos.x;
    float cdy = vehPos.y - camPos.y;
    float horiz = std::sqrt(cdx * cdx + cdy * cdy);
    if (horiz > 0.25f) {
        float dotRight = (cdx * rightX + cdy * rightY) / horiz;
        out.pan = std::clamp(dotRight, -1.0f, 1.0f) * 0.82f;
    } else {
        out.pan = 0.0f;
    }

    out.audible = (out.gain > 0.002f);
    return out;
}

class SpatialDspState {
public:
    void reset() {
        curGain_ = 0.0f;
        curPan_ = 0.0f;
        curMuffle_ = 0.0f;
        lp1L_ = lp1R_ = lp2L_ = lp2R_ = 0.0f;
    }

    void processBuffer(int16_t* interleavedStereo,
                       size_t frameCount,
                       float targetGain,
                       float targetPan,
                       float targetMuffle,
                       float sampleRate = 44100.0f) {
        if (!interleavedStereo || frameCount == 0) return;

        targetGain = std::clamp(targetGain, 0.0f, 1.5f);
        targetPan = std::clamp(targetPan, -1.0f, 1.0f);
        targetMuffle = std::clamp(targetMuffle, 0.0f, 1.0f);

        constexpr float kSlew = 0.0008f;
        constexpr float kPi = 3.14159265f;
        constexpr float kSqrt2 = 1.41421356f;
        if (sampleRate < 8000.0f) sampleRate = 44100.0f;

        for (size_t i = 0; i < frameCount; ++i) {
            curGain_ += (targetGain - curGain_) * kSlew;
            curPan_ += (targetPan - curPan_) * kSlew;
            curMuffle_ += (targetMuffle - curMuffle_) * kSlew;

            float sL = static_cast<float>(interleavedStereo[i * 2 + 0]);
            float sR = static_cast<float>(interleavedStereo[i * 2 + 1]);

            if (curMuffle_ > 0.005f) {
                float cutoffHz = 16000.0f * std::pow(0.045f, curMuffle_);
                float alpha = 1.0f - std::exp(-2.0f * kPi * cutoffHz / sampleRate);
                alpha = std::clamp(alpha, 0.01f, 0.99f);

                lp1L_ += alpha * (sL - lp1L_);
                lp1R_ += alpha * (sR - lp1R_);
                lp2L_ += alpha * (lp1L_ - lp2L_);
                lp2R_ += alpha * (lp1R_ - lp2R_);

                // Blend stereo toward a point-source car image outside vehicle.
                float mid = 0.5f * (lp2L_ + lp2R_);
                float monoBlend = curMuffle_ * 0.85f;
                sL = lp2L_ + (mid - lp2L_) * monoBlend;
                sR = lp2R_ + (mid - lp2R_) * monoBlend;
            } else {
                lp1L_ = lp2L_ = sL;
                lp1R_ = lp2R_ = sR;
            }

            float theta = (curPan_ + 1.0f) * 0.25f * kPi;
            float gainL = curGain_ * std::cos(theta) * kSqrt2;
            float gainR = curGain_ * std::sin(theta) * kSqrt2;

            float outL = std::clamp(sL * gainL, -32768.0f, 32767.0f);
            float outR = std::clamp(sR * gainR, -32768.0f, 32767.0f);

            interleavedStereo[i * 2 + 0] = static_cast<int16_t>(outL);
            interleavedStereo[i * 2 + 1] = static_cast<int16_t>(outR);
        }
    }

private:
    float curGain_ = 0.0f;
    float curPan_ = 0.0f;
    float curMuffle_ = 0.0f;
    float lp1L_ = 0.0f;
    float lp1R_ = 0.0f;
    float lp2L_ = 0.0f;
    float lp2R_ = 0.0f;
};

#ifndef VICERADIO_NO_MF

class SpatialMp3Player {
public:
    SpatialMp3Player() = default;
    ~SpatialMp3Player() { shutdown(); }

    void start() {
        if (running_.load()) return;
        running_.store(true);
        worker_ = std::thread(&SpatialMp3Player::workerLoop, this);
    }

    void shutdown() {
        if (!running_.exchange(false)) return;
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            pending_.push({CmdType::SHUTDOWN, L""});
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    void playFile(const std::wstring& path) {
        if (!running_.load()) start();
        trackEnded_.store(false);
        paused_.store(false);
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            pending_.push({CmdType::PLAY_FILE, path});
        }
        cv_.notify_one();
    }

    void stop() {
        paused_.store(false);
        trackEnded_.store(false);
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            pending_.push({CmdType::STOP, L""});
        }
        cv_.notify_one();
    }

    void setPaused(bool p) {
        if (paused_.exchange(p) == p) return;
        {
            std::lock_guard<std::mutex> lk(cmdMtx_);
            pending_.push({p ? CmdType::PAUSE : CmdType::RESUME, L""});
        }
        cv_.notify_one();
    }

    bool isPaused() const { return paused_.load(); }
    bool isPlaying() const { return active_.load() && !paused_.load(); }

    bool consumeTrackEnded() { return trackEnded_.exchange(false); }

    void setSpatial(float gain, float pan, float muffle) {
        gain_.store(std::clamp(gain, 0.0f, 1.5f), std::memory_order_relaxed);
        pan_.store(std::clamp(pan, -1.0f, 1.0f), std::memory_order_relaxed);
        muffle_.store(std::clamp(muffle, 0.0f, 1.0f), std::memory_order_relaxed);
    }

private:
    enum class CmdType { PLAY_FILE, STOP, PAUSE, RESUME, SHUTDOWN };
    struct Cmd {
        CmdType type;
        std::wstring path;
    };

    static constexpr size_t kNumBuffers = 4;
    static constexpr size_t kChunkFrames = 2048;

    std::atomic<bool> running_{false};
    std::atomic<bool> active_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> trackEnded_{false};

    std::atomic<float> gain_{0.8f};
    std::atomic<float> pan_{0.0f};
    std::atomic<float> muffle_{0.0f};

    std::mutex cmdMtx_;
    std::condition_variable cv_;
    std::queue<Cmd> pending_;
    std::thread worker_;

    IMFSourceReader* reader_ = nullptr;
    HWAVEOUT hwo_ = nullptr;
    HANDLE waveEvent_ = nullptr;
    WAVEHDR headers_[kNumBuffers]{};
    std::vector<int16_t> waveBufs_[kNumBuffers];
    bool wavePrepared_[kNumBuffers]{};
    uint32_t sampleRate_ = 44100;
    std::vector<int16_t> pcmStash_;
    bool eofReached_ = false;
    SpatialDspState dsp_;

    void closeMedia() {
        if (hwo_) {
            waveOutReset(hwo_);
            for (size_t i = 0; i < kNumBuffers; ++i) {
                if (wavePrepared_[i]) {
                    waveOutUnprepareHeader(hwo_, &headers_[i], sizeof(WAVEHDR));
                    wavePrepared_[i] = false;
                }
            }
            waveOutClose(hwo_);
            hwo_ = nullptr;
        }
        if (reader_) {
            reader_->Release();
            reader_ = nullptr;
        }
        pcmStash_.clear();
        eofReached_ = false;
        active_.store(false);
    }

    bool openMedia(const std::wstring& path) {
        closeMedia();
        if (path.empty()) return false;

        if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader_)) || !reader_) {
            return false;
        }

        IMFMediaType* partial = nullptr;
        if (FAILED(MFCreateMediaType(&partial)) || !partial) {
            closeMedia();
            return false;
        }
        partial->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        partial->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        partial->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        partial->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100);
        partial->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        partial->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        partial->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 44100 * 4);

        HRESULT hr = reader_->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, partial);
        partial->Release();

        if (FAILED(hr)) {
            // Fallback: let MF choose native rate, force 16-bit PCM.
            IMFMediaType* fallback = nullptr;
            if (SUCCEEDED(MFCreateMediaType(&fallback)) && fallback) {
                fallback->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                fallback->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                fallback->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                hr = reader_->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, fallback);
                fallback->Release();
            }
            if (FAILED(hr)) {
                closeMedia();
                return false;
            }
        }

        UINT32 ch = 2;
        UINT32 sr = 44100;
        IMFMediaType* actual = nullptr;
        if (SUCCEEDED(reader_->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &actual)) && actual) {
            actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
            actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr);
            actual->Release();
        }
        if (sr < 8000 || sr > 192000) sr = 44100;
        sampleRate_ = sr;
        channels_ = (ch == 1) ? 1u : 2u;

        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = sampleRate_;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 4;
        wfx.nAvgBytesPerSec = sampleRate_ * 4;

        if (!waveEvent_) {
            waveEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        }
        MMRESULT mm = waveOutOpen(&hwo_, WAVE_MAPPER, &wfx,
                                  reinterpret_cast<DWORD_PTR>(waveEvent_), 0, CALLBACK_EVENT);
        if (mm != MMSYSERR_NOERROR || !hwo_) {
            closeMedia();
            return false;
        }

        dsp_.reset();
        for (size_t i = 0; i < kNumBuffers; ++i) {
            waveBufs_[i].assign(kChunkFrames * 2, 0);
            std::memset(&headers_[i], 0, sizeof(WAVEHDR));
            headers_[i].lpData = reinterpret_cast<LPSTR>(waveBufs_[i].data());
            headers_[i].dwBufferLength = static_cast<DWORD>(waveBufs_[i].size() * sizeof(int16_t));
            headers_[i].dwFlags = WHDR_DONE;
        }

        active_.store(true);
        return true;
    }

    uint32_t channels_ = 2;

    bool decodeMore() {
        if (!reader_ || eofReached_) return false;
        while (pcmStash_.size() < kChunkFrames * 2 * 2) {
            DWORD flags = 0;
            IMFSample* sample = nullptr;
            HRESULT hr = reader_->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                                             0, nullptr, &flags, nullptr, &sample);
            if (FAILED(hr)) {
                eofReached_ = true;
                if (sample) sample->Release();
                return false;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                eofReached_ = true;
                if (sample) sample->Release();
                break;
            }
            if (!sample) continue;

            IMFMediaBuffer* buf = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                BYTE* ptr = nullptr;
                DWORD len = 0;
                if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len)) && ptr && len >= 2) {
                    const int16_t* samples = reinterpret_cast<const int16_t*>(ptr);
                    size_t totalSamples = len / sizeof(int16_t);
                    if (channels_ == 1) {
                        pcmStash_.reserve(pcmStash_.size() + totalSamples * 2);
                        for (size_t i = 0; i < totalSamples; ++i) {
                            pcmStash_.push_back(samples[i]);
                            pcmStash_.push_back(samples[i]);
                        }
                    } else {
                        size_t even = (totalSamples / 2) * 2;
                        pcmStash_.insert(pcmStash_.end(), samples, samples + even);
                    }
                    buf->Unlock();
                }
                buf->Release();
            }
            sample->Release();
        }
        return !pcmStash_.empty();
    }

    bool pumpAudio() {
        if (!hwo_ || !active_.load() || paused_.load()) return false;

        bool queuedAny = false;
        size_t inFlight = 0;

        for (size_t i = 0; i < kNumBuffers; ++i) {
            bool isDone = (!wavePrepared_[i]) || ((headers_[i].dwFlags & WHDR_DONE) != 0);
            if (!isDone) {
                ++inFlight;
                continue;
            }

            if (wavePrepared_[i]) {
                waveOutUnprepareHeader(hwo_, &headers_[i], sizeof(WAVEHDR));
                wavePrepared_[i] = false;
            }

            if (pcmStash_.size() < kChunkFrames * 2 && !eofReached_) {
                decodeMore();
            }

            if (pcmStash_.empty()) {
                continue;
            }

            size_t samplesAvail = pcmStash_.size();
            size_t framesToCopy = std::min(kChunkFrames, samplesAvail / 2);
            if (framesToCopy == 0) continue;

            std::memcpy(waveBufs_[i].data(), pcmStash_.data(), framesToCopy * 2 * sizeof(int16_t));
            pcmStash_.erase(pcmStash_.begin(), pcmStash_.begin() + static_cast<ptrdiff_t>(framesToCopy * 2));

            dsp_.processBuffer(waveBufs_[i].data(), framesToCopy,
                               gain_.load(std::memory_order_relaxed),
                               pan_.load(std::memory_order_relaxed),
                               muffle_.load(std::memory_order_relaxed),
                               static_cast<float>(sampleRate_));

            std::memset(&headers_[i], 0, sizeof(WAVEHDR));
            headers_[i].lpData = reinterpret_cast<LPSTR>(waveBufs_[i].data());
            headers_[i].dwBufferLength = static_cast<DWORD>(framesToCopy * 2 * sizeof(int16_t));

            if (waveOutPrepareHeader(hwo_, &headers_[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                wavePrepared_[i] = true;
                if (waveOutWrite(hwo_, &headers_[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                    ++inFlight;
                    queuedAny = true;
                }
            }
        }

        if (eofReached_ && pcmStash_.empty() && inFlight == 0) {
            closeMedia();
            trackEnded_.store(true);
        }
        return queuedAny;
    }

    void workerLoop() {
        HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT mfHr = MFStartup(MF_VERSION, MFSTARTUP_LITE);

        while (running_.load()) {
            bool shutdownRequested = false;
            std::queue<Cmd> batch;
            {
                std::unique_lock<std::mutex> lk(cmdMtx_);
                if (pending_.empty() && (!active_.load() || paused_.load())) {
                    cv_.wait_for(lk, std::chrono::milliseconds(25));
                }
                batch.swap(pending_);
            }

            while (!batch.empty()) {
                Cmd c = std::move(batch.front());
                batch.pop();
                switch (c.type) {
                    case CmdType::SHUTDOWN:
                        shutdownRequested = true;
                        break;
                    case CmdType::PLAY_FILE:
                        openMedia(c.path);
                        break;
                    case CmdType::STOP:
                        closeMedia();
                        break;
                    case CmdType::PAUSE:
                        if (hwo_) waveOutPause(hwo_);
                        break;
                    case CmdType::RESUME:
                        if (hwo_) waveOutRestart(hwo_);
                        break;
                }
            }

            if (shutdownRequested) break;

            if (active_.load() && !paused_.load()) {
                pumpAudio();
                if (waveEvent_) {
                    WaitForSingleObject(waveEvent_, 15);
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
        }

        closeMedia();
        if (waveEvent_) {
            CloseHandle(waveEvent_);
            waveEvent_ = nullptr;
        }
        if (SUCCEEDED(mfHr)) MFShutdown();
        if (SUCCEEDED(comHr)) CoUninitialize();
    }
};

#endif  // VICERADIO_NO_MF

}  // namespace vice_radio
