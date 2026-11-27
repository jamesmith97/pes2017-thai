// Which Vulkan the iOS build talks to: MoltenVK, embedded in the app as
// Frameworks/MoltenVK.framework and opened at run time like Android's
// libvulkan.so. Opening it rather than linking it keeps the runtime's
// function-pointer loader (gpu/vulkan/loader.h) exactly as on Android -- a
// linked MoltenVK would export vkGetInstanceProcAddr under the same name as
// the loader's pointer.
#if defined(PES17_ANDROID) && defined(PES17_IOS)
#include "../android/android.h"
#include "../log.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <string>

namespace
{
    std::string g_description = "MoltenVK (not opened)";
}

void android::driver::Select(const char*, const char*) {}

void* android::driver::Open(std::string& error)
{
    // The framework sits beside the executable under Frameworks/; @rpath
    // points there (the app's LD_RUNPATH_SEARCH_PATHS), and the absolute path
    // is tried as well in case it does not.
    std::string executable;
    {
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        executable.resize(size);
        if (_NSGetExecutablePath(executable.data(), &size) == 0)
            executable.resize(std::char_traits<char>::length(executable.c_str()));
        else
            executable.clear();
    }
    const std::string bundle = executable.substr(0, executable.find_last_of('/'));
    const std::string candidates[] = {
        "@rpath/MoltenVK.framework/MoltenVK",
        bundle + "/Frameworks/MoltenVK.framework/MoltenVK",
        "@rpath/libMoltenVK.dylib",
        bundle + "/Frameworks/libMoltenVK.dylib",
    };
    std::string tried;
    for (const std::string& path : candidates)
    {
        void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!library)
        {
            const char* why = dlerror();
            tried += "\n  " + path + ": " + (why ? why : "?");
            continue;
        }
        void* entry = dlsym(library, "vkGetInstanceProcAddr");
        if (!entry) entry = dlsym(library, "vk_icdGetInstanceProcAddr");
        if (entry)
        {
            g_description = "MoltenVK (" + path + ")";
            return entry;
        }
        dlclose(library);
        tried += "\n  " + path + ": no vkGetInstanceProcAddr";
    }
    error = "MoltenVK could not be opened:" + tried;
    LOGE("vulkan: %s", error.c_str());
    return nullptr;
}

const std::string& android::driver::Description() { return g_description; }
bool android::driver::CustomDriverFailed() { return false; }
#endif  // PES17_ANDROID && PES17_IOS
