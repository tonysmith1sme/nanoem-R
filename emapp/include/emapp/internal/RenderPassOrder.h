/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#pragma once
#ifndef NANOEM_EMAPP_INTERNAL_RENDERPASSORDER_H_
#define NANOEM_EMAPP_INTERNAL_RENDERPASSORDER_H_

#include "emapp/Forward.h"

namespace nanoem {
namespace internal {

// An offscreen owner clears its primary target. Object techniques can attach additional
// buffers later, including a second MRT set whose first slot is a different texture.
struct OffscreenColorWrites {
    void
    reset()
    {
        m_images.clear();
    }

    void
    recordClear(const sg_pass_desc &desc, const sg_pass_action &action)
    {
        for (int i = 0; i < SG_MAX_COLOR_ATTACHMENTS; ++i) {
            const nanoem_u32_t id = desc.color_attachments[i].image.id;
            if (id && action.colors[i].action == SG_ACTION_CLEAR) {
                m_images.insert(id);
            }
        }
    }

    void
    prepareDraw(const sg_pass_desc &desc, sg_pass_action &action)
    {
        const bool multiple = desc.color_attachments[1].image.id != SG_INVALID_ID;
        for (int i = 0; i < SG_MAX_COLOR_ATTACHMENTS; ++i) {
            const nanoem_u32_t id = desc.color_attachments[i].image.id;
            if (id && m_images.insert(id).second && multiple && action.colors[i].action == SG_ACTION_LOAD) {
                action.colors[i] = sg_color_attachment_action();
                action.colors[i].action = SG_ACTION_CLEAR;
            }
        }
    }

    tinystl::unordered_set<nanoem_u32_t, TinySTLAllocator> m_images;
};

struct RenderPassOrder {
    static bool
    preserves(sg_action action)
    {
        /* The project queue resolves unspecified actions to LOAD at submission. */
        return action == _SG_ACTION_DEFAULT || action == SG_ACTION_LOAD;
    }

    static bool
    canAppend(sg_pass previous, sg_pass next, const sg_pass_action &action)
    {
        if (previous.id != next.id || !preserves(action.depth.action) || !preserves(action.stencil.action)) {
            return false;
        }
        for (int i = 0; i < SG_MAX_COLOR_ATTACHMENTS; i++) {
            if (!preserves(action.colors[i].action)) {
                return false;
            }
        }
        return true;
    }
};

} /* namespace internal */
} /* namespace nanoem */

#endif /* NANOEM_EMAPP_INTERNAL_RENDERPASSORDER_H_ */
