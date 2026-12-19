/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#pragma once
#ifndef NANOEM_EMAPP_INTERNAL_SKINNINGMORPHDATA_H_
#define NANOEM_EMAPP_INTERNAL_SKINNINGMORPHDATA_H_

#include "emapp/Forward.h"

namespace nanoem {
namespace internal {

/* Each vertex owns [offsets[i], offsets[i + 1]). Keep entries in PMX order
 * so overlapping morphs accumulate in the same order as CPU skinning. */
struct SkinningMorphData {
    struct Delta {
        nanoem_f32_t m_value[4];
        nanoem_u32_t m_weightIndex; /* one-based, as in the weight buffer */
        nanoem_u32_t m_channel; /* 0 = position, 1 = UV, 2..5 = additional UV */
    };
    typedef tinystl::vector<Delta, TinySTLAllocator> DeltaList;

    explicit SkinningMorphData(const nanoem_model_t *model)
    {
        nanoem_rsize_t numVertices;
        nanoemModelGetAllVertexObjects(model, &numVertices);
        m_offsets.resize(numVertices + 1, 0);
        visit(model, [this](nanoem_rsize_t index, const nanoem_f32_t *, nanoem_u32_t, nanoem_u32_t) {
            ++m_offsets[index + 1];
        });
        for (nanoem_rsize_t i = 0; i < numVertices; ++i) {
            m_offsets[i + 1] += m_offsets[i];
        }
        if (m_offsets.back() > 0) {
            m_deltas.resize(m_offsets.back());
            VertexIndexList cursor(m_offsets);
            visit(model, [this, &cursor](nanoem_rsize_t index, const nanoem_f32_t *value, nanoem_u32_t weightIndex,
                             nanoem_u32_t channel) {
                Delta &delta = m_deltas[cursor[index]++];
                delta.m_value[0] = value[0];
                delta.m_value[1] = value[1];
                delta.m_value[2] = value[2];
                delta.m_value[3] = channel == 0 ? 0 : value[3];
                delta.m_weightIndex = weightIndex;
                delta.m_channel = channel;
            });
        }
    }

    VertexIndexList m_offsets;
    DeltaList m_deltas;

private:
    template <typename T>
    void visit(const nanoem_model_t *model, const T &callback) const
    {
        nanoem_rsize_t numMorphs, numItems;
        nanoem_model_morph_t *const *morphs = nanoemModelGetAllMorphObjects(model, &numMorphs);
        for (nanoem_rsize_t i = 0; i < numMorphs; ++i) {
            const nanoem_model_morph_t *morph = morphs[i];
            const nanoem_model_morph_type_t type = nanoemModelMorphGetType(morph);
            const nanoem_u32_t weightIndex = static_cast<nanoem_u32_t>(i + 1);
            if (type == NANOEM_MODEL_MORPH_TYPE_VERTEX) {
                nanoem_model_morph_vertex_t *const *items = nanoemModelMorphGetAllVertexMorphObjects(morph, &numItems);
                for (nanoem_rsize_t j = 0; j < numItems; ++j) {
                    const nanoem_model_vertex_t *vertex = nanoemModelMorphVertexGetVertexObject(items[j]);
                    const int index = nanoemModelObjectGetIndex(nanoemModelVertexGetModelObject(vertex));
                    if (index >= 0 && static_cast<nanoem_rsize_t>(index) < m_offsets.size() - 1) {
                        callback(index, nanoemModelMorphVertexGetPosition(items[j]), weightIndex, 0);
                    }
                }
            }
            else if (type >= NANOEM_MODEL_MORPH_TYPE_TEXTURE && type <= NANOEM_MODEL_MORPH_TYPE_UVA4) {
                const nanoem_u32_t channel = type - NANOEM_MODEL_MORPH_TYPE_TEXTURE + 1;
                nanoem_model_morph_uv_t *const *items = nanoemModelMorphGetAllUVMorphObjects(morph, &numItems);
                for (nanoem_rsize_t j = 0; j < numItems; ++j) {
                    const nanoem_model_vertex_t *vertex = nanoemModelMorphUVGetVertexObject(items[j]);
                    const int index = nanoemModelObjectGetIndex(nanoemModelVertexGetModelObject(vertex));
                    if (index >= 0 && static_cast<nanoem_rsize_t>(index) < m_offsets.size() - 1) {
                        callback(index, nanoemModelMorphUVGetPosition(items[j]), weightIndex, channel);
                    }
                }
            }
        }
    }
};

} /* namespace internal */
} /* namespace nanoem */

#endif /* NANOEM_EMAPP_INTERNAL_SKINNINGMORPHDATA_H_ */
