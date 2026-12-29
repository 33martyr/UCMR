// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_fsr4_amd.h"

#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <stdbool.h>
#include <vector>

#include <vulkan/vulkan.h>

#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// AMD's FSR API (MIT; the 2.3.0 headers of the fsr-vulkan submodule describe the same structures as SDK 2.4). In a
// namespace of its own: the v07 provider of vk_fsr4.cpp has structures of the same names with another layout.
namespace AmdFfx {
#include "../../../third_party/fsr-vulkan/upstream/ffx-2.3.0/Kits/FidelityFX/api/include/ffx_api.h"
#include "../../../third_party/fsr-vulkan/upstream/ffx-2.3.0/Kits/FidelityFX/api/include/ffx_api_types.h"
#include "../../../third_party/fsr-vulkan/upstream/ffx-2.3.0/Kits/FidelityFX/upscalers/include/ffx_upscale.h"

// The two Vulkan structures of AMD's vk/ffx_api_vk.h that are used here (not in the submodule).
struct VkDeviceContext {
    VkDevice vkDevice;
    VkPhysicalDevice vkPhysicalDevice;
    PFN_vkGetDeviceProcAddr vkDeviceProcAddr;
};
// SDK 2.4 numbers its backends differently from the 2.3.0 headers above: Vulkan is 0x01000000 there, 0x02000000 before.
// With the old number AMD's DLL finds no provider (context creation failed, 4).
constexpr uint64_t BackendVk24 = 0x01000003u;
struct ffxCreateBackendVKDesc {
    ffxCreateContextDescHeader header;
    VkDeviceContext deviceContext;
};
} // namespace AmdFfx

namespace Vulkan {

namespace {

using namespace AmdFfx;

constexpr const char* LoaderName = "amd_fidelityfx_loader_vk.dll";
constexpr const char* UpscalerName = "amd_fidelityfx_upscaler_vk.dll";
// AMD's backend keeps the state of 4 queued frames (FFX_MAX_QUEUED_FRAMES): at most 3 may still run on the GPU.
constexpr size_t MaxFramesInFlight = 3;

struct Functions {
    PfnFfxCreateContext create{};
    PfnFfxDestroyContext destroy{};
    PfnFfxQuery query{};
    PfnFfxDispatch dispatch{};
};

#ifdef _WIN32
std::filesystem::path ExecutableDirectory() {
    std::wstring path(MAX_PATH, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    path.resize(length);
    return std::filesystem::path{path}.parent_path();
}

// The platform part: AMD ships these DLLs for Windows only.
bool LoadFunctions(Functions& f) {
    HMODULE module = LoadLibraryW((ExecutableDirectory() / LoaderName).c_str());
    if (!module) {
        return false;
    }
    f.create = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(module, "ffxCreateContext"));
    f.destroy = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(module, "ffxDestroyContext"));
    f.query = reinterpret_cast<PfnFfxQuery>(GetProcAddress(module, "ffxQuery"));
    f.dispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(module, "ffxDispatch"));
    return f.create && f.destroy && f.query && f.dispatch;
}
#else
bool LoadFunctions(Functions&) {
    return false;
}
#endif

void Message(uint32_t type, const wchar_t* message) {
    std::printf("Upscaler: AMD FSR %s: %ls\n", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning",
                message);
}

uint32_t SurfaceFormat(vk::Format format) {
    switch (format) {
    case vk::Format::eR16G16B16A16Sfloat:
        return FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT;
    case vk::Format::eR8G8B8A8Unorm:
        return FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    case vk::Format::eB8G8R8A8Unorm:
        return FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM;
    case vk::Format::eA2B10G10R10UnormPack32:
        return FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM;
    case vk::Format::eB10G11R11UfloatPack32:
        return FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT;
    case vk::Format::eR16G16Sfloat:
        return FFX_API_SURFACE_FORMAT_R16G16_FLOAT;
    case vk::Format::eR32Sfloat:
    case vk::Format::eD32Sfloat:
    case vk::Format::eD32SfloatS8Uint:
        return FFX_API_SURFACE_FORMAT_R32_FLOAT;
    default:
        return FFX_API_SURFACE_FORMAT_UNKNOWN;
    }
}

} // namespace

struct Fsr4Amd::Impl {
    const Instance& instance;
    Scheduler& scheduler;
    Functions f;
    VkDeviceContext device{};
    int supported = -1; ///< not asked yet
    uint64_t version = 0;
    ffxContext context{};
    bool context_ok = false;
    u32 out_width = 0, out_height = 0;
    bool hdr = false, auto_exposure = false;
    std::deque<u64> in_flight; ///< scheduler ticks of the recent dispatches
    std::string problem;
    bool fatal = false;

    Impl(const Instance& instance_, Scheduler& scheduler_) : instance{instance_}, scheduler{scheduler_} {}

    ~Impl() {
        if (context_ok) {
            scheduler.Finish();
            f.destroy(&context, nullptr);
        }
    }

    void Fail(std::string reason, bool permanent) {
        if (problem != reason) {
            std::printf("Upscaler: FSR 4 (AMD) unavailable: %s\n", reason.c_str());
        }
        problem = std::move(reason);
        fatal |= permanent;
    }

    bool Supported() {
        if (supported >= 0) {
            return supported == 1;
        }
        supported = 0;
        if (!LoadFunctions(f)) {
            Fail(std::string{LoaderName} + " could not be loaded", true);
            return false;
        }
        device = {instance.GetDevice(), instance.GetPhysicalDevice(),
                  VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr};
        uint64_t count = 0;
        ffxQueryDescGetVersions q{};
        q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q.device = &device;
        q.outputCount = &count;
        f.query(nullptr, &q.header);
        std::vector<uint64_t> ids(count);
        std::vector<const char*> names(count);
        q.versionIds = ids.data();
        q.versionNames = names.data();
        if (count == 0 || f.query(nullptr, &q.header) != FFX_API_RETURN_OK) {
            Fail(std::string{UpscalerName} + " offers no upscaler on this GPU", true);
            return false;
        }
        std::string offered;
        for (uint64_t i = 0; i < count; ++i) {
            const std::string name = names[i] ? names[i] : "?";
            offered += (i ? ", " : "") + name;
            if (!version && name.starts_with("4.")) {
                version = ids[i];
            }
        }
        std::printf("Upscaler: AMD FSR SDK offers %s on this GPU\n", offered.c_str());
        if (!version) {
            Fail("AMD's FSR 4 does not run on this GPU (AMD offers " + offered + " here)", true);
            return false;
        }
        supported = 1;
        return true;
    }

    bool Create(u32 ow, u32 oh, bool want_hdr, bool want_exposure) {
        if (context_ok) {
            scheduler.WaitSubmitted(); // the open command buffer is not submitted (Finish would submit it)
            f.destroy(&context, nullptr);
            context_ok = false;
            in_flight.clear();
        }
        ffxOverrideVersion override_version{};
        override_version.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        override_version.versionId = version;
        ffxCreateBackendVKDesc backend{};
        backend.header.type = BackendVk24;
        backend.header.pNext = &override_version.header;
        backend.deviceContext = device;
        ffxCreateContextDescUpscale desc{};
        desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        desc.header.pNext = &backend.header;
        desc.flags = (want_hdr ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE : 0u) |
                     (want_exposure ? FFX_UPSCALE_ENABLE_AUTO_EXPOSURE : 0u);
        // Any preset's render size fits: the context is not recreated for a size change.
        desc.maxRenderSize = {ow, oh};
        desc.maxUpscaleSize = {ow, oh};
        desc.fpMessage = Message;
        if (const auto result = f.create(&context, &desc.header, nullptr); result != FFX_API_RETURN_OK) {
            Fail("context creation failed (" + std::to_string(result) + ")", true);
            return false;
        }
        context_ok = true;
        ffxQueryGetProviderVersion provider{};
        provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        f.query(&context, &provider.header);
        const std::string name = provider.versionName ? provider.versionName : "?";
        if (!name.starts_with("4.")) {
            Fail("AMD's DLL gave FSR " + name + ", not FSR 4, on this GPU", true);
            return false;
        }
        out_width = ow;
        out_height = oh;
        hdr = want_hdr;
        auto_exposure = want_exposure;
        std::printf("Upscaler: FSR %s (AMD), output %ux%u%s\n", name.c_str(), ow, oh, hdr ? ", HDR input" : "");
        return true;
    }

    bool Record(const Fsr4Upscaler::Frame& fr) {
        if (fatal || !Supported()) {
            return false;
        }
        const uint32_t color_format = SurfaceFormat(fr.color.format);
        const uint32_t depth_format = SurfaceFormat(fr.depth.format);
        if (color_format == FFX_API_SURFACE_FORMAT_UNKNOWN || depth_format == FFX_API_SURFACE_FORMAT_UNKNOWN) {
            Fail("unsupported image format (color " + vk::to_string(fr.color.format) + ", depth " +
                     vk::to_string(fr.depth.format) + ")",
                 true);
            return false;
        }
        // Linear HDR color (the native-resolution scene) like FSR 3.1; the scaled presets get the tonemapped frame.
        const bool want_hdr = fr.color.format == vk::Format::eR16G16B16A16Sfloat;
        const bool want_exposure = want_hdr && fr.auto_exposure;
        if (!context_ok || fr.output.width != out_width || fr.output.height != out_height || want_hdr != hdr ||
            want_exposure != auto_exposure) {
            if (!Create(fr.output.width, fr.output.height, want_hdr, want_exposure)) {
                return false;
            }
        }
        while (!in_flight.empty() && scheduler.IsFree(in_flight.front())) {
            in_flight.pop_front();
        }
        while (in_flight.size() >= MaxFramesInFlight) {
            scheduler.Wait(in_flight.front());
            in_flight.pop_front();
        }
        const auto resource = [](const Fsr4Upscaler::Image& image, uint32_t format, uint32_t usage,
                                 uint32_t state) {
            FfxApiResource r{};
            r.resource = reinterpret_cast<void*>(VkImage(image.image));
            r.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
            r.description.format = format;
            r.description.width = image.width;
            r.description.height = image.height;
            r.description.depth = 1;
            r.description.mipCount = 1;
            r.description.usage = usage;
            r.state = state; // GENERIC_READ and UNORDERED_ACCESS are both layout General in AMD's backend
            return r;
        };
        const uint32_t depth_usage =
            FFX_API_RESOURCE_USAGE_DEPTHTARGET |
            (fr.depth.format == vk::Format::eD32SfloatS8Uint ? FFX_API_RESOURCE_USAGE_STENCILTARGET : 0u);
        ffxDispatchDescUpscale d{};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = reinterpret_cast<void*>(VkCommandBuffer(fr.cmdbuf));
        d.color = resource(fr.color, color_format, FFX_API_RESOURCE_USAGE_READ_ONLY,
                           FFX_API_RESOURCE_STATE_GENERIC_READ);
        d.depth = resource(fr.depth, depth_format, depth_usage, FFX_API_RESOURCE_STATE_GENERIC_READ);
        d.motionVectors = resource(fr.motion, FFX_API_SURFACE_FORMAT_R16G16_FLOAT,
                                   FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_GENERIC_READ);
        d.output = resource(fr.output, FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT, FFX_API_RESOURCE_USAGE_UAV,
                            FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.jitterOffset = {fr.jitter[0], fr.jitter[1]};
        d.motionVectorScale = {1.0f, 1.0f}; // the vectors are in render pixels
        d.renderSize = {fr.render_width, fr.render_height};
        d.upscaleSize = {fr.output.width, fr.output.height};
        d.enableSharpening = fr.sharpen && fr.sharpness > 0.0f;
        d.sharpness = fr.sharpness;
        d.frameTimeDelta = fr.frame_ms;
        d.preExposure = 1.0f;
        d.reset = fr.reset;
        d.cameraNear = fr.near_plane;
        d.cameraFar = fr.far_plane;
        d.cameraFovAngleVertical = fr.vertical_fov;
        d.viewSpaceToMetersFactor = 1.0f;
        if (const auto result = f.dispatch(&context, &d.header); result != FFX_API_RETURN_OK) {
            Fail("dispatch failed (" + std::to_string(result) + ")", false);
            return false;
        }
        in_flight.push_back(scheduler.CurrentTick());
        problem.clear();
        return true;
    }
};

bool Fsr4Amd::Present() {
#ifdef _WIN32
    const auto directory = ExecutableDirectory();
    return std::filesystem::is_regular_file(directory / LoaderName) &&
           std::filesystem::is_regular_file(directory / UpscalerName);
#else
    return false;
#endif
}

Fsr4Amd::Fsr4Amd(const Instance& instance, Scheduler& scheduler)
    : impl{std::make_unique<Impl>(instance, scheduler)} {}

Fsr4Amd::~Fsr4Amd() = default;

bool Fsr4Amd::Supported() {
    return impl->Supported();
}

bool Fsr4Amd::Record(const Fsr4Upscaler::Frame& frame) {
    return impl->Record(frame);
}

const std::string& Fsr4Amd::Problem() const noexcept {
    return impl->problem;
}

bool Fsr4Amd::Fatal() const noexcept {
    return impl->fatal;
}

} // namespace Vulkan
