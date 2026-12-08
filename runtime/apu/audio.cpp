// The audio render driver: the 5.333 ms mixer cadence and the host output.
//
// Pacing is by the wall clock, with the device as the arbiter: when SDL's queue
// runs low the callback is pumped early (the device clock is a touch faster
// than ours, or a burst of output is due), and when it grows past a limit the
// frames are dropped (the device has stalled, or there is none); the callback
// still runs at the nominal rate either way, because the title's sound state
// machines advance inside it and a silent run must still finish its sounds.
#include <ppc_recomp_shared.h>
#include "audio.h"
#include "../diagnostics.h"
#include "../env.h"
#include "../guest.h"
#include "../log.h"
#include "../crash.h"
#include "../platform.h"
#include "../kernel/kernel.h"
#include "../kernel/objects.h"

#ifdef PES17_USE_SDL
#include <SDL3/SDL.h>
#endif

#ifdef PES17_ANDROID
#include "../android/android.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

namespace
{
    using Clock = std::chrono::steady_clock;

    constexpr uint32_t kFrequency = 48000;
    constexpr uint32_t kChannels = 6;
    constexpr uint32_t kSamplesPerChannel = 256;
    constexpr uint32_t kFrameFloats = kChannels * kSamplesPerChannel;
    constexpr uint32_t kFrameBytes = kFrameFloats * sizeof(float);
    constexpr auto     kFrameInterval = std::chrono::microseconds(5333);

    // Queue bounds on the host side, in frames of 5.333 ms.
    constexpr uint32_t kLowWaterFrames  = 3;    // unused
    constexpr uint32_t kHighWaterFrames = 48;   // drop above this (256 ms)

    constexpr uint32_t kMaxClients = 8;
    constexpr uint32_t kHandleTag = 0x41550000u;
    // Twice what a guest thread gets: the mixer's frames are deep, and an
    // overflow here lands in whichever allocation sits below the stack.
    constexpr uint32_t kStackSize = 1024u * 1024u;

    struct Client
    {
        bool inUse = false;
        uint32_t callback = 0;
        uint32_t context = 0;
        Clock::time_point next{};
    };

    std::mutex g_lock;
    std::condition_variable g_wake;
    Client g_clients[kMaxClients];
    bool g_workerStarted = false;

    diag::Stat g_callbacks, g_frames, g_dropped, g_earlyPumps;   // the audio thread's
    std::atomic<bool> g_outputOpen{ false };
    std::atomic<float> g_mixerPeak{ 0.0f };

#ifdef PES17_USE_SDL
    SDL_AudioStream* g_stream = nullptr;
    std::mutex g_streamLock;
#endif

    // PES17_NO_AUDIO=1: no playback device; the mixer and the decoder still run.
    bool OutputDisabled()
    {
        static const bool off = env::Flag("PES17_NO_AUDIO");
        return off;
    }

    void OpenOutput()
    {
#ifdef PES17_ANDROID
        if (OutputDisabled()) { LOGI("audio: output disabled (PES17_NO_AUDIO)"); return; }
        // AAudio, in its low-latency mode where the device has one. The sink
        // does the 5.1-to-stereo fold and any rate conversion the device
        // needs (runtime/android/audio.cpp).
        if (!android::audio::Open())
        {
            LOGW("audio: no AAudio stream; frames are discarded");
            return;
        }
        g_outputOpen = true;
        LOGI("audio: AAudio open; feeding 5.1 float at 48 kHz");
#elif defined(PES17_USE_SDL)
        if (OutputDisabled()) { LOGI("audio: output disabled (PES17_NO_AUDIO)"); return; }
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        {
            LOGW("audio: SDL audio would not start (%s)", SDL_GetError());
            return;
        }
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_F32;
        spec.channels = int(kChannels);
        spec.freq = int(kFrequency);
        std::lock_guard<std::mutex> guard(g_streamLock);
        g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!g_stream)
        {
            LOGW("audio: no playback device (%s); the driver is %s", SDL_GetError(), SDL_GetCurrentAudioDriver());
            return;
        }
        SDL_AudioSpec deviceSpec{};
        int deviceFrames = 0;
        SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(g_stream), &deviceSpec, &deviceFrames);
        SDL_ResumeAudioStreamDevice(g_stream);
        g_outputOpen = true;
        LOGI("audio: %s, device %d Hz %d ch, %d-sample buffers; feeding 5.1 float at 48 kHz",
             SDL_GetCurrentAudioDriver(), deviceSpec.freq, deviceSpec.channels, deviceFrames);
#else
        LOGI("audio: built without SDL; frames are discarded");
#endif
    }

    // Frames of 5.333 ms the host still holds, or 0 without a device.
    uint32_t QueuedFrames()
    {
#ifdef PES17_ANDROID
        return android::audio::QueuedFrames();
#elif defined(PES17_USE_SDL)
        std::lock_guard<std::mutex> guard(g_streamLock);
        if (!g_stream) return 0;
        int bytes = SDL_GetAudioStreamQueued(g_stream);
        return bytes > 0 ? uint32_t(bytes) / kFrameBytes : 0;
#else
        return 0;
#endif
    }

    // The worker owns a guest stack and thread block: the callback is guest
    // code and reads its thread id out of r13 like any other.
    struct GuestCaller
    {
        uint32_t stackBase = 0, stackTop = 0, pcr = 0, threadId = 0;

        bool Prepare()
        {
            stackBase = kernel::AllocateGuest(kStackSize, 0x1000);
            threadId = kernel::NewThreadId();
            pcr = kernel::CreateThreadBlock(threadId);
            if (!stackBase || !pcr) return false;
            stackTop = (stackBase + kStackSize - 0x100) & ~0xFu;
            return true;
        }

        void Call(uint32_t address, uint32_t a0)
        {
            PPCFunc* fn = kernel::GuestFunction(address);
            if (!fn)
            {
                static bool warned = false;
                if (!warned) { warned = true; LOGW("audio: no recompiled function at callback %08X", address); }
                return;
            }
            PPCContext ctx{};
            ctx.r1.u32 = stackTop;
            ctx.r13.u32 = pcr;
            ctx.r3.u32 = a0;
            ctx.fpscr.loadFromHost();

            // One-shot forensic snapshot: the title callback is recompiled guest
            // code, so record both the render-driver argument and the object it
            // points at before/after the first invocation. This distinguishes a
            // bad context wrapper or an unstarted mixer from an empty voice graph.
            static std::atomic<bool> firstSnapshot{ false };
            const bool snapshot = !firstSnapshot.exchange(true, std::memory_order_relaxed);
            uint32_t wrapperWords[4]{}, objectWords[8]{};
            if (snapshot)
            {
                if (auto* p = GuestPtr<be32>(a0))
                    for (uint32_t i = 0; i < 4; ++i) wrapperWords[i] = p[i];
                const uint32_t object = wrapperWords[0];
                if (object)
                    if (auto* p = GuestPtr<be32>(object))
                        for (uint32_t i = 0; i < 8; ++i) objectWords[i] = p[i];
                LOGI("audio: callback forensic pre fn %08X arg %08X wrapper [%08X %08X %08X %08X] object %08X words [%08X %08X %08X %08X %08X %08X %08X %08X]",
                     address, a0, wrapperWords[0], wrapperWords[1], wrapperWords[2], wrapperWords[3],
                     object, objectWords[0], objectWords[1], objectWords[2], objectWords[3],
                     objectWords[4], objectWords[5], objectWords[6], objectWords[7]);
            }
            fn(ctx, guest::Base());
            if (snapshot)
                LOGI("audio: callback forensic post fn %08X arg %08X r3 %08X r4 %08X r5 %08X r6 %08X",
                     address, a0, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
        }
    };

    void WorkerMain()
    {
        crash::RegisterThread("audio worker");
        GuestCaller caller;
        if (!caller.Prepare()) { LOGE("audio: could not set up the worker's guest state"); return; }
        kernel::BindHostGuestThread(caller.threadId, caller.pcr, caller.stackBase, kStackSize);
        OpenOutput();

        Clock::time_point lastPump = Clock::now();
        for (;;)
        {
            uint32_t callback = 0, context = 0;
            {
                std::unique_lock<std::mutex> guard(g_lock);
                Client* pick = nullptr;
                for (auto& c : g_clients)
                    if (c.inUse && (!pick || c.next < pick->next)) pick = &c;
                if (!pick)
                {
                    g_wake.wait(guard);
                    continue;
                }
                const auto now = Clock::now();
                if (pick->next > now)
                {
                    g_wake.wait_until(guard, pick->next);
                    continue;
                }
                // Resynchronise if falling behind (e.g. process paused or long frame)
                // to prevent rapid burst catch-up callbacks
                if (pick->next + kFrameInterval < now)
                    pick->next = now + kFrameInterval;
                else
                    pick->next += kFrameInterval;
                callback = pick->callback;
                context = pick->context;
            }
            g_callbacks++;
            // The callback takes the context it registered: the title's own object.
            caller.Call(callback, context);
        }
    }

    void EnsureWorker()
    {
        if (g_workerStarted) return;
        g_workerStarted = true;
        // The mixer callback is guest code and runs on this thread, so the
        // thread needs a host stack the guest's frames fit in (platform.h).
        if (!platform::StartThread([](void*) { WorkerMain(); }, nullptr,
                                   8u * 1024u * 1024u, "audio mixer"))
        {
            LOGE("audio: the mixer thread could not be started");
            g_workerStarted = false;
        }
    }
}

uint32_t apu::audio::RegisterClient(uint32_t callback, uint32_t callbackContext)
{
    std::lock_guard<std::mutex> guard(g_lock);
    for (uint32_t i = 0; i < kMaxClients; i++)
    {
        Client& c = g_clients[i];
        if (c.inUse) continue;
        c.callback = callback;
        // The kernel hands the callback a pointer to its argument, not the
        // argument: it keeps the registered value in a word of its own and the
        // callback loads it from there (as Xenia's AudioSystem does). PES 2017's
        // mixer callback starts with exactly that load; passed the object
        // itself, it read the object's vtable as the object.
        const uint32_t wrapped = kernel::AllocateGuest(4, 4);
        if (wrapped) *GuestPtr<be32>(wrapped) = callbackContext;
        c.context = wrapped ? wrapped : callbackContext;
        // The first callback only once the registering call has returned and
        // the title has finished setting its object up.
        c.next = Clock::now() + std::chrono::milliseconds(100);
        c.inUse = true;
        EnsureWorker();
        g_wake.notify_all();
        LOGK("audio: client %u registered, callback %08X context %08X", i, callback, callbackContext);
        return kHandleTag | i;
    }
    LOGW("audio: no free client slot");
    return 0;
}

void apu::audio::UnregisterClient(uint32_t handle)
{
    const uint32_t i = handle & 0xFFFF;
    if ((handle & 0xFFFF0000u) != kHandleTag || i >= kMaxClients) return;
    std::lock_guard<std::mutex> guard(g_lock);
    Client& c = g_clients[i];
    if (!c.inUse) return;
    c = Client{};
    LOGK("audio: client %u unregistered", i);
}

void apu::audio::SubmitFrame(uint32_t handle, uint32_t samplesGuestAddress)
{
    const uint32_t i = handle & 0xFFFF;
    if ((handle & 0xFFFF0000u) != kHandleTag || i >= kMaxClients || !samplesGuestAddress) return;
    g_frames++;
#ifdef PES17_ANDROID
    if (!g_outputOpen) return;
    if (android::audio::QueuedFrames() > kHighWaterFrames) { g_dropped++; return; }
    {
        // Six planes of 256 big-endian floats to interleaved host floats,
        // the same conversion the SDL path makes; the sink folds them down.
        const uint32_t* in = reinterpret_cast<const uint32_t*>(guest::Base() + samplesGuestAddress);
        alignas(16) float out[kFrameFloats];
        float channelPeak[kChannels]{};
        uint32_t channelNonZero[kChannels]{};
        for (uint32_t s = 0; s < kSamplesPerChannel; s++)
            for (uint32_t c = 0; c < kChannels; c++)
            {
                uint32_t bits; std::memcpy(&bits, &in[c * kSamplesPerChannel + s], 4);
                bits = __builtin_bswap32(bits);
                float sample;
                std::memcpy(&sample, &bits, 4);
                out[s * kChannels + c] = sample;
                const float magnitude = std::isfinite(sample) ? std::abs(sample) : 0.0f;
                channelPeak[c] = std::max(channelPeak[c], magnitude);
                if (magnitude > 1.0e-6f) channelNonZero[c]++;
            }

        // This is the title's final 5.1 mixer output, before the iOS sink
        // downmixes it. It distinguishes a silent guest mixer from a sink fault.
        static thread_local auto lastMixerReport = Clock::time_point{};
        const auto now = Clock::now();
        if (lastMixerReport.time_since_epoch().count() == 0 ||
            now - lastMixerReport >= std::chrono::seconds(2))
        {
            lastMixerReport = now;
            LOGI("audio: mixer submit handle %u addr %08X; 5.1 FL %.5f/%u FR %.5f/%u "
                 "FC %.5f/%u LFE %.5f/%u BL %.5f/%u BR %.5f/%u",
                 i, samplesGuestAddress,
                 channelPeak[0], channelNonZero[0], channelPeak[1], channelNonZero[1],
                 channelPeak[2], channelNonZero[2], channelPeak[3], channelNonZero[3],
                 channelPeak[4], channelNonZero[4], channelPeak[5], channelNonZero[5]);
        }
        float framePeak = 0.0f;
        for (float peak : channelPeak) framePeak = std::max(framePeak, peak);
        float previousPeak = g_mixerPeak.load(std::memory_order_relaxed);
        while (previousPeak < framePeak &&
               !g_mixerPeak.compare_exchange_weak(previousPeak, framePeak,
                                                  std::memory_order_release,
                                                  std::memory_order_relaxed)) {}
        android::audio::Write(out, kSamplesPerChannel);

        // Report mixer pacing alongside the signal diagnostics while the
        // render callback is active; Report() reads counters only.
        static thread_local auto lastSummary = Clock::time_point{};
        const auto summaryNow = Clock::now();
        if (lastSummary.time_since_epoch().count() == 0 ||
            summaryNow - lastSummary >= std::chrono::seconds(5))
        {
            lastSummary = summaryNow;
            Report();
        }
    }
    return;
#endif
#ifdef PES17_USE_SDL
    std::lock_guard<std::mutex> guard(g_streamLock);
    if (!g_stream) return;
    const int queued = SDL_GetAudioStreamQueued(g_stream);
    if (queued > int(kHighWaterFrames * kFrameBytes)) { g_dropped++; return; }

    // Six planes of 256 big-endian floats to interleaved host floats.
    const uint32_t* in = reinterpret_cast<const uint32_t*>(guest::Base() + samplesGuestAddress);
    alignas(16) float out[kFrameFloats];
    for (uint32_t s = 0; s < kSamplesPerChannel; s++)
        for (uint32_t c = 0; c < kChannels; c++)
        {
            uint32_t bits; std::memcpy(&bits, &in[c * kSamplesPerChannel + s], 4);
            bits = __builtin_bswap32(bits);
            std::memcpy(&out[s * kChannels + c], &bits, 4);
        }
    if (!SDL_PutAudioStreamData(g_stream, out, int(kFrameBytes)))
    {
        static bool warned = false;
        if (!warned) { warned = true; LOGW("audio: put failed (%s)", SDL_GetError()); }
    }
#endif
}

float apu::audio::ConsumePeak()
{
    return g_mixerPeak.exchange(0.0f, std::memory_order_acq_rel);
}

void apu::audio::Report()
{
    if (!g_callbacks) return;
    LOGI("audio: %llu callbacks, %llu frames submitted, %llu dropped, %llu early pumps; output %s",
         (unsigned long long)g_callbacks.load(), (unsigned long long)g_frames.load(),
         (unsigned long long)g_dropped.load(), (unsigned long long)g_earlyPumps.load(),
         g_outputOpen ? "open" : "closed");
}
