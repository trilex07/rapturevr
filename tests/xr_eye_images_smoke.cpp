// L1 test of xr_eye_images.h: a timed-out swapchain image wait must neither leak nor illegally release the image.
#include "xr_eye_images.h"
#include <cstdio>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

namespace {
// Three images per chain and the OpenXR call-order rules that matter here.
struct Runtime {
    static constexpr unsigned kImages = 3;
    struct Chain { unsigned acquired{}, next{}, timeouts{}; bool waited{}; } chain[2];
    unsigned acquires{}, releases{}, callOrderErrors{};
    bool failRelease{};

    static unsigned Eye(XrSwapchain c) { return c == Chains()[0] ? 0u : 1u; }
    static const std::array<XrSwapchain, 2>& Chains()
    {
        static int tag[2];
        static const std::array<XrSwapchain, 2> chains{reinterpret_cast<XrSwapchain>(&tag[0]), reinterpret_cast<XrSwapchain>(&tag[1])};
        return chains;
    }
    XrResult AcquireSwapchainImage(XrSwapchain c, const XrSwapchainImageAcquireInfo*, std::uint32_t* index)
    {
        Chain& s = chain[Eye(c)];
        if (s.acquired == kImages) { ++callOrderErrors; return XR_ERROR_CALL_ORDER_INVALID; }
        *index = s.next; s.next = (s.next + 1) % kImages;
        ++s.acquired; ++acquires;
        return XR_SUCCESS;
    }
    XrResult WaitSwapchainImage(XrSwapchain c, const XrSwapchainImageWaitInfo*)
    {
        Chain& s = chain[Eye(c)];
        if (!s.acquired || s.waited) { ++callOrderErrors; return XR_ERROR_CALL_ORDER_INVALID; }
        if (s.timeouts) { --s.timeouts; return XR_TIMEOUT_EXPIRED; }
        s.waited = true;
        return XR_SUCCESS;
    }
    XrResult ReleaseSwapchainImage(XrSwapchain c, const XrSwapchainImageReleaseInfo*)
    {
        Chain& s = chain[Eye(c)];
        if (!s.waited) { ++callOrderErrors; return XR_ERROR_CALL_ORDER_INVALID; }
        if (failRelease) return XR_ERROR_RUNTIME_FAILURE;
        s.waited = false; --s.acquired; ++releases;
        return XR_SUCCESS;
    }
};
}

int main()
{
    const auto& chains = Runtime::Chains();
    {   // More timeouts than images, on either eye, then recovery with the same image.
        for (unsigned eye = 0; eye < 2; ++eye) {
            Runtime rt;
            xrdecoupled::EyeImages images;
            rt.chain[eye].timeouts = 8;
            for (int slot = 0; slot < 8; ++slot) CHECK(!images.Acquire(rt, chains, 5000000));
            CHECK(rt.chain[eye].acquired == 1);
            CHECK(images.Acquire(rt, chains, 5000000));
            CHECK(images.Index(0) == 0 && images.Index(1) == 0);
            CHECK(images.Release(rt, chains));
            for (unsigned frame = 1; frame <= 100; ++frame) {
                CHECK(images.Acquire(rt, chains, 5000000));
                CHECK(images.Index(0) == frame % Runtime::kImages && images.Index(1) == frame % Runtime::kImages);
                CHECK(images.Release(rt, chains));
            }
            CHECK(rt.acquires == 202 && rt.releases == 202 && rt.callOrderErrors == 0);
        }
    }
    {   // A failed synthesis keeps the unreleased pair for the next slot.
        Runtime rt;
        xrdecoupled::EyeImages images;
        CHECK(images.Acquire(rt, chains, 0));
        CHECK(images.Acquire(rt, chains, 0));
        CHECK(rt.acquires == 2 && rt.callOrderErrors == 0);
        rt.failRelease = true;
        CHECK(!images.Release(rt, chains));
        rt.failRelease = false;
        CHECK(images.Release(rt, chains));
        CHECK(rt.chain[0].acquired == 0 && rt.chain[1].acquired == 0);
    }
    {   // Presenter exit with one eye written and the other still timing out.
        Runtime rt;
        xrdecoupled::EyeImages images;
        rt.chain[1].timeouts = 1;
        CHECK(!images.Acquire(rt, chains, 5000000));
        images.Drain(rt, chains, 100000000);
        CHECK(rt.chain[0].acquired == 0 && rt.chain[1].acquired == 0 && rt.callOrderErrors == 0);
        images.Drain(rt, chains, 100000000);
        CHECK(rt.callOrderErrors == 0);
    }
    std::printf(failures ? "xr_eye_images_smoke: %d FAILED\n" : "xr_eye_images_smoke: ok\n", failures);
    return failures ? 1 : 0;
}
