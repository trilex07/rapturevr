#pragma once
#include <d3d11.h>
#include <array>

namespace gfx {
enum class EyeCopyResult { Copied, MissingInput, RequiresImmediateContext, AliasedPair,
                           DifferentDevice, UnsupportedTexture, DifferentLayout };
// GPU-only transfer primitive for the future XR frame owner. Caller supplies two
// current, same-frame native eyes and acquired/waited XR destination images.
// Validates the entire pair before queuing either copy. Changes no pipeline state,
// performs no CPU readback/flush/wait, and never repeats an old eye on failure.
// XR frame/swapchain/fence ownership and colour calibration belong to the caller.
// queueCopies=false (E057): validate only; the caller writes the destinations itself (FXAA pass).
EyeCopyResult CopyStereoPair(ID3D11DeviceContext* context,
    const std::array<ID3D11Texture2D*, 2>& source,
    const std::array<ID3D11Texture2D*, 2>& destination,
    bool queueCopies = true);
}
