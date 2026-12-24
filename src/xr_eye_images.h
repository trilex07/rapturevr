#pragma once
// Ownership of one swapchain image per eye across display slots.
// XR_TIMEOUT_EXPIRED from xrWaitSwapchainImage leaves the image acquired: it must be waited on again and may not be
// released. Forgetting it leaks the image, and once every image is held xrAcquireSwapchainImage fails for good.
#include <openxr/openxr.h>
#include <array>
#include <cstdint>

namespace xrdecoupled {
class EyeImages {
public:
    // True when both eyes hold a writable image. On false the acquired images are kept for the next call.
    template <class Api>
    bool Acquire(Api& api, const std::array<XrSwapchain, 2>& chains, XrDuration timeout)
    {
        for (unsigned eye = 0; eye < 2; ++eye) {
            Held& h = held_[eye];
            if (!h.acquired) {
                XrSwapchainImageAcquireInfo info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                if (XR_FAILED(api.AcquireSwapchainImage(chains[eye], &info, &h.index))) return false;
                h.acquired = true;
            }
            if (!h.waited) {
                XrSwapchainImageWaitInfo info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                info.timeout = timeout;
                if (api.WaitSwapchainImage(chains[eye], &info) != XR_SUCCESS) return false;
                h.waited = true;
            }
        }
        return true;
    }

    // Releases the images whose wait succeeded; an image still being waited for stays held.
    template <class Api>
    bool Release(Api& api, const std::array<XrSwapchain, 2>& chains)
    {
        bool ok = true;
        for (unsigned eye = 0; eye < 2; ++eye) {
            Held& h = held_[eye];
            if (!h.waited) continue;
            XrSwapchainImageReleaseInfo info{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            if (XR_SUCCEEDED(api.ReleaseSwapchainImage(chains[eye], &info))) h = {};
            else ok = false;
        }
        return ok;
    }

    // Presenter exit: the chains outlive the thread, so nothing may stay acquired.
    template <class Api>
    void Drain(Api& api, const std::array<XrSwapchain, 2>& chains, XrDuration timeout)
    {
        for (unsigned eye = 0; eye < 2; ++eye) {
            Held& h = held_[eye];
            if (!h.acquired || h.waited) continue;
            XrSwapchainImageWaitInfo info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            info.timeout = timeout;
            h.waited = api.WaitSwapchainImage(chains[eye], &info) == XR_SUCCESS;
        }
        (void)Release(api, chains);
    }

    std::uint32_t Index(unsigned eye) const { return held_[eye].index; }

private:
    struct Held { bool acquired{}, waited{}; std::uint32_t index{}; };
    std::array<Held, 2> held_{};
};
}
