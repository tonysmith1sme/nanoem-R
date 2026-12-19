/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/effect/TextureUtils.h"

#include <cmath>

namespace nanoem {
namespace effect {

int
TextureUtils::mipLevels(int width, int height, int requested) NANOEM_DECL_NOEXCEPT
{
    int levels = 1;
    for (int extent = glm::max(width, height); extent > 1 && levels < SG_MAX_MIPMAPS; extent >>= 1) {
        ++levels;
    }
    return requested > 0 ? glm::min(levels, requested) : levels;
}

void
TextureUtils::generateMipmaps(sg_image_desc &desc, ByteArray (&storage)[SG_MAX_MIPMAPS])
{
    // Sokol requires all subimages of an immutable texture at creation time.
    int width = desc.width, height = desc.height;
    const sg_range &base = desc.data.subimage[0][0];
    const bool srgb = desc.pixel_format == SG_PIXELFORMAT_SRGB8A8;
    if (desc.num_mipmaps <= 1 || width < 1 || height < 1 || !base.ptr ||
        base.size / 4 / size_t(width) < size_t(height) || (desc.pixel_format != SG_PIXELFORMAT_RGBA8 && !srgb) ||
        (desc.type != SG_IMAGETYPE_2D && desc.type != _SG_IMAGETYPE_DEFAULT)) {
        desc.num_mipmaps = 1;
        return;
    }
    desc.num_mipmaps = mipLevels(width, height, desc.num_mipmaps);
    for (int level = 1; level < desc.num_mipmaps; ++level) {
        const nanoem_u8_t *src = static_cast<const nanoem_u8_t *>(desc.data.subimage[0][level - 1].ptr);
        const int w = glm::max(1, width / 2), h = glm::max(1, height / 2);
        ByteArray &dest = storage[level];
        dest.resize(size_t(w) * h * 4);
        for (int y = 0; y < h; ++y) {
            const int y0 = y * height / h, y1 = (y + 1) * height / h;
            for (int x = 0; x < w; ++x) {
                // Include the last row/column of odd-sized images.
                const int x0 = x * width / w, x1 = (x + 1) * width / w;
                float sum[4] = {};
                for (int sy = y0; sy < y1; ++sy) {
                    for (int sx = x0; sx < x1; ++sx) {
                        const nanoem_u8_t *pixel = src + (size_t(sy) * width + sx) * 4;
                        for (int c = 0; c < 4; ++c) {
                            float v = pixel[c] / 255.0f;
                            if (srgb && c < 3) {
                                v = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
                            }
                            sum[c] += v;
                        }
                    }
                }
                for (int c = 0; c < 4; ++c) {
                    float v = sum[c] / float((y1 - y0) * (x1 - x0));
                    if (srgb && c < 3) {
                        v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
                    }
                    dest[(size_t(y) * w + x) * 4 + c] = nanoem_u8_t(v * 255.0f + 0.5f);
                }
            }
        }
        desc.data.subimage[0][level] = sg_range { dest.data(), dest.size() };
        width = w;
        height = h;
    }
}

} /* namespace effect */
} /* namespace nanoem */
