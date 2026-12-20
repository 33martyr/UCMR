// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: FSR 4 through AMD's own signed Vulkan DLLs (AMD FSR SDK 2.4: amd_fidelityfx_loader_vk.dll and
// amd_fidelityfx_upscaler_vk.dll, MIT licensed, next to the runtime). AMD ships them for Windows only, and they give
// FSR 4 only on the Radeon GPUs AMD supports; elsewhere Fsr4Upscaler uses the model files (vk_fsr4.cpp).
#pragma once
#include <memory>
#include <string>
#include "video_core/renderer_vulkan/vk_fsr4.h"
namespace Vulkan {
class Instance;
class Scheduler;
class Fsr4Amd {
public:
    /// Both DLLs are next to the runtime (Windows only; false elsewhere).
    static bool Present();
    Fsr4Amd(const Instance& instance, Scheduler& scheduler);
    ~Fsr4Amd();
    /// Loads the DLLs and asks them for an FSR 4 version on this GPU (once). False: Problem() says why.
    bool Supported();
    /// Records FSR 4 into `frame.cmdbuf` (all images in layout General); the output stays in General.
    bool Record(const Fsr4Upscaler::Frame& frame);
    [[nodiscard]] const std::string& Problem() const noexcept;
    /// FSR 4 from AMD's DLLs will not run in this session.
    [[nodiscard]] bool Fatal() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace Vulkan
