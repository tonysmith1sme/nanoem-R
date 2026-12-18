/*
   This file is licensed under MIT license. See LICENSE.txt for details.
 */

#pragma once
#ifndef FX9NEXT_LEGACY_SHADER_H_
#define FX9NEXT_LEGACY_SHADER_H_

#include "fx9next/AST.h"
#include "fx9next/EffectIR.h"

#include <stdint.h>

namespace fx9next {

/* Per-stage bindings come from the SM2/3 constant table. FXC may allocate
 * the same parameter at different offsets in different passes or stages. */
struct LegacyStage {
    std::vector<uint32_t> spirv;
    EffectModuleIR layout;
    struct Attribute {
        uint32_t location;
        uint32_t slot;
        std::string semantic;
    };
    std::vector<Attribute> attributes;
};

bool reflectLegacyConstants(const std::vector<uint32_t> &bytecode, const EffectModuleIR &effect,
    EffectModuleIR &layout, std::string &error);
bool compileLegacyPass(const TranslationUnit &unit, const EffectModuleIR &effect, const Pass &pass,
    LegacyStage &vertex, LegacyStage &fragment, std::string &error);

} /* namespace fx9next */

#endif /* FX9NEXT_LEGACY_SHADER_H_ */
