/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#pragma once
#ifndef NANOEM_EMAPP_INTERNAL_RENDERPASSORDER_H_
#define NANOEM_EMAPP_INTERNAL_RENDERPASSORDER_H_

#include "emapp/Forward.h"

namespace nanoem {
namespace internal {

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
