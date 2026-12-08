// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <bit>
#include <cstdio>
#include <unordered_set>
#include <vector>
#include "common/logging/classes.h"
#include "shader_recompiler/frontend/control_flow_graph.h"
#include "shader_recompiler/frontend/decode.h"
#include "shader_recompiler/frontend/structured_control_flow.h"
#include "shader_recompiler/frontend/translate/translate.h"
#include "shader_recompiler/ir/passes/ir_passes.h"
#include "shader_recompiler/ir/post_order.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/recompiler.h"
#include "gow3_movie.h"

namespace Shader {

IR::BlockList GenerateBlocks(const IR::AbstractSyntaxList& syntax_list) {
    size_t num_syntax_blocks{};
    for (const auto& [_, type] : syntax_list) {
        if (type == IR::AbstractSyntaxNode::Type::Block) {
            ++num_syntax_blocks;
        }
    }
    IR::BlockList blocks{};
    blocks.reserve(num_syntax_blocks);
    for (const auto& [data, type] : syntax_list) {
        if (type == IR::AbstractSyntaxNode::Type::Block) {
            blocks.push_back(data.block);
        }
    }
    return blocks;
}

void EmitControlFlowGraph(IR::Program& program, Pools& pools, Gcn::CFG& cfg,
                          RuntimeInfo& runtime_info, const Profile& profile) {
    Gcn::Translator translator{program.info, runtime_info, profile};
    for (auto& block : cfg) {
        const u32 start = block.begin_index;
        const u32 size = block.end_index - start + 1;
        auto* ir_block = pools.block_pool.Create(pools.inst_pool);
        ir_block->cfg_block = &block;
        block.ir_block = ir_block;
        translator.Translate(ir_block, block.begin, block.cond,
                             std::span{program.ins_list}.subspan(start, size));
        program.blocks.push_back(ir_block);
    }
    translator.EmitPrologue(program.blocks.front());
    ASSERT_MSG(!program.info.translation_failed, "Shader translation has failed");
    for (auto& block : cfg) {
        auto* ir_block = block.ir_block;
        if (block.branch_true) {
            auto* true_block = block.branch_true->ir_block;
            ir_block->AddBranch(true_block);
        }
        if (block.branch_false) {
            auto* false_block = block.branch_false->ir_block;
            ir_block->AddBranch(false_block);
        }
    }
    program.post_order_blocks = Shader::IR::PostOrder(program.blocks.front());
}

// gow3 8 Dec 2026 (Uncharted 3 wall emblems, PsColorBuffer::alpha_from_image): the colour targets
// that take their alpha from an image the shader samples (alpha_from_image = its binding + 1)
// put out that sample's alpha instead of their own, so the draw blends by it. Needs the sample to
// come before every export of the target on all paths; otherwise the alpha is 1 (the draw stays
// opaque, as without this) and the log says so. Runs once the bindings are known.
static void AlphaFromImagePass(IR::Program& program, const RuntimeInfo& runtime_info) {
    if (program.info.sw_stage != SwStage::Fragment) {
        return;
    }
    for (u32 cb = 0; cb < MaxColorBuffers; ++cb) {
        const u32 from = runtime_info.hw.fs.color_buffers[cb].alpha_from_image;
        if (from == 0) {
            continue;
        }
        const auto target = IR::Attribute::RenderTarget0 + static_cast<int>(cb);
        IR::Inst* texel = nullptr;
        std::vector<IR::Inst*> exports;
        for (IR::Block* const block : program.blocks) {
            for (IR::Inst& inst : block->Instructions()) {
                const auto op = inst.GetOpcode();
                if (!texel &&
                    (op == IR::Opcode::ImageSampleImplicitLod ||
                     op == IR::Opcode::ImageSampleExplicitLod || op == IR::Opcode::ImageGradient) &&
                    inst.Arg(0).IsImmediate() && (inst.Arg(0).U32() & 0xffff) == from - 1) {
                    texel = &inst;
                }
                if (op == IR::Opcode::SetAttribute && inst.Arg(0).Attribute() == target) {
                    exports.push_back(&inst);
                }
            }
        }
        if (exports.empty()) {
            continue;
        }
        // The sample comes first on every path: its block reaches no export block when entered
        // from the start while the sample's block is left out, and in its own block it is earlier.
        bool first = texel != nullptr;
        if (first) {
            IR::Block* const home = texel->GetParent();
            std::vector<IR::Block*> stack{program.blocks.front()};
            std::unordered_set<IR::Block*> seen{program.blocks.front()};
            while (first && !stack.empty() && program.blocks.front() != home) {
                IR::Block* const block = stack.back();
                stack.pop_back();
                for (const IR::Inst* exp : exports) {
                    first &= exp->GetParent() != block;
                }
                for (IR::Block* const next : block->ImmSuccessors()) {
                    if (next != home && seen.insert(next).second) {
                        stack.push_back(next);
                    }
                }
            }
            bool past = false;
            for (const IR::Inst& inst : home->Instructions()) {
                past |= &inst == texel;
                for (const IR::Inst* exp : exports) {
                    first &= exp != &inst || past;
                }
            }
        }
        IR::Value alpha{1.0f};
        if (first) {
            auto after = IR::Block::InstructionList::s_iterator_to(*texel);
            IR::IREmitter ir{*texel->GetParent(), ++after};
            alpha = ir.CompositeExtract(IR::Value{texel}, 3);
        } else {
            std::printf("Wall emblems: fs %016llx samples the emblem after its colour export, drawn "
                        "opaque\n",
                        static_cast<unsigned long long>(program.info.pgm_hash));
            std::fflush(stdout);
        }
        bool has_alpha = false;
        for (IR::Inst* exp : exports) {
            if (exp->Arg(2).IsImmediate() && exp->Arg(2).U32() == 3) {
                exp->SetArg(1, alpha);
                has_alpha = true;
            }
        }
        if (!has_alpha) {
            auto after = IR::Block::InstructionList::s_iterator_to(*exports.back());
            IR::IREmitter ir{*exports.back()->GetParent(), ++after};
            ir.SetAttribute(target, IR::F32{alpha}, 3);
        }
    }
}

IR::Program TranslateProgram(const std::span<const u32>& code, Pools& pools, Info& info,
                             RuntimeInfo& runtime_info, const Profile& profile) {
    // Ensure first instruction is expected.
    constexpr u32 token_mov_vcchi = 0xBEEB03FF;
    if (code[0] != token_mov_vcchi) {
        LOG_WARNING(Render_Recompiler, "First instruction is not s_mov_b32 vcc_hi, #imm");
    }

    Gcn::GcnCodeSlice slice(code.data(), code.data() + code.size());
    Gcn::GcnDecodeContext decoder;

    // Decode and save instructions
    IR::Program program{info};
    program.ins_list.reserve(code.size());
    while (!slice.atEnd()) {
        program.ins_list.emplace_back(decoder.decodeInstruction(slice));
    }

    // Clear any previous pooled data.
    pools.ReleaseContents();

    // Create control flow graph
    Common::ObjectPool<Gcn::Block> gcn_block_pool{64};
    Gcn::CFG cfg{gcn_block_pool, program.ins_list};
    EmitControlFlowGraph(program, pools, cfg, runtime_info, profile);

    // On NVIDIA GPUs HW interpolation of clip distance values seems broken, and we need to emulate
    // it with expensive discard in PS.
    Shader::InjectClipDistanceAttributes(program, runtime_info);

    // Run optimization passes on unstructured graph
    if (!profile.support_float64) {
        Shader::Optimization::LowerFp64ToFp32(program);
    }
    Shader::Optimization::SsaRewritePass(program);
    // gow3: the movie conversion shader's 1920x1088 sampling literals at the display size the
    // movie frames are read with (gow3_movie.h; only with GOW3_MOVIE_SIZE).
    if (Gow3Movie::IsMovieShader(code.data(), code.size())) {
        for (IR::Block* const block : program.blocks) {
            for (IR::Inst& inst : block->Instructions()) {
                for (size_t arg = 0; arg < inst.NumArgs(); ++arg) {
                    const IR::Value value = inst.Arg(arg);
                    float patched;
                    if (value.IsImmediate() && value.Type() == IR::Type::F32 &&
                        Gow3Movie::MovieShaderConstant(std::bit_cast<u32>(value.F32()), patched)) {
                        inst.SetArg(arg, IR::Value{patched});
                    }
                }
            }
        }
    }
    Shader::Optimization::ConstantPropagationPass(program.post_order_blocks);
    if (info.sw_stage == SwStage::TessellationControl) {
        Shader::Optimization::TessellationPreprocess(program, runtime_info);
        Shader::Optimization::HullShaderTransform(program, runtime_info);
    } else if (info.sw_stage == SwStage::TessellationEval) {
        Shader::Optimization::TessellationPreprocess(program, runtime_info);
        Shader::Optimization::DomainShaderTransform(program, runtime_info);
    }
    Shader::Optimization::RingAccessElimination(program, runtime_info);
    Shader::Optimization::ReadLaneEliminationPass(program);
    Shader::IR::DumpProgram(program, info, "pre-res-discover.");
    auto resources = Shader::Optimization::ResourceDiscoverPass(program, profile);
    Shader::Optimization::FlattenExtendedUserdataPass(program);
    Shader::IR::DumpProgram(program, info, "pre-res-patch.");
    Shader::Optimization::ResourcePatchingPass(program.info, resources, profile);
    Shader::Optimization::LowerBufferFormatToRaw(program);
    AlphaFromImagePass(program, runtime_info);   // gow3: wall emblems
    Shader::Optimization::EffectLoopClampPass(program);
    Shader::Optimization::SharedMemorySimplifyPass(program, profile);
    Shader::Optimization::SharedMemoryToStoragePass(program, runtime_info, profile);
    Shader::Optimization::UniformBarrierPass(program, runtime_info, profile);   // gow3: Intel barriers
    Shader::Optimization::LdsBoundsPass(program, runtime_info, profile);   // gow3: LDS as the PS4 checks it
    Shader::Optimization::LowerUserClipPlanes(program, runtime_info);
    Shader::Optimization::PhiSimplificationPass(program);
    Shader::Optimization::InverseBallotEliminationPass(program);
    Shader::Optimization::LowerHardwareIntrinsics(program);
    Shader::IR::DumpProgram(program, info, "pre-lower-phi.");

    // Prepare for structurization by clearing flow graph and lowering phis
    for (auto* ir_block : program.blocks) {
        ir_block->imm_predecessors.clear();
        ir_block->imm_successors.clear();
        ir_block->ssa_state.Reset();
    }
    Shader::Optimization::LowerPhisToRegsPass(program);

    // Structurize control flow graph and create program.
    program.syntax_list = Shader::Gcn::BuildASL(pools, cfg, info);
    program.blocks = GenerateBlocks(program.syntax_list);
    program.post_order_blocks = Shader::IR::PostOrder(program.syntax_list.front().data.block);

    // Run optimization passes on structured graph
    Shader::Optimization::SsaRepairPass(program);
    Shader::Optimization::SsaRewritePass(program);
    Shader::Optimization::SharedMemoryBarrierPass(program, runtime_info, profile);
    Shader::Optimization::DeadCodeEliminationPass(program);
    Shader::Optimization::LowerWave64BallotPass(program, runtime_info, profile);
    Shader::Optimization::ConstantPropagationPass(program.post_order_blocks);
    Shader::Optimization::DeadCodeEliminationPass(program);
    if (info.sw_stage == SwStage::Fragment && profile.needs_integer_interpolation_fix) {
        Shader::Optimization::InterpolatedIntegerPass(program);
    }
    Shader::Optimization::CollectShaderInfoPass(program, profile);
    Shader::IR::DumpProgram(program, info);

    return program;
}

} // namespace Shader
