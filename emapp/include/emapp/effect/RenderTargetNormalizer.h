/*
  Copyright (c) 2015-2023 hkrn All rights reserved

  This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
*/

#pragma once
#ifndef NANOEM_EMAPP_EFFECT_RENDERTARGETNORMALIZER_H_
#define NANOEM_EMAPP_EFFECT_RENDERTARGETNORMALIZER_H_

#include "emapp/PixelFormat.h"

namespace nanoem {

class Effect;

namespace effect {

/* A reusable, single-color intermediate. The source is owned by the effect
 * or project. Neither copy pass attaches the original depth/stencil image. */
class RenderTargetNormalizer NANOEM_DECL_SEALED : private NonCopyable {
public:
    explicit RenderTargetNormalizer(Effect *effect);
    bool create(sg_image origin, const sg_image_desc &desc, int width, int height, int samples);
    void destroy();
    bool matches(sg_image origin, int width, int height, int samples) const;
    sg_image image() const;
    void read();
    void write();

private:
    Effect *m_effect;
    sg::NamedImage m_origin;
    sg::NamedImage m_scratch;
    sg::NamedPass m_readPass;
    sg::NamedPass m_writePass;
    PixelFormat m_originFormat;
    PixelFormat m_scratchFormat;
    String m_label;
    int m_width;
    int m_height;
};

/* One logical MME Clear/Draw. Build a physical attachment set without
 * mutating the targets selected by the script. The next command sees writes
 * to the original textures, including when reusing the very same pass. */
struct RenderTargetPlan {
    RenderTargetPlan();
    static bool samples(const sg_bindings &bindings, sg_image target);
    static bool needsIntermediate(const sg_bindings &bindings, sg_image target, const sg_image_desc &desc,
        int width, int height, int samples);
    void configure(sg_pipeline_desc &pipeline) const;
    void read() const;
    void write() const;

    sg_pass m_handle;
    PixelFormat m_format;
    RenderTargetNormalizer *m_copies[SG_MAX_COLOR_ATTACHMENTS];
    int m_width;
    int m_height;
};

} /* namespace effect */
} /* namespace nanoem */

#endif /* NANOEM_EMAPP_EFFECT_RENDERTARGETNORMALIZER_H_ */
