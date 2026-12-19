/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/effect/TextureUtils.h"

#include "glm/gtc/packing.hpp"
#include <cmath>
#include <cstring>
#include <utility>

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

bool
TextureUtils::expandTextureValues(sg_pixel_format format, ByteArray &storage) NANOEM_DECL_NOEXCEPT
{
    // D3D11 maps packed texels. Expand backwards so the source and destination
    // can share one buffer, including when there are fewer than four channels.
    if (storage.size() % sizeof(Vector4) != 0) {
        return false;
    }
    size_t channels = 0;
    switch (format) {
    case SG_PIXELFORMAT_RGBA32F:
        return true;
    case SG_PIXELFORMAT_R8:
    case SG_PIXELFORMAT_R16:
    case SG_PIXELFORMAT_R16F:
    case SG_PIXELFORMAT_R32F:
        channels = 1;
        break;
    case SG_PIXELFORMAT_RG8:
    case SG_PIXELFORMAT_RG16:
    case SG_PIXELFORMAT_RG16F:
    case SG_PIXELFORMAT_RG32F:
        channels = 2;
        break;
    case SG_PIXELFORMAT_RGBA8:
    case SG_PIXELFORMAT_BGRA8:
    case SG_PIXELFORMAT_SRGB8A8:
    case SG_PIXELFORMAT_RGBA16:
    case SG_PIXELFORMAT_RGBA16F:
    case SG_PIXELFORMAT_RGB10A2:
        channels = 4;
        break;
    default:
        return false;
    }
    const bool half = format == SG_PIXELFORMAT_R16F || format == SG_PIXELFORMAT_RG16F ||
        format == SG_PIXELFORMAT_RGBA16F;
    const bool unorm16 = format == SG_PIXELFORMAT_R16 || format == SG_PIXELFORMAT_RG16 ||
        format == SG_PIXELFORMAT_RGBA16;
    for (size_t n = storage.size() / sizeof(Vector4); n > 0; --n) {
        const size_t i = n - 1;
        Vector4 v(0, 0, 0, 1);
        if (format == SG_PIXELFORMAT_R32F || format == SG_PIXELFORMAT_RG32F) {
            memcpy(&v.x, storage.data() + i * channels * sizeof(float), channels * sizeof(float));
        }
        else if (format == SG_PIXELFORMAT_RGB10A2) {
            nanoem_u32_t bits;
            memcpy(&bits, storage.data() + i * sizeof(bits), sizeof(bits));
            v = Vector4(bits & 1023, (bits >> 10) & 1023, (bits >> 20) & 1023, bits >> 30) /
                Vector4(1023, 1023, 1023, 3);
        }
        else if (half || unorm16) {
            for (size_t c = 0; c < channels; ++c) {
                nanoem_u16_t bits;
                memcpy(&bits, storage.data() + (i * channels + c) * sizeof(bits), sizeof(bits));
                v[int(c)] = half ? glm::unpackHalf1x16(bits) : bits / 65535.0f;
            }
        }
        else {
            for (size_t c = 0; c < channels; ++c) {
                float value = storage[i * channels + c] / 255.0f;
                if (format == SG_PIXELFORMAT_SRGB8A8 && c < 3) {
                    value = value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
                }
                v[int(c)] = value;
            }
            if (format == SG_PIXELFORMAT_BGRA8) {
                std::swap(v.x, v.z);
            }
        }
        memcpy(storage.data() + i * sizeof(v), &v, sizeof(v));
    }
    return true;
}

} /* namespace effect */
} /* namespace nanoem */
