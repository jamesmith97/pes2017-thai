// XAudio and XMA -- the kernel's side of sound. The mixer itself is XAudio2,
// statically linked into the title and so already recompiled; what it needs
// from the kernel is a render driver to pace it and hand its frames to, and
// hardware decoder contexts for its XMA voices. Both live in runtime/apu.
#include <ppc_recomp_shared.h>
#include "kernel.h"
#include "../guest.h"
#include "../log.h"
#include "../apu/audio.h"
#include "../apu/xma.h"
#include <atomic>
#include <cstdlib>
#include "trace.h"

namespace
{
    constexpr uint32_t X_E_INVALIDARG = 0x80070057;
}

// XAudioGetSpeakerConfig(uint32_t* speakerConfig)
// Report the Xbox 360 5.1 speaker layout used by the title's six-channel
// render mixer. The import's sole argument is the output pointer in r3.
PPC_FUNC(__imp__XAudioGetSpeakerConfig)
{
    if (auto* out = GuestPtr<be32>(ctx.r3.u32)) *out = 0x00010001u;
    ctx.r3.u64 = X_ERROR_SUCCESS;
}

// XAudioRegisterRenderDriverClient(const struct { callback; context; }* client, uint32_t* driverOut)
PPC_FUNC(__imp__XAudioRegisterRenderDriverClient)
{
    auto* client = GuestPtr<be32>(ctx.r3.u32);
    auto* driverOut = GuestPtr<be32>(ctx.r4.u32);
    if (!client || !client[0]) { ctx.r3.u64 = X_E_INVALIDARG; return; }
    uint32_t handle = apu::audio::RegisterClient(client[0], client[1]);
    if (!handle) { ctx.r3.u64 = X_E_INVALIDARG; return; }
    if (driverOut) *driverOut = handle;
    ctx.r3.u64 = X_ERROR_SUCCESS;
}

PPC_FUNC(__imp__XAudioUnregisterRenderDriverClient)
{
    apu::audio::UnregisterClient(ctx.r3.u32);
    ctx.r3.u64 = X_ERROR_SUCCESS;
}

// XAudioSubmitRenderDriverFrame(driver, const float samples[6][256])
PPC_FUNC(__imp__XAudioSubmitRenderDriverFrame)
{
    apu::audio::SubmitFrame(ctx.r3.u32, ctx.r4.u32);
    ctx.r3.u64 = X_ERROR_SUCCESS;
}

// The dashboard's per-category volumes; there is no dashboard, so full.
PPC_FUNC(__imp__XAudioGetVoiceCategoryVolume)
{
    if (auto* out = GuestPtr<be<float>>(ctx.r4.u32)) *out = 1.0f;
    ctx.r3.u64 = X_ERROR_SUCCESS;
}

// Report every category as changed on each query. The mixer may create or
// initialise music voices after its first render-driver callback; a one-shot
// initial mask leaves any category first observed later at its zero-initialised
// volume indefinitely. The dashboard is absent, so the paired volume import
// returns 1.0f for every category.
PPC_FUNC(__imp__XAudioGetVoiceCategoryVolumeChangeMask)
{
    if (auto* out = GuestPtr<be32>(ctx.r4.u32)) *out = 0xFFFFFFFFu;
    ctx.r3.u64 = X_ERROR_SUCCESS;
}

// XMACreateContext(void** contextOut)
PPC_FUNC(__imp__XMACreateContext)
{
    uint32_t context = apu::xma::AllocateContext();
    if (auto* out = GuestPtr<be32>(ctx.r3.u32)) *out = context;
    ctx.r3.u64 = context ? X_STATUS_SUCCESS : X_STATUS_NO_MEMORY;
}

PPC_FUNC(__imp__XMAReleaseContext)
{
    apu::xma::ReleaseContext(ctx.r3.u32);
    ctx.r3.u64 = 0;
}
