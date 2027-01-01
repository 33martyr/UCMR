// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

namespace AmdGpu {
struct ComputeProgram;
union Regs;
} // namespace AmdGpu

namespace Shader {
struct Info;
}

namespace Vulkan {

class Rasterizer;

/// Attempts to execute a shader using HLE if possible.
bool ExecuteShaderHLE(const Shader::Info& info, const AmdGpu::Regs& regs,
                      const AmdGpu::ComputeProgram& cs_program, Rasterizer& rasterizer);

/// gow3 diagnostics (GOW3_SCALAR_COPY_CHECK=1): compares the sources of the CPU scalar copies made
/// since the last submission with guest memory now (Rasterizer::OnSubmit).
void CheckScalarCopySources();

/// gow3: The Last of Us has its own build of Uncharted's one-dword-per-group constant copy (see
/// ExecuteScalarCopyHLE). True only for that shader in that game: Uncharted never takes this path.
bool IsTlouScalarCopy(u64 hash);

} // namespace Vulkan
