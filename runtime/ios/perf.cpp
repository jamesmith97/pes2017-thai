// Performance and memory on iOS, where Android had core affinity, ADPF hints
// and /proc/meminfo.
//
// iOS has none of those. Threads are placed by quality-of-service class, and
// the memory that matters is not the device's total but what the app may use
// before the system kills it (os_proc_available_memory): about half of RAM by
// default, more with the increased-memory-limit entitlement. The defaults
// below are sized from that.
#if defined(PES17_ANDROID) && defined(PES17_IOS)
#include "../android/android.h"
#include "../env.h"
#include "../log.h"
#include "../gpu/vulkan/texture_cache.h"
#include "../gpu/vulkan/pipeline.h"

#include <os/proc.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sys/sysctl.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace
{
    uint64_t g_fullTextureBudget = 0;

    uint64_t PhysicalBytes()
    {
        uint64_t bytes = 0;
        size_t size = sizeof bytes;
        if (sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) != 0) return 0;
        return bytes;
    }
}

void android::perf::AddHintThread(bool) {}
void android::perf::ReportFrameWork(int64_t) {}

namespace
{
    qos_class_t GameQoS()
    {
        const char* mode = std::getenv("PES17_POWER_MODE");
        if (mode && std::strcmp(mode, "saver") == 0) return QOS_CLASS_UTILITY;
        // Balanced keeps foreground work responsive without requesting the
        // highest interactive priority continuously. iOS retains CPU control.
        return QOS_CLASS_USER_INITIATED;
    }
}

void android::perf::PinToBigCores() { pthread_set_qos_class_self_np(GameQoS(), 0); }
void android::perf::PinToAllCores() { pthread_set_qos_class_self_np(GameQoS(), 0); }
void android::perf::RaiseThreadPriority()
{
    const char* mode = std::getenv("PES17_POWER_MODE");
    pthread_set_qos_class_self_np(mode && std::strcmp(mode, "performance") == 0
        ? QOS_CLASS_USER_INTERACTIVE : GameQoS(), 0);
}

uint32_t android::perf::TotalMemoryMB() { return uint32_t(PhysicalBytes() >> 20); }

// What this process may still allocate before iOS ends it -- the number that
// matters on a phone, rather than what the device has free.
uint32_t android::perf::AvailableMemoryMB() { return uint32_t(os_proc_available_memory() >> 20); }

void android::perf::PrewarmBudget(uint32_t& maxSync, uint32_t& deadlineMs)
{
    const uint32_t totalMB = TotalMemoryMB();
    if (totalMB >= 7500) { maxSync = 40; deadlineMs = 600; }
    else if (totalMB >= 5500) { maxSync = 25; deadlineMs = 400; }
    else { maxSync = 15; deadlineMs = 250; }
    const uint64_t overrideMax = env::Number("PES17_PREWARM_MAX");
    const uint64_t overrideMs = env::Number("PES17_PREWARM_MS");
    if (overrideMax) maxSync = uint32_t(std::min<uint64_t>(overrideMax, 5000));
    if (overrideMs) deadlineMs = uint32_t(std::min<uint64_t>(overrideMs, 60000));
    LOGI("perf: prewarm budget %u pipelines / %u ms (%u MB RAM)", maxSync, deadlineMs, totalMB);
}

void android::perf::ApplyMemoryDefaults()
{
    const uint32_t totalMB = TotalMemoryMB();
    // What iOS lets this process have, read before anything big is allocated:
    // the guest's own space (bank, heap, image) is about 1 GB of it, and what
    // is left is shared between the renderer's caches and Metal.
    const uint32_t allowedMB = AvailableMemoryMB();
    const Paths& paths = GetPaths();

    // Documents/env_override: PES17_ switches, one NAME=value per line, for
    // trying settings without a rebuild (as files/env_override on Android).
    if (!paths.external.empty())
    {
        if (std::FILE* f = std::fopen((paths.external + "/env_override").c_str(), "r"))
        {
            char line[256];
            while (std::fgets(line, sizeof line, f))
            {
                std::string text(line);
                while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
                const size_t eq = text.find('=');
                if (eq == std::string::npos || eq == 0 || text.compare(0, 6, "PES17_") != 0) continue;
                setenv(text.substr(0, eq).c_str(), text.c_str() + eq + 1, 1);
                LOGI("perf: env_override %s", text.c_str());
            }
            std::fclose(f);
        }
    }

    // Textures get a fifth of what the process may use, between 192 MB and
    // 1 GB: a 6 GB iPhone without the entitlement allows about 3 GB.
    // Under 3.5 GB (4 GB iPhones) a sixth: those phones also always get
    // compressed textures (app.mm), so a smaller budget holds as many.
    const uint32_t textureMB = std::clamp(allowedMB / (allowedMB < 3500 ? 6 : 5), 192u, 1024u);
    char text[32];
    std::snprintf(text, sizeof text, "%u", textureMB);
    setenv("PES17_TEXTURE_BUDGET_MB", text, 0);
    setenv("PES17_SCENE_SCALE", "0.75", 0);
    const uint32_t arenaMB = allowedMB >= 5000 ? 384u : allowedMB >= 3000 ? 256u : 192u;
    std::snprintf(text, sizeof text, "%u", arenaMB);
    setenv("PES17_ARENA_MB", text, 0);
    // The arena's shadow is a cache of half a gigabyte; below 5 GB allowed it
    // costs more than it saves.
    if (allowedMB < 5000) setenv("PES17_NO_SHADOW", "1", 0);
    setenv("PES17_NO_MSAA", "1", 0);
    setenv("PES17_MAX_ANISO", "4", 0);
    if (!paths.files.empty())
    {
        setenv("PES17_SHADER_CACHE", (paths.files + "/shader_cache.bin").c_str(), 0);
        setenv("PES17_PIPELINE_CACHE", (paths.files + "/pipeline.cache").c_str(), 0);
    }
    LOGI("perf: %u MB of RAM, %u MB allowed to this app; textures %s MB, arena %u MB",
         totalMB, allowedMB, std::getenv("PES17_TEXTURE_BUDGET_MB"), arenaMB);
    // An absolute 3.5 GB threshold mislabels 4 GB devices even when the
    // increased-memory entitlement is present. Compare the process allowance
    // with physical RAM instead; this remains a runtime heuristic, not a
    // direct read of the signed entitlement.
    if (totalMB > 0 && allowedMB * 100u < totalMB * 68u)
        LOGW("perf: low memory allowance (%u/%u MB, %.1f%% of RAM); "
             "increased-memory-limit may be unavailable. Check the signing app "
             "and its entitlement options",
             allowedMB, totalMB, 100.0 * allowedMB / totalMB);
}

void android::perf::RestoreMemory()
{
    if (!g_fullTextureBudget) return;
    if (vk::textures::Budget() >= g_fullTextureBudget) return;
    vk::textures::SetBudget(g_fullTextureBudget);
    LOGI("perf: the texture budget is back to %llu MB", (unsigned long long)(g_fullTextureBudget >> 20));
}

// UIApplicationDidReceiveMemoryWarning, passed as level 15: the system is
// about to start ending processes, and this one is the biggest.
void android::perf::TrimMemory(int level)
{
    vk::pipeline::SaveCache();
    const uint64_t budget = vk::textures::Budget();
    if (budget && !g_fullTextureBudget) g_fullTextureBudget = budget;
    if (level >= 15 && g_fullTextureBudget)
        // Half, not a quarter: a quarter forced hundreds of MB of textures the
        // match was still using out at once, and re-reading them churned.
        vk::textures::SetBudget(std::max<uint64_t>(g_fullTextureBudget / 2, 64ull << 20));
    LOGW("perf: memory warning; the texture budget is now %llu MB, %u MB still allowed",
         (unsigned long long)(vk::textures::Budget() >> 20), AvailableMemoryMB());
}
#endif  // PES17_ANDROID && PES17_IOS
