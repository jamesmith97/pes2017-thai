// The audio sink on iOS: a RemoteIO audio unit in place of Android's AAudio
// stream (runtime/android/audio.cpp has the same shape and the reasons).
//
// The mixer (apu/audio.cpp) hands over 256 samples of 5.1 float at 48 kHz on
// its own cadence; the unit's render callback takes stereo from a lock-free
// ring and plays silence when it is empty. The unit is given 48 kHz float on
// its input side and converts to whatever the hardware runs at itself.
#if defined(PES17_ANDROID) && defined(PES17_IOS)
#include "../android/android.h"
#include "../log.h"

#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace
{
    constexpr uint32_t kGuestRate = 48000;
    constexpr uint32_t kGuestChannels = 6;
    constexpr uint32_t kFrameSamples = 256;
    constexpr uint32_t kRingFrames = 32;
    constexpr uint32_t kOutChannels = 2;

    struct Ring
    {
        std::vector<float> samples;
        std::atomic<uint32_t> write{ 0 };
        std::atomic<uint32_t> read{ 0 };
        uint32_t capacity = 0;

        void Reset(uint32_t frames)
        {
            capacity = frames * kFrameSamples;
            samples.assign(size_t(capacity) * kOutChannels, 0.0f);
            write.store(0, std::memory_order_relaxed);
            read.store(0, std::memory_order_relaxed);
        }
        uint32_t Held() const
        {
            return write.load(std::memory_order_acquire) - read.load(std::memory_order_acquire);
        }
        uint32_t Free() const { return capacity - std::min(Held(), capacity); }
        void Push(const float* stereo, uint32_t count)
        {
            if (!capacity) return;
            const uint32_t w = write.load(std::memory_order_relaxed);
            for (uint32_t i = 0; i < count; i++)
            {
                const uint32_t at = ((w + i) % capacity) * kOutChannels;
                samples[at] = stereo[i * 2];
                samples[at + 1] = stereo[i * 2 + 1];
            }
            write.store(w + count, std::memory_order_release);
        }
        uint32_t Pop(float* out, uint32_t count)
        {
            if (!capacity) return 0;
            const uint32_t take = std::min(std::min(Held(), capacity), count);
            const uint32_t r = read.load(std::memory_order_relaxed);
            for (uint32_t i = 0; i < take; i++)
            {
                const uint32_t at = ((r + i) % capacity) * kOutChannels;
                out[i * 2] = samples[at];
                out[i * 2 + 1] = samples[at + 1];
            }
            read.store(r + take, std::memory_order_release);
            return take;
        }
    };

    std::mutex g_unitLock;
    AudioComponentInstance g_unit = nullptr;
    Ring g_ring;
    std::atomic<bool> g_open{ false };
    std::atomic<bool> g_muted{ false };
    std::atomic<uint64_t> g_underruns{ 0 };
    std::atomic<uint64_t> g_writes{ 0 };
    std::atomic<uint64_t> g_droppedWrites{ 0 };
    std::atomic<float> g_outputPeak{ 0.0f };
    // Separate render-side counters: Write() only proves samples were queued,
    // while these prove what RemoteIO actually copied to its output buffer.
    std::atomic<float> g_renderPeakForLog{ 0.0f };
    std::atomic<uint64_t> g_renderedFramesForLog{ 0 };
    std::atomic<uint64_t> g_mutedFramesForLog{ 0 };
    std::atomic<uint64_t> g_renderCallbacksForLog{ 0 };

    OSStatus Render(void*, AudioUnitRenderActionFlags* flags, const AudioTimeStamp*, UInt32,
                    UInt32 frames, AudioBufferList* buffers)
    {
        if (!buffers || buffers->mNumberBuffers < 1) return noErr;
        AudioBuffer& output = buffers->mBuffers[0];
        float* out = static_cast<float*>(output.mData);
        if (!out)
        {
            if (flags) *flags |= kAudioUnitRenderAction_OutputIsSilence;
            return noErr;
        }
        const uint32_t wanted = std::min<uint32_t>(frames, output.mDataByteSize /
                                                               (kOutChannels * sizeof(float)));
        if (!wanted)
        {
            if (flags) *flags |= kAudioUnitRenderAction_OutputIsSilence;
            return noErr;
        }
        g_renderCallbacksForLog.fetch_add(1, std::memory_order_relaxed);
        if (g_muted.load(std::memory_order_relaxed))
        {
            g_mutedFramesForLog.fetch_add(wanted, std::memory_order_relaxed);
            std::memset(out, 0, size_t(wanted) * kOutChannels * sizeof(float));
            float discard[64 * kOutChannels];
            uint32_t remaining = wanted;
            while (remaining > 0)
            {
                const uint32_t chunk = std::min(remaining, 64u);
                if (g_ring.Pop(discard, chunk) == 0) break;
                remaining -= chunk;
            }
            if (flags) *flags |= kAudioUnitRenderAction_OutputIsSilence;
            return noErr;
        }
        const uint32_t got = g_ring.Pop(out, wanted);
        if (got)
        {
            // Measure samples actually copied into RemoteIO's render buffer,
            // not merely samples queued by the mixer. This makes the HUD
            // distinguish a live output callback from a stalled/empty sink.
            float renderPeak = 0.0f;
            for (uint32_t i = 0; i < got * kOutChannels; ++i)
                renderPeak = std::max(renderPeak, std::abs(out[i]));
            float previousPeak = g_outputPeak.load(std::memory_order_relaxed);
            while (previousPeak < renderPeak &&
                   !g_outputPeak.compare_exchange_weak(previousPeak, renderPeak,
                                                       std::memory_order_release,
                                                       std::memory_order_relaxed)) {}
            float loggedPeak = g_renderPeakForLog.load(std::memory_order_relaxed);
            while (loggedPeak < renderPeak &&
                   !g_renderPeakForLog.compare_exchange_weak(loggedPeak, renderPeak,
                                                              std::memory_order_release,
                                                              std::memory_order_relaxed)) {}
            g_renderedFramesForLog.fetch_add(got, std::memory_order_relaxed);
        }
        if (got < wanted)
        {
            std::memset(out + size_t(got) * kOutChannels, 0, size_t(wanted - got) * kOutChannels * sizeof(float));
            g_underruns.fetch_add(1, std::memory_order_relaxed);
            if (!got && flags) *flags |= kAudioUnitRenderAction_OutputIsSilence;
        }
        return noErr;
    }

    bool OpenLocked()
    {
        @autoreleasepool
        {
            AVAudioSession* session = [AVAudioSession sharedInstance];
            NSError* error = nil;
            // Playback: the game is heard with the ring/silent switch on, as a
            // game expected to be played with sound.
            if (![session setCategory:AVAudioSessionCategoryPlayback error:&error]) {
                LOGW("audio: playback category failed (%s)",
                     error ? error.localizedDescription.UTF8String : "?");
                error = nil;
            }
            [session setPreferredSampleRate:kGuestRate error:&error];
            if (error) {
                LOGW("audio: preferred sample rate failed (%s)", error.localizedDescription.UTF8String);
                error = nil;
            }
            [session setPreferredIOBufferDuration:0.010 error:&error];
            if (error) {
                LOGW("audio: preferred I/O buffer duration failed (%s)", error.localizedDescription.UTF8String);
                error = nil;
            }
            if (![session setActive:YES error:&error]) {
                LOGW("audio: the audio session would not activate (%s)",
                     error ? error.localizedDescription.UTF8String : "?");
            } else {
                AVAudioSessionRouteDescription* route = session.currentRoute;
                LOGI("audio: session active; category %s, rate %.0f Hz, outputs %lu",
                     session.category.UTF8String, session.sampleRate,
                     (unsigned long)route.outputs.count);
                for (AVAudioSessionPortDescription* output in route.outputs)
                    LOGI("audio: output route %s (%s)", output.portName.UTF8String,
                         output.portType.UTF8String);
            }
        }

        AudioComponentDescription description{};
        description.componentType = kAudioUnitType_Output;
        description.componentSubType = kAudioUnitSubType_RemoteIO;
        description.componentManufacturer = kAudioUnitManufacturer_Apple;
        AudioComponent component = AudioComponentFindNext(nullptr, &description);
        if (!component || AudioComponentInstanceNew(component, &g_unit) != noErr)
        {
            LOGW("audio: no RemoteIO unit");
            g_unit = nullptr;
            return false;
        }

        AudioStreamBasicDescription format{};
        format.mSampleRate = kGuestRate;
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        format.mChannelsPerFrame = kOutChannels;
        format.mBitsPerChannel = 32;
        format.mFramesPerPacket = 1;
        format.mBytesPerFrame = kOutChannels * sizeof(float);
        format.mBytesPerPacket = format.mBytesPerFrame;
        OSStatus status = AudioUnitSetProperty(g_unit, kAudioUnitProperty_StreamFormat,
                                               kAudioUnitScope_Input, 0, &format, sizeof format);
        AURenderCallbackStruct callback{ &Render, nullptr };
        if (status == noErr)
            status = AudioUnitSetProperty(g_unit, kAudioUnitProperty_SetRenderCallback,
                                          kAudioUnitScope_Input, 0, &callback, sizeof callback);
        if (status == noErr) status = AudioUnitInitialize(g_unit);
        if (status == noErr) status = AudioOutputUnitStart(g_unit);
        if (status != noErr)
        {
            LOGW("audio: the RemoteIO unit would not start (%d)", int(status));
            AudioComponentInstanceDispose(g_unit);
            g_unit = nullptr;
            return false;
        }
        LOGI("audio: RemoteIO open; 48 kHz stereo float, downmixed from 5.1");
        return true;
    }

    void CloseLocked()
    {
        if (!g_unit) return;
        AudioOutputUnitStop(g_unit);
        AudioUnitUninitialize(g_unit);
        AudioComponentInstanceDispose(g_unit);
        g_unit = nullptr;
    }
}

bool android::audio::Open()
{
    std::lock_guard lock(g_unitLock);
    if (g_unit) return true;
    g_ring.Reset(kRingFrames);
    const bool ok = OpenLocked();
    g_open.store(ok, std::memory_order_release);
    return ok;
}

void android::audio::Close()
{
    std::lock_guard lock(g_unitLock);
    g_open.store(false, std::memory_order_release);
    CloseLocked();
    LOGI("audio: stopped; writes %llu, dropped writes %llu, underruns %llu",
         (unsigned long long)g_writes.load(),
         (unsigned long long)g_droppedWrites.load(),
         (unsigned long long)g_underruns.load());
}

bool android::audio::IsOpen() { return g_open.load(std::memory_order_acquire); }
float android::audio::OutputPeak() { return g_outputPeak.exchange(0.0f, std::memory_order_acq_rel); }
void android::audio::SetMuted(bool muted) { g_muted.store(muted, std::memory_order_relaxed); }

uint32_t android::audio::QueuedFrames()
{
    if (!IsOpen()) return 0;
    return g_ring.Held() / kFrameSamples;
}

void android::audio::Write(const float* samples, uint32_t frames)
{
    if (!samples || !frames || !IsOpen()) return;
    if (g_ring.Free() < frames) { g_droppedWrites.fetch_add(1, std::memory_order_relaxed); return; }
    const uint64_t writeNumber = g_writes.fetch_add(1, std::memory_order_relaxed) + 1;
    constexpr float kCentre = 0.7071f, kSurround = 0.7071f, kLfe = 0.5f;
    static thread_local std::vector<float> stereo;
    stereo.resize(size_t(frames) * kOutChannels);
    float inputPeak = 0.0f, outputPeak = 0.0f;
    float channelPeak[kGuestChannels]{};
    uint32_t channelNonZero[kGuestChannels]{};
    uint32_t nonZeroInput = 0, nonZeroOutput = 0;
    for (uint32_t i = 0; i < frames; i++)
    {
        const float* source = samples + size_t(i) * kGuestChannels;
        float in[kGuestChannels];
        for (uint32_t c = 0; c < kGuestChannels; c++)
        {
            // Never let a corrupt XMA/PCM sample propagate NaN or infinity
            // into the RemoteIO ring and poison an entire output callback.
            in[c] = std::isfinite(source[c]) ? source[c] : 0.0f;
            const float v = std::abs(in[c]);
            inputPeak = std::max(inputPeak, v);
            channelPeak[c] = std::max(channelPeak[c], v);
            if (v > 1.0e-6f) { nonZeroInput++; channelNonZero[c]++; }
        }
        const float left = in[0] + kCentre * in[2] + kLfe * in[3] + kSurround * in[4];
        const float right = in[1] + kCentre * in[2] + kLfe * in[3] + kSurround * in[5];
        stereo[i * 2] = std::clamp(left, -1.0f, 1.0f);
        stereo[i * 2 + 1] = std::clamp(right, -1.0f, 1.0f);
        outputPeak = std::max(outputPeak, std::max(std::abs(stereo[i * 2]), std::abs(stereo[i * 2 + 1])));
        if (std::abs(stereo[i * 2]) > 1.0e-6f || std::abs(stereo[i * 2 + 1]) > 1.0e-6f) nonZeroOutput++;
    }
    // The HUD peak is accumulated in Render(), from samples actually copied
    // into RemoteIO's output buffer rather than samples merely queued here.
    // The first few mixer frames may be silent while the title starts its
    // music voices. Keep the startup samples, then report live signal levels
    // every two seconds so a later BGM stream is visible in the device log.
    static thread_local auto lastDiagnostic = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (writeNumber <= 16 || now - lastDiagnostic >= std::chrono::seconds(2)) {
        lastDiagnostic = now;
        LOGI("audio: iOS sink #%llu 5.1 peak %.6f nz %u/%u [FL %.4f/%u FR %.4f/%u FC %.4f/%u LFE %.4f/%u BL %.4f/%u BR %.4f/%u]; stereo %.6f nz %u/%u; render %.6f/%llu frames muted %llu callbacks %llu; queued %u, underruns %llu, dropped %llu",
             (unsigned long long)writeNumber, inputPeak, nonZeroInput, frames * kGuestChannels,
             channelPeak[0], channelNonZero[0], channelPeak[1], channelNonZero[1],
             channelPeak[2], channelNonZero[2], channelPeak[3], channelNonZero[3],
             channelPeak[4], channelNonZero[4], channelPeak[5], channelNonZero[5],
             outputPeak, nonZeroOutput, frames,
             g_renderPeakForLog.exchange(0.0f, std::memory_order_acq_rel),
             (unsigned long long)g_renderedFramesForLog.exchange(0, std::memory_order_acq_rel),
             (unsigned long long)g_mutedFramesForLog.exchange(0, std::memory_order_acq_rel),
             (unsigned long long)g_renderCallbacksForLog.exchange(0, std::memory_order_acq_rel),
             g_ring.Held() / kFrameSamples,
             (unsigned long long)g_underruns.load(std::memory_order_relaxed),
             (unsigned long long)g_droppedWrites.load(std::memory_order_relaxed));
    }
    g_ring.Push(stereo.data(), frames);
}
#endif  // PES17_ANDROID && PES17_IOS
