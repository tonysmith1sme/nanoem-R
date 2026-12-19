/*
  Copyright (c) 2015-2023 hkrn All rights reserved

  This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
*/

#include "emapp/effect/Common.h"

#include "../protoc/effect.pb-c.h"

#include "emapp/private/CommonInclude.h"

namespace nanoem {
namespace effect {

typedef tinystl::unordered_map<uint32_t, sg_image_desc, TinySTLAllocator> SamplerIndexDescriptionMap;
/* Only needed while creating one shader. Keep the resource dimensions and
 * format independent of the sampler assigned to each shader register. */
struct PassSamplerDescriptions {
    explicit PassSamplerDescriptions(bool enabled)
        : m_enabled(enabled)
    {
    }
    void apply(sg_shader shader, nanoem_u32_t maxAnisotropy) const
    {
        for (int stage = 0; stage < SG_NUM_SHADER_STAGES; ++stage) {
            for (const auto &entry : m_stages[stage]) {
                sg_image_desc desc(entry.second);
                desc.max_anisotropy = glm::min(desc.max_anisotropy, maxAnisotropy);
                sg::set_shader_sampler(shader, static_cast<sg_shader_stage>(stage), entry.first, &desc);
            }
        }
    }
    SamplerIndexDescriptionMap m_stages[SG_NUM_SHADER_STAGES];
    bool m_enabled;
};

namespace dx9ms {
void retrieveShaderSamplers(const Fx9__Effect__Dx9ms__Pass *pass, sg_shader_stage stage,
    sg_shader_image_desc *images, ImageDescriptionMap &textures, SamplerRegisterIndexMap &registers,
    PassSamplerDescriptions &samplers);
} /* namespace dx9ms */

template <typename TPass, typename TState>
static void
convertPipeline(const TPass *passPtr, PipelineDescriptor &desc)
{
    SG_PUSH_GROUPF("effect::convertPipeline(size=%d)", passPtr->n_render_states);
    const size_t numRenderStates = passPtr->n_render_states;
    nanoem_u32_t lowerBound = 0;
    while (true) {
        nanoem_u32_t nextKey = UINT32_MAX;
        for (size_t i = 0; i < numRenderStates; i++) {
            const TState *state = passPtr->render_states[i];
            if (state->key >= lowerBound && state->key < nextKey) {
                nextKey = state->key;
            }
        }
        if (nextKey == UINT32_MAX) {
            break;
        }
        for (size_t i = 0; i < numRenderStates; i++) {
            const TState *state = passPtr->render_states[i];
            if (state->key == nextKey) {
                effect::RenderState::convertPipeline(state->key, state->value, desc);
            }
        }
        if (nextKey == UINT32_MAX) {
            break;
        }
        lowerBound = nextKey + 1;
    }
    SG_POP_GROUP();
}

template <typename TTexture, typename TSamplerState>
static void
convertImageDescription(const TTexture *texturePtr, sg_image_desc &desc)
{
    const size_t numSamplerStates = texturePtr->n_sampler_states;
    if (effect::isDX9RuntimeEffectEnabled()) {
        /* resolve from the documented D3D9 sampler defaults (POINT filtering, WRAP
           addressing, transparent black border) instead of the legacy presets */
        dx9rt::StateVector states;
        for (size_t i = 0; i < numSamplerStates; i++) {
            const TSamplerState *state = texturePtr->sampler_states[i];
            states.setSamplerState(0, state->key, state->value);
        }
        effect::applyDX9SamplerStateVector(states, 0, desc);
        return;
    }
    desc.mag_filter = desc.min_filter = SG_FILTER_LINEAR;
    desc.num_mipmaps = 1;
    desc.wrap_u = SG_WRAP_REPEAT;
    desc.wrap_v = SG_WRAP_REPEAT;
    desc.wrap_w = SG_WRAP_REPEAT;
    desc.border_color = SG_BORDERCOLOR_OPAQUE_BLACK;
    desc.max_anisotropy = 1;
    desc.min_lod = 0.0f;
    desc.max_lod = FLT_MAX;
    nanoem_u32_t lowerBound = 0;
    while (true) {
        nanoem_u32_t nextKey = UINT32_MAX;
        for (size_t i = 0; i < numSamplerStates; i++) {
            const TSamplerState *state = texturePtr->sampler_states[i];
            if (state->key >= lowerBound && state->key < nextKey) {
                nextKey = state->key;
            }
        }
        if (nextKey == UINT32_MAX) {
            break;
        }
        for (size_t i = 0; i < numSamplerStates; i++) {
            const TSamplerState *state = texturePtr->sampler_states[i];
            if (state->key == nextKey) {
                effect::RenderState::convertSamplerState(state->key, state->value, desc);
            }
        }
        if (nextKey == UINT32_MAX) {
            break;
        }
        lowerBound = nextKey + 1;
    }
}

template <typename TTexture, typename TSamplerState>
static void
registerImageSampler(const TTexture *source, sg_shader_stage stage, nanoem_u32_t slot,
    const sg_shader_image_desc &image, const String &name, ImageDescriptionMap &textures,
    SamplerRegisterIndexMap &registers, PassSamplerDescriptions &samplers)
{
    SamplerRegisterIndex &index = registers[name];
    if (index.m_indices.empty()) {
        index.m_type = FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_TEXTURE;
        index.m_name = image.name ? image.name : "";
    }
    index.m_indices.push_back(slot);
    ImageDescriptionMap::iterator it = textures.find(name);
    if (it == textures.end() || samplers.m_enabled) {
        sg_image_desc desc = {};
        convertImageDescription<TTexture, TSamplerState>(source, desc);
        desc.type = image.image_type;
        if (it == textures.end()) {
            textures.insert(tinystl::make_pair(name, desc));
        }
        else if (desc.num_mipmaps != 1 && it->second.num_mipmaps == 1) {
            // Allocate a chain if any sampler uses it. Non-mip slots clamp to LOD zero.
            it->second.num_mipmaps = desc.num_mipmaps;
            it->second.min_filter = desc.min_filter;
        }
        if (samplers.m_enabled) {
            samplers.m_stages[stage][slot] = desc;
        }
    }
}

template <typename TSymbol>
static void
countRegisterSet(TSymbol *const *symbolsPtr, size_t numSymbols, GlobalUniform::Buffer &buffer)
{
    uint32_t numBoolRegisterCount = 0, numFloat4RegisterCount = 0, numInt4RegisterCount = 0;
    for (size_t i = 0; i < numSymbols; i++) {
        const TSymbol *symbolPtr = symbolsPtr[i];
        const uint32_t size = symbolPtr->register_index + symbolPtr->register_count;
        switch (static_cast<Fx9__Effect__Dx9ms__RegisterSet>(symbolPtr->register_set)) {
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_BOOL: {
            numBoolRegisterCount = glm::max(size, numBoolRegisterCount);
            break;
        }
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_FLOAT4: {
            numFloat4RegisterCount = glm::max(size, numFloat4RegisterCount);
            break;
        }
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_INT4: {
            numInt4RegisterCount = glm::max(size, numInt4RegisterCount);
            break;
        }
        default:
            break;
        }
    }
    if (numFloat4RegisterCount > buffer.m_float4.size()) {
        buffer.m_float4.resize(numFloat4RegisterCount);
    }
}

template <typename TSymbol, typename TType>
static inline RegisterIndex
createSymbolRegisterIndex(const TSymbol *symbolPtr, TType min, TType max)
{
    RegisterIndex index;
    index.m_index = symbolPtr->register_index;
    index.m_count = symbolPtr->register_count;
    index.m_type = glm::clamp(uint32_t(symbolPtr->register_set), uint32_t(min), uint32_t(max));
    return index;
}

} /* namespace effect */
} /* namespace nanoem */
