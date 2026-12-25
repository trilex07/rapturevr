# Audit fixes and open problems, 2026-12-24

Source audit of `codex/steam-fg-dlaa-1212` at `47217cfd4`. Line numbers refer to that commit; the quoted line is the anchor once they move.
Found by reading the code. No MSVC build, game launch or headset run was done.

## Before you edit or merge

1. Search this file for the files you change.
2. READY: the fix is a commit on `audit/open-fixes-20261224`. Merge that branch or cherry-pick the commit, then run the check shown in the item.
3. ELSEWHERE: the fix exists on another branch and has to be ported.
4. OPEN: not fixed. If your change touches this place, fix it or say in the handoff why not. Do not rewrite the line unaware of it.
5. HYPOTHESIS: confirm the problem before changing code.
6. After the work, set the status to DONE with the commit hash, in the same commit. Never delete a row.

The rules in the project guide still apply: one behavioural change per build, dedicated branch, no higher evidence level than was run.

## Overview

| ID | Priority | Status | Problem |
|---|---|---|---|
| RV-01 | P1 | DONE | Presenter forgot a swapchain image after a 5 ms wait timeout; the headset stayed black |
| RV-02 | P1 | OPEN | VR does not return after session or instance loss, or a device change |
| RV-03 | P2 | DONE | Use after free: a map reference survives clear() |
| RV-04 | P2 | OPEN | Frame generation and DLAA are disabled for the whole session after a few errors |
| RV-05 | P2 | OPEN | Swapchain image released after a failed wait |
| RV-06 | P2 | OPEN | Infinite swapchain waits can hang the game thread |
| RV-07 | P3 | OPEN | Machine-specific SDK path in the build |

P1: the player loses VR or a feature until a restart. P2: stutter, possible crash or silent degradation. P3: upkeep.

## Items

### RV-01: Presenter forgot a swapchain image after a 5 ms wait timeout; the headset stayed black

P1, DONE in d7931a1. MSVC build and ctest pass. The simulator run with injected wait timeouts is still open.

```text
src/xr_screen.cpp:726  acquired[eye] = XR_SUCCEEDED(state.AcquireSwapchainImage(state.chains[eye], &acq, &index[eye]));
```

- Change: Included: src/xr_eye_images.h keeps the image for the next slot.
- Done when: ctest with MSVC, then the simulator with injected wait timeouts.
- Check that the fix is present: `git grep -n "xr_eye_images.h" -- src/xr_screen.cpp`

### RV-02: VR does not return after session or instance loss, or a device change

P1, OPEN

```text
src/xr_screen.cpp:501  } else if (changed.state==XR_SESSION_STATE_EXITING || changed.state==XR_SESSION_STATE_LOSS_PENDING) {
src/xr_screen.cpp:663  if (XR_FAILED(wr) || wr == XR_SESSION_LOSS_PENDING) {
src/xr_screen.cpp:2041  Log("xr-screen: device changed; diagnostic stopped, restart required\n"); state.failed=true; Cleanup(); ret...
```

- 2026-12-25: the first start is repeated when the headset or runtime is late (src/xr_start_retry.h, `Start` in
  src/xr_screen.cpp). Loss after a successful start is still open.
- Change: On EXITING, LOSS_PENDING or INSTANCE_LOSS_PENDING: stop the presenter, release swapchains, spaces, session and, for instance loss, the instance. Then retry creation with a growing delay. Clear the permanent-failure flag only after a successful restart. EXITING requested by the mod itself must not restart. The presenter loop must tell a transient xrWaitFrame error from session loss instead of sleeping and retrying forever.
- Done when: Simulator: end the session from the runtime side, start it again, and stereo returns without restarting the game. Normal shutdown still exits cleanly.

### RV-03: Use after free: a map reference survives clear()

P2, DONE in 7de4bf2. eye_aa_smoke writes 150 destinations: 2 missed before, 0 now.

```text
src/eye_aa.cpp:308  auto& rtv = rtvs[dst];
src/eye_aa.cpp:319  if (rtvs.size() > 64) { rtvs.clear(); srvs.clear(); }
src/eye_aa.cpp:347  context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
src/eye_aa.cpp:438  auto& rtv = rtvs[dst];
src/eye_aa.cpp:446  if (rtvs.size() > 64) { rtvs.clear(); srvs.clear(); }
src/eye_aa.cpp:610  context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
```

- Change: Run the size check and clear() before taking the reference, or hold a local ComPtr copy until OMSetRenderTargets.
- Done when: A test with more than 64 distinct targets passes under the debug layer or ASan.

### RV-04: Frame generation and DLAA are disabled for the whole session after a few errors

P2, OPEN

```text
src/xr_framegen.cpp:190  if (++s.errorsTotal >= 3) Disable("txfg errors");
src/xr_framegen.cpp:349  if (s.slowStreak >= 30) Disable("GPU cost above XrFrameGenMaxMs for 30 frames");
src/xr_dlss.cpp:544  s.failed.store(true, std::memory_order_release);
```

- Change: Replace the permanent disable with a retry after a growing delay, and reset the error count after stable frames. Log one line per state change.
- Done when: Three injected errors pause the feature and it returns on its own.

### RV-05: Swapchain image released after a failed wait

P2, OPEN

```text
src/xr_screen.cpp:1787  if (!ok2) { got[eye]=false; XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO}; state.Re...
```

- Change: Release the image only after a successful wait. On timeout or error keep the acquisition and retry the wait later; never acquire a second image meanwhile.
- Done when: No release call follows a failed wait.

### RV-06: Infinite swapchain waits can hang the game thread

P2, OPEN

```text
src/xr_screen.cpp:575  wait.timeout=XR_INFINITE_DURATION;
src/xr_screen.cpp:1288  XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; imageWait.timeout=XR_INFINITE_DURATION;
src/xr_screen.cpp:1785  XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; imageWait.timeout=XR_INFINITE_DURATION;
src/xr_hud.cpp:207  XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wait.timeout = XR_INFINITE_DURATION;
src/xr_icon.cpp:83  wait.timeout = XR_INFINITE_DURATION;
src/xr_icon.cpp:170  XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wait.timeout = XR_INFINITE_DURATION;
src/xr_laser.cpp:143  wait.timeout = XR_INFINITE_DURATION;
src/xr_vignette.cpp:83  wait.timeout = XR_INFINITE_DURATION;
```

- Change: Use a finite timeout and drop that layer for the frame. A timed-out image stays acquired, so apply the release rule from the related row.
- Done when: No XR_INFINITE_DURATION on the game or presenter thread.

### RV-07: Machine-specific SDK path in the build

P3, OPEN

```text
CMakeLists.txt:69  (machine path)
```

- Change: Use a cache variable or environment variable without a user-profile default.
- Done when: git grep finds no user-profile path in build files.
