#include "gpu_eye_copy.h"

namespace gfx {
namespace {
bool Rgba8(DXGI_FORMAT format)
{
    return format == DXGI_FORMAT_R8G8B8A8_TYPELESS || format == DXGI_FORMAT_R8G8B8A8_UNORM ||
           format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
}
bool Supported(const D3D11_TEXTURE2D_DESC& d)
{
    return d.Width && d.Height && d.MipLevels == 1 && d.ArraySize == 1 &&
        d.SampleDesc.Count == 1 && d.SampleDesc.Quality == 0 &&
        d.Usage == D3D11_USAGE_DEFAULT && d.CPUAccessFlags == 0 && Rgba8(d.Format);
}
}
EyeCopyResult CopyStereoPair(ID3D11DeviceContext* context,
    const std::array<ID3D11Texture2D*, 2>& source,
    const std::array<ID3D11Texture2D*, 2>& destination,
    bool queueCopies)
{
    if (!context || !source[0] || !source[1] || !destination[0] || !destination[1]) return EyeCopyResult::MissingInput;
    if (context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return EyeCopyResult::RequiresImmediateContext;
    if (source[0] == source[1] || destination[0] == destination[1]) return EyeCopyResult::AliasedPair;
    for (auto* from : source) for (auto* to : destination) if (from == to) return EyeCopyResult::AliasedPair;
    ID3D11Device* device{};
    context->GetDevice(&device);
    bool sameDevice = true;
    for (auto* texture : {source[0], source[1], destination[0], destination[1]}) {
        ID3D11Device* owner{};
        texture->GetDevice(&owner);
        sameDevice = sameDevice && owner == device;
        if (owner) owner->Release();
    }
    if (device) device->Release();
    if (!sameDevice) return EyeCopyResult::DifferentDevice;
    D3D11_TEXTURE2D_DESC pair[2][2]{};
    for (unsigned eye = 0; eye < 2; ++eye) {
        source[eye]->GetDesc(&pair[eye][0]);
        destination[eye]->GetDesc(&pair[eye][1]);
        const auto& from = pair[eye][0];
        const auto& to = pair[eye][1];
        if (!Supported(from) || !Supported(to)) return EyeCopyResult::UnsupportedTexture;
        if (from.Width != to.Width || from.Height != to.Height) return EyeCopyResult::DifferentLayout;
    }
    if (queueCopies) for (unsigned eye = 0; eye < 2; ++eye) context->CopyResource(destination[eye], source[eye]);
    return EyeCopyResult::Copied;
}
}
