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

// XMA context API used by Xbox titles that do not configure contexts solely
// through direct memory writes. These imports mirror Xenia's xboxkrnl_audio_xma
// ABI and feed the same decoder/register path as the recompiled XAudio2 code.
PPC_FUNC(__imp__XMAInitializeContext)
{
    ctx.r3.u64 = apu::xma::InitializeContext(ctx.r3.u32, ctx.r4.u32) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMASetInputBuffer0)
{
    ctx.r3.u64 = apu::xma::SetInputBuffer(ctx.r3.u32, 0, ctx.r4.u32, ctx.r5.u32) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMASetInputBuffer1)
{
    ctx.r3.u64 = apu::xma::SetInputBuffer(ctx.r3.u32, 1, ctx.r4.u32, ctx.r5.u32) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMAIsInputBuffer0Valid)
{
    ctx.r3.u64 = apu::xma::IsInputBufferValid(ctx.r3.u32, 0) ? 1u : 0u;
}

PPC_FUNC(__imp__XMAIsInputBuffer1Valid)
{
    ctx.r3.u64 = apu::xma::IsInputBufferValid(ctx.r3.u32, 1) ? 1u : 0u;
}

PPC_FUNC(__imp__XMASetInputBuffer0Valid)
{
    ctx.r3.u64 = apu::xma::SetInputBufferValid(ctx.r3.u32, 0, true) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMASetInputBuffer1Valid)
{
    ctx.r3.u64 = apu::xma::SetInputBufferValid(ctx.r3.u32, 1, true) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMAIsOutputBufferValid)
{
    ctx.r3.u64 = apu::xma::IsOutputBufferValid(ctx.r3.u32) ? 1u : 0u;
}

PPC_FUNC(__imp__XMASetOutputBufferValid)
{
    ctx.r3.u64 = apu::xma::SetOutputBufferValid(ctx.r3.u32, true) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMAGetInputBufferReadOffset)
{
    ctx.r3.u64 = apu::xma::GetInputBufferReadOffset(ctx.r3.u32);
}

PPC_FUNC(__imp__XMASetInputBufferReadOffset)
{
    ctx.r3.u64 = apu::xma::SetInputBufferReadOffset(ctx.r3.u32, ctx.r4.u32) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMAGetOutputBufferReadOffset)
{
    ctx.r3.u64 = apu::xma::GetOutputBufferReadOffset(ctx.r3.u32);
}

PPC_FUNC(__imp__XMASetOutputBufferReadOffset)
{
    ctx.r3.u64 = apu::xma::SetOutputBufferReadOffset(ctx.r3.u32, ctx.r4.u32) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMAGetOutputBufferWriteOffset)
{
    ctx.r3.u64 = apu::xma::GetOutputBufferWriteOffset(ctx.r3.u32);
}

PPC_FUNC(__imp__XMAGetPacketMetadata)
{
    ctx.r3.u64 = apu::xma::GetPacketMetadata(ctx.r3.u32);
}

PPC_FUNC(__imp__XMASetLoopData)
{
    ctx.r3.u64 = apu::xma::SetLoopData(ctx.r3.u32, ctx.r4.u32) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMAEnableContext)
{
    ctx.r3.u64 = apu::xma::EnableContext(ctx.r3.u32) ? X_ERROR_SUCCESS : X_E_INVALIDARG;
}

PPC_FUNC(__imp__XMADisableContext)
{
    // DisableContext takes the per-context decoder lock. Decoding is synchronous
    // on the kicking thread, so returning from that lock is the completed block.
    if (!apu::xma::DisableContext(ctx.r3.u32)) { ctx.r3.u64 = X_E_INVALIDARG; return; }
    ctx.r3.u64 = X_ERROR_SUCCESS;
}

PPC_FUNC(__imp__XMABlockWhileInUse)
{
    ctx.r3.u64 = apu::xma::BlockWhileInUse(ctx.r3.u32) ? X_ERROR_SUCCESS : 1u;
}
