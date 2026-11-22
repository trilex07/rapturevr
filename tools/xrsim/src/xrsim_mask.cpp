// RaptureVR: XR_KHR_visibility_mask with SteamVR's PSVR2 line loop (E061). The mod's mask-shaped foveation cull
// (FoveationMaskCull) asks for the line loop; the meshes are not implemented (count 0, like a runtime without them).
#include "xrsim_internal.h"
#include "xrsim_mask_data.h"

namespace xrsim {

XRAPI_ATTR XrResult XRAPI_CALL xrsim_GetVisibilityMaskKHR(XrSession, XrViewConfigurationType, uint32_t viewIndex,
                                                          XrVisibilityMaskTypeKHR type, XrVisibilityMaskKHR* mask)
{
    if (!mask || viewIndex > 1) return XR_ERROR_VALIDATION_FAILURE;
    const float* v = viewIndex ? kMaskLoop1 : kMaskLoop0;
    const unsigned* ix = viewIndex ? kMaskLoopIdx1 : kMaskLoopIdx0;
    const uint32_t nv = static_cast<uint32_t>((viewIndex ? sizeof kMaskLoop1 : sizeof kMaskLoop0) / (2 * sizeof(float)));
    const uint32_t ni = static_cast<uint32_t>((viewIndex ? sizeof kMaskLoopIdx1 : sizeof kMaskLoopIdx0) / sizeof(unsigned));
    if (type != XR_VISIBILITY_MASK_TYPE_LINE_LOOP_KHR) {
        mask->vertexCountOutput = 0; mask->indexCountOutput = 0;
        return XR_SUCCESS;
    }
    mask->vertexCountOutput = nv; mask->indexCountOutput = ni;
    if (mask->vertexCapacityInput == 0 && mask->indexCapacityInput == 0) return XR_SUCCESS;
    if (mask->vertexCapacityInput < nv || mask->indexCapacityInput < ni) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!mask->vertices || !mask->indices) return XR_ERROR_VALIDATION_FAILURE;
    for (uint32_t i = 0; i < nv; ++i) mask->vertices[i] = {v[2 * i], v[2 * i + 1]};
    for (uint32_t i = 0; i < ni; ++i) mask->indices[i] = ix[i];
    return XR_SUCCESS;
}
} // namespace xrsim
