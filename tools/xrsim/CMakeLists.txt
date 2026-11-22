# rapture_xrsim64 - simulated PSVR2-shaped OpenXR runtime (x64, D3D11) for RaptureVR lab runs without a headset.
# Tool only: not part of the mod, never installed by tools/install.ps1. Source copied from
# VR-Stereo-Hub/Dishonored-VR src/tools/xrsim (zlib licence, see LICENSE.Dishonored-VR) with RaptureVR
# changes marked "RaptureVR:" (x64 name, PSVR2 defaults, startup.txt, recsize, raw capture).
# Build: cmake -S tools/xrsim -B build-xrsim -G "Visual Studio 18 2026" -A x64 -DOPENXR_SDK=C:/Users/Trilex/openxr-sdk
cmake_minimum_required(VERSION 3.20)
project(rapture_xrsim64 CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(NOT OPENXR_SDK)
  set(OPENXR_SDK "$ENV{OPENXR_SDK}")
endif()
add_library(rapture_xrsim64 SHARED
  src/xrsim_log.cpp src/xrsim_instance.cpp src/xrsim_session.cpp src/xrsim_frame.cpp
  src/xrsim_actions.cpp src/xrsim_control.cpp src/xrsim_compositor.cpp src/xrsim_mask.cpp src/xrsim.def)
set_target_properties(rapture_xrsim64 PROPERTIES PREFIX "" OUTPUT_NAME "rapture_xrsim64")
target_include_directories(rapture_xrsim64 PRIVATE src "${OPENXR_SDK}/include")
target_compile_definitions(rapture_xrsim64 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
target_link_libraries(rapture_xrsim64 PRIVATE d3d11 dxgi d3dcompiler windowscodecs shell32 ole32)
target_compile_options(rapture_xrsim64 PRIVATE /EHa /W3)
