/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#ifndef NANOEM_EMAPP_INTERNAL_AAPASS_H_
#define NANOEM_EMAPP_INTERNAL_AAPASS_H_

#include "emapp/internal/BasePass.h"

namespace nanoem {
namespace internal {

/* SMAA 1x, applied after scene effects and before UI composition. */
class AAPass NANOEM_DECL_SEALED : public BasePass {
public:
    AAPass(Project *project);
    ~AAPass() NANOEM_DECL_NOEXCEPT;

    void destroy() NANOEM_DECL_NOEXCEPT;
    bool draw(sg::PassBlock::IDrawQueue *drawQueue, sg_pass dest, sg_image source, const Vector2UI16 &sourceSize,
        const PixelFormat &format);
    void downsample(sg::PassBlock::IDrawQueue *queue, sg_pass dest, sg_image source, const Vector2UI16 &size,
        const Vector2UI16 &outputSize, const PixelFormat &format);

private:
    enum Stage { kEdges, kWeights, kBlend, kDownsample };
    struct Target {
        sg_image m_image = { SG_INVALID_ID };
        sg_pass m_pass = { SG_INVALID_ID };
        void destroy();
        bool create(const Vector2UI16 &size);
    };
    bool prepare(const Vector2UI16 &size);
    void drawStage(sg::PassBlock::IDrawQueue *queue, Stage stage, sg_pass dest, sg_image source, sg_image aux,
        const Vector2UI16 &size, const PixelFormat &format, const Vector2UI16 &outputSize = Vector2UI16(0));
    void setupVertexBuffer();
    void setupShaderDescription(sg_shader_desc &desc) NANOEM_DECL_OVERRIDE;
    void setupPipelineDescription(sg_pipeline_desc &desc) NANOEM_DECL_OVERRIDE;
    const char *name() const NANOEM_DECL_NOEXCEPT_OVERRIDE;

    Target m_edges, m_weights;
    sg_image m_area = { SG_INVALID_ID }, m_search = { SG_INVALID_ID };
    Vector2UI16 m_size = Vector2UI16(0);
};

} /* namespace internal */
} /* namespace nanoem */

#endif /* NANOEM_EMAPP_INTERNAL_AAPASS_H_ */
