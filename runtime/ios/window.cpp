// The view's CAMetalLayer, handed to the presenter as Android hands it a
// surface (runtime/android/window.cpp has the same rules).
//
// On iOS the layer lives as long as the view, and the view as long as the app,
// so the surface never really goes away. What changes is its size (rotation
// between the two landscape orientations keeps it) and whether the app is in
// front: in the background nothing may be presented, so the app reports
// Paused and the presenter lets frames go.
#if defined(PES17_ANDROID) && defined(PES17_IOS)
#include "../android/android.h"
#include "../log.h"
#include "../gpu/vulkan/pipeline.h"
#include "ios.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace
{
    std::mutex g_lock;
    std::condition_variable g_wake;
    void* g_layer = nullptr;                    // CAMetalLayer*, retained by the view
    uint32_t g_width = 0, g_height = 0;
    double g_refreshHz = 60.0;
    // The phone's own layer, remembered while an external display takes over,
    // so it can be restored when the display is unplugged.
    void* g_phoneLayer = nullptr;
    uint32_t g_phoneWidth = 0, g_phoneHeight = 0;
    double g_phoneHz = 60.0;
    bool g_external = false;                     // an external display is presenting
    std::atomic<uint64_t> g_generation{ 0 };
    std::atomic<uint32_t> g_holders{ 0 };
    std::atomic<bool> g_paused{ false };
    std::atomic<bool> g_running{ true };
}

uint64_t android::WindowGeneration() { return g_generation.load(std::memory_order_acquire); }

ANativeWindow* android::AcquireWindow()
{
    std::lock_guard lock(g_lock);
    if (!g_layer) return nullptr;
    g_holders.fetch_add(1, std::memory_order_relaxed);
    return static_cast<ANativeWindow*>(g_layer);
}

void android::ReleaseWindow(ANativeWindow* window)
{
    if (!window) return;
    {
        std::lock_guard lock(g_lock);
        if (g_holders.load(std::memory_order_relaxed) > 0)
            g_holders.fetch_sub(1, std::memory_order_relaxed);
    }
    g_wake.notify_all();
}

bool android::WaitForWindow(int milliseconds)
{
    std::unique_lock lock(g_lock);
    if (g_layer) return true;
    if (milliseconds < 0)
    {
        g_wake.wait(lock, [] { return g_layer != nullptr || !g_running.load(); });
        return g_layer != nullptr;
    }
    g_wake.wait_for(lock, std::chrono::milliseconds(milliseconds),
                    [] { return g_layer != nullptr || !g_running.load(); });
    return g_layer != nullptr;
}

void android::WindowSize(uint32_t& width, uint32_t& height)
{
    std::lock_guard lock(g_lock);
    width = g_width;
    height = g_height;
}

double android::RefreshHz()
{
    std::lock_guard lock(g_lock);
    return g_refreshHz;
}

bool android::Paused() { return g_paused.load(std::memory_order_relaxed); }
bool android::Running() { return g_running.load(std::memory_order_relaxed); }
void android::WindowReleased() { g_wake.notify_all(); }

namespace ios::detail
{
    // Make `layer` the one the presenter draws into (caller holds g_lock).
    void ApplyLayerLocked(void* layer, uint32_t width, uint32_t height, double refreshHz)
    {
        const bool changed = layer != g_layer || width != g_width || height != g_height;
        g_layer = layer;
        g_width = width;
        g_height = height;
        if (refreshHz > 20.0 && refreshHz < 500.0) g_refreshHz = refreshHz;
        // The same layer at a new size is still a change: the presenter makes
        // its swapchain again.
        if (changed) g_generation.fetch_add(1, std::memory_order_release);
    }

    void SetLayer(void* layer, uint32_t width, uint32_t height, double refreshHz)
    {
        {
            std::lock_guard lock(g_lock);
            // Remember the phone's layer; while an external display is on, it
            // keeps presenting and the phone's updates only wait in the wings.
            g_phoneLayer = layer;
            g_phoneWidth = width;
            g_phoneHeight = height;
            if (refreshHz > 20.0 && refreshHz < 500.0) g_phoneHz = refreshHz;
            if (!g_external) ApplyLayerLocked(layer, width, height, refreshHz);
        }
        g_wake.notify_all();
        LOGI("ios: layer %p, %ux%u at %.2f Hz%s", layer, width, height, refreshHz,
             g_external ? " (phone, external display active)" : "");
    }

    void SetExternalLayer(void* layer, uint32_t width, uint32_t height, double refreshHz)
    {
        {
            std::lock_guard lock(g_lock);
            g_external = true;
            ApplyLayerLocked(layer, width, height, refreshHz);
        }
        g_wake.notify_all();
        LOGI("ios: external display layer %p, %ux%u at %.2f Hz", layer, width, height, refreshHz);
    }

    void ClearExternalLayer()
    {
        {
            std::lock_guard lock(g_lock);
            g_external = false;
            // Back to the phone, at whatever size it is now.
            ApplyLayerLocked(g_phoneLayer, g_phoneWidth, g_phoneHeight, g_phoneHz);
        }
        g_wake.notify_all();
        LOGI("ios: external display gone; back to the phone layer %p, %ux%u", g_phoneLayer, g_phoneWidth, g_phoneHeight);
    }

    void SetPaused(bool paused)
    {
        if (paused) vk::pipeline::SaveCache();
        g_paused.store(paused, std::memory_order_relaxed);
        g_wake.notify_all();
        LOGI("ios: %s", paused ? "paused" : "resumed");
    }

    void SetRunning(bool running)
    {
        g_running.store(running, std::memory_order_relaxed);
        g_wake.notify_all();
    }
}
#endif  // PES17_ANDROID && PES17_IOS
