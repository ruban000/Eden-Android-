// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <vector>

#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/frontend/ir/modifiers.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/frontend/ir/value.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/shader_info.h"

// Pitch linear textures can be taller than the host image size limit. The texture cache stores
// them as an array image of two layers, layer 0 holding the top half of the rows and layer 1 the
// bottom half (see VideoCommon::ImageInfo::is_split_linear). Pitch linear textures have a single
// guest layer, so the layer coordinate of the shader is free to address the halves. This pass
// remaps the coordinates of 2D array texture accesses when the bound texture is flagged as split
// at draw time.

namespace Shader::Optimization {
namespace {
constexpr u32 NUM_SPLIT_LAYERS = 2;

using Components = std::array<IR::Value, 4>;

size_t Decompose(IR::IREmitter& ir, const IR::Value& composite, Components& components) {
    size_t num_components{};
    switch (composite.Type()) {
    case IR::Type::F32x2:
    case IR::Type::U32x2:
        num_components = 2;
        break;
    case IR::Type::F32x3:
    case IR::Type::U32x3:
        num_components = 3;
        break;
    case IR::Type::F32x4:
    case IR::Type::U32x4:
        num_components = 4;
        break;
    default:
        throw LogicError("Unexpected texture coordinate type {}", composite.Type());
    }
    for (size_t i = 0; i < num_components; ++i) {
        components[i] = ir.CompositeExtract(composite, i);
    }
    return num_components;
}

IR::Value Compose(IR::IREmitter& ir, const Components& components, size_t num_components) {
    switch (num_components) {
    case 2:
        return ir.CompositeConstruct(components[0], components[1]);
    case 3:
        return ir.CompositeConstruct(components[0], components[1], components[2]);
    case 4:
        return ir.CompositeConstruct(components[0], components[1], components[2], components[3]);
    default:
        throw LogicError("Invalid number of components {}", num_components);
    }
}

IR::U1 IsSplit(IR::IREmitter& ir, const IR::Inst& inst) {
    const auto info{inst.Flags<IR::TextureInstInfo>()};
    return ir.IsTextureSplit(ir.Imm32(info.descriptor_index));
}

/// Normalized coordinates: layer = clamp(floor(2v), 0, 1), v' = 2v - layer
void PatchNormalized(IR::Block& block, IR::Inst& inst, bool has_layer) {
    IR::IREmitter ir{block, IR::Block::InstructionList::s_iterator_to(inst)};
    const IR::U1 is_split{IsSplit(ir, inst)};
    Components coords;
    const size_t num_coords{Decompose(ir, inst.Arg(1), coords)};
    const IR::F32 v{coords[1]};
    const IR::F32 scaled_v{ir.FPMul(v, ir.Imm32(static_cast<f32>(NUM_SPLIT_LAYERS)))};
    const IR::F32 layer{ir.FPClamp(ir.FPFloor(scaled_v), ir.Imm32(0.0f),
                                   ir.Imm32(static_cast<f32>(NUM_SPLIT_LAYERS - 1)))};
    coords[1] = ir.Select(is_split, ir.FPAdd(scaled_v, ir.FPNeg(layer)), v);
    if (has_layer) {
        coords[2] = ir.Select(is_split, layer, IR::F32{coords[2]});
    }
    inst.SetArg(1, Compose(ir, coords, num_coords));
}

void PatchGradient(IR::Block& block, IR::Inst& inst) {
    const auto info{inst.Flags<IR::TextureInstInfo>()};
    if (info.num_derivatives == 2) {
        // Derivatives are packed as (dudx, dudy, dvdx, dvdy); v is scaled by the layer count
        IR::IREmitter ir{block, IR::Block::InstructionList::s_iterator_to(inst)};
        const IR::U1 is_split{IsSplit(ir, inst)};
        Components derivatives;
        const size_t num_derivatives{Decompose(ir, inst.Arg(2), derivatives)};
        const IR::F32 factor{ir.Imm32(static_cast<f32>(NUM_SPLIT_LAYERS))};
        for (size_t i = 2; i < 4; ++i) {
            const IR::F32 derivative{derivatives[i]};
            derivatives[i] = ir.Select(is_split, ir.FPMul(derivative, factor), derivative);
        }
        inst.SetArg(2, Compose(ir, derivatives, num_derivatives));
    }
    PatchNormalized(block, inst, true);
}

/// Integer coordinates: rows past the first layer are read from the second one
void PatchFetch(IR::Block& block, IR::Inst& inst) {
    IR::IREmitter ir{block, IR::Block::InstructionList::s_iterator_to(inst)};
    const IR::U1 is_split{IsSplit(ir, inst)};
    const auto info{inst.Flags<IR::TextureInstInfo>()};
    const IR::Value dimensions{
        ir.ImageQueryDimension(inst.Arg(0), ir.Imm32(0), ir.Imm1(true), info)};
    const IR::U32 layer_height{ir.CompositeExtract(dimensions, 1)};
    Components coords;
    const size_t num_coords{Decompose(ir, inst.Arg(1), coords)};
    const IR::U32 y{coords[1]};
    const IR::U1 is_bottom{ir.LogicalAnd(is_split, ir.IGreaterThanEqual(y, layer_height, false))};
    coords[1] = ir.Select(is_bottom, ir.ISub(y, layer_height), y);
    coords[2] =
        ir.Select(is_split, IR::U32{ir.Select(is_bottom, ir.Imm32(1), ir.Imm32(0))},
                  IR::U32{coords[2]});
    inst.SetArg(1, Compose(ir, coords, num_coords));
}

/// Report the guest size: twice the rows and a single layer
void PatchQueryDimensions(IR::Block& block, IR::Inst& inst) {
    const auto it{IR::Block::InstructionList::s_iterator_to(inst)};
    IR::IREmitter ir{block, it};
    const IR::U1 is_split{IsSplit(ir, inst)};
    const IR::Value new_inst{&*block.PrependNewInst(it, inst)};
    const IR::U32 height{ir.CompositeExtract(new_inst, 1)};
    const IR::U32 layers{ir.CompositeExtract(new_inst, 2)};
    const IR::U32 split_height{ir.IMul(height, ir.Imm32(NUM_SPLIT_LAYERS))};
    const IR::Value replacement{ir.CompositeConstruct(
        ir.CompositeExtract(new_inst, 0), ir.Select(is_split, split_height, height),
        ir.Select(is_split, ir.Imm32(1), layers), ir.CompositeExtract(new_inst, 3))};
    inst.ReplaceUsesWith(replacement);
}

bool IsSplittable(const IR::Inst& inst) {
    switch (inst.GetOpcode()) {
    case IR::Opcode::ImageSampleImplicitLod:
    case IR::Opcode::ImageSampleExplicitLod:
    case IR::Opcode::ImageSampleDrefImplicitLod:
    case IR::Opcode::ImageSampleDrefExplicitLod:
    case IR::Opcode::ImageGather:
    case IR::Opcode::ImageGatherDref:
    case IR::Opcode::ImageGradient:
    case IR::Opcode::ImageQueryLod:
    case IR::Opcode::ImageFetch:
    case IR::Opcode::ImageQueryDimensions:
        break;
    default:
        return false;
    }
    // Only array textures can address the second layer
    return inst.Flags<IR::TextureInstInfo>().type == TextureType::ColorArray2D;
}

void Patch(IR::Block& block, IR::Inst& inst) {
    switch (inst.GetOpcode()) {
    case IR::Opcode::ImageSampleImplicitLod:
    case IR::Opcode::ImageSampleExplicitLod:
    case IR::Opcode::ImageSampleDrefImplicitLod:
    case IR::Opcode::ImageSampleDrefExplicitLod:
    case IR::Opcode::ImageGather:
    case IR::Opcode::ImageGatherDref:
        PatchNormalized(block, inst, true);
        break;
    case IR::Opcode::ImageQueryLod:
        // The layer is not part of level of detail queries
        PatchNormalized(block, inst, false);
        break;
    case IR::Opcode::ImageGradient:
        PatchGradient(block, inst);
        break;
    case IR::Opcode::ImageFetch:
        PatchFetch(block, inst);
        break;
    case IR::Opcode::ImageQueryDimensions:
        PatchQueryDimensions(block, inst);
        break;
    default:
        break;
    }
}
} // Anonymous namespace

void SplitLinearTexturePass(IR::Program& program) {
    // Collect first, patching inserts texture instructions that must not be visited
    std::vector<std::pair<IR::Block*, IR::Inst*>> to_patch;
    for (IR::Block* const block : program.post_order_blocks) {
        for (IR::Inst& inst : block->Instructions()) {
            if (IsSplittable(inst)) {
                to_patch.emplace_back(block, &inst);
            }
        }
    }
    for (const auto& [block, inst] : to_patch) {
        Patch(*block, *inst);
    }
}

} // namespace Shader::Optimization
