/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#pragma once
#ifndef NANOEM_EMAPP_EFFECT_TEXTUREUTILS_H_
#define NANOEM_EMAPP_EFFECT_TEXTUREUTILS_H_

#include "emapp/Forward.h"

namespace nanoem {
namespace effect {

struct TextureUtils {
    static int mipLevels(int width, int height, int requested) NANOEM_DECL_NOEXCEPT;
    static void generateMipmaps(sg_image_desc &desc, ByteArray (&storage)[SG_MAX_MIPMAPS]);
    static bool expandTextureValues(sg_pixel_format format, ByteArray &storage) NANOEM_DECL_NOEXCEPT;
};

} /* namespace effect */
} /* namespace nanoem */

#endif
