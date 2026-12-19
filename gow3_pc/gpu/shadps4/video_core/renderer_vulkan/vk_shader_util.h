// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Shader {
struct Info;
}

namespace Vulkan {

/**
 * @brief Creates a vulkan shader module from SPIR-V bytecode.
 * @param code The SPIR-V bytecode data.
 * @param device The vulkan device handle
 */
vk::ShaderModule CompileSPV(std::span<const u32> code, vk::Device device);

/// gow3: the module of a translated guest shader. Pixel shaders whose only side effect is the
/// runtime's own note of a missing memory page get the EarlyFragmentTests mode here
/// (early_fragment_tests.h), so the shader cache keeps the binary without it and
/// GOW3_EARLY_FRAGMENT_TESTS=0 takes it back for every shader.
vk::ShaderModule CompileSPV(std::span<const u32> code, const Shader::Info& info, vk::Device device);

} // namespace Vulkan
