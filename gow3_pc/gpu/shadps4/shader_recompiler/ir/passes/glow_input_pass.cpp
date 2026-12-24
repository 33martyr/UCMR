// SPDX-FileCopyrightText: Copyright 2026 gow3_pc
// SPDX-License-Identifier: GPL-2.0-or-later

// gow3 24 Dec 2026: the glow (bloom) of the three games starts with a pass that reads the scene's color and keeps
// its bright parts, scaled down. Three blurs, each on a smaller picture, follow, and the tonemap adds the result to
// the scene. All of these pictures hold floats, so one scene pixel that is not a finite number is spread by every
// blur and ends as a black disc made of blocks (black spots on AMD graphics
// cards, issue 693). A color that is infinite or not a number is therefore read as black here: the glow of that one
// pixel is missing, the rest of the picture stays as it is.

#include <iterator>
#include <vector>

#include "shader_recompiler/info.h"
#include "shader_recompiler/ir/basic_block.h"
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/passes/ir_passes.h"
#include "shader_recompiler/ir/program.h"

namespace Shader::Optimization {

namespace {
constexpr u64 GlowInputShader = 0x1e8e11d0; // the same program in all three games
constexpr u32 ExponentMask = 0x7f800000;    // all bits set: infinite or not a number
} // namespace

bool GlowInput(u64 pgm_hash) {
    return pgm_hash == GlowInputShader;
}

void GlowInputPass(IR::Program& program) {
    if (!GlowInput(program.info.pgm_hash)) {
        return;
    }
    for (IR::Block* const block : program.blocks) {
        for (IR::Inst& inst : block->Instructions()) {
            if (inst.GetOpcode() != IR::Opcode::CompositeExtractF32x4) {
                continue;
            }
            const IR::Inst* const sample = inst.Arg(0).TryInst();
            if (!sample || sample->GetOpcode() != IR::Opcode::ImageSampleExplicitLod) {
                continue;
            }
            const std::vector<IR::Use> uses(inst.Uses().begin(), inst.Uses().end());
            IR::IREmitter ir{*block, std::next(IR::Block::InstructionList::s_iterator_to(inst))};
            const IR::F32 color{&inst};
            // Compared as bits, so that no driver's float rules matter.
            const IR::U32 exponent{ir.BitwiseAnd(ir.BitCast<IR::U32>(color), ir.Imm32(ExponentMask))};
            const IR::F32 finite{ir.Select(ir.INotEqual(exponent, ir.Imm32(ExponentMask)), color,
                                           ir.Imm32(0.0f))};
            for (const IR::Use& use : uses) {
                use.user->SetArg(use.operand, finite);
            }
        }
    }
}

} // namespace Shader::Optimization
