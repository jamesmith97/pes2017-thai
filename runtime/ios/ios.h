#pragma once
// What the iOS app shell (app.mm) tells the shared layer, the way jni.cpp
// tells it on Android. Nothing outside runtime/ios/ includes this.
#include <cstdint>

#if defined(PES17_ANDROID) && defined(PES17_IOS)
namespace ios::detail
{
    // window.cpp: the view's CAMetalLayer (retained by the view), its size in
    // pixels and the screen's refresh rate. Called on UIKit's main thread.
    void SetLayer(void* layer, uint32_t width, uint32_t height, double refreshHz);
    // An external display (HDMI/AirPlay). While one is set it is what the
    // renderer presents to; the phone's own layer is remembered and restored
    // when the display is cleared. The game plays on the TV, the phone keeps
    // the touch controls.
    void SetExternalLayer(void* layer, uint32_t width, uint32_t height, double refreshHz);
    void ClearExternalLayer();
    void SetPaused(bool paused);
    void SetRunning(bool running);
}
#endif
