/*
  Copyright (c) 2015-2023 hkrn All rights reserved

  This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
*/

#include "emapp/effect/RenderTargetDepthStencilImageContainer.h"

#include "emapp/Effect.h"
#include "emapp/StringUtils.h"
#include "emapp/effect/RenderTargetColorImageContainer.h"
#include "emapp/private/CommonInclude.h"

#include "bx/hash.h"

namespace nanoem {
namespace effect {
RenderTargetDepthStencilImageContainer::RenderTargetDepthStencilImageContainer(const String &name)
    : m_name(name)
    , m_scaleFactor(0)
    , m_dirty(false)
{
    Inline::clearZeroMemory(m_depthStencilImageDescription);
}

RenderTargetDepthStencilImageContainer::RenderTargetDepthStencilImageContainer(
    const RenderTargetDepthStencilImageContainer &value)
    : m_name(value.m_name)
    , m_allDepthStencilImages(value.m_allDepthStencilImages)
    , m_scaleFactor(value.m_scaleFactor)
    , m_depthStencilImageDescription(value.m_depthStencilImageDescription)
    , m_dirty(false)
{
}

sg_image
RenderTargetDepthStencilImageContainer::findImage(const Effect *effect, const sg_image_desc &colorImageDescription)
{
    bx::HashMurmur2A hash;
    hash.begin(0);
    hash.add(colorImageDescription.width);
    hash.add(colorImageDescription.height);
    hash.add(colorImageDescription.sample_count);
    nanoem_u32_t key = hash.end();
    DepthStencilImageMap::const_iterator it = m_allDepthStencilImages.find(key);
    sg_image image;
    if (it != m_allDepthStencilImages.end()) {
        image = it->second;
    }
    else {
        char label[Inline::kMarkerStringLength];
        sg_image_desc depthStencilImageDescription(colorImageDescription);
        if (depthStencilImageDescription.pixel_format != SG_PIXELFORMAT_DEPTH) {
            depthStencilImageDescription.pixel_format = SG_PIXELFORMAT_DEPTH_STENCIL;
        }
        depthStencilImageDescription.num_mipmaps = 1;
        if (Inline::isDebugLabelEnabled()) {
            StringUtils::format(label, sizeof(label), "Effects/%s/%s/DepthStencilImages/%d", effect->nameConstString(),
                m_name.c_str(), Inline::saturateInt32(m_allDepthStencilImages.size()));
            depthStencilImageDescription.label = label;
        }
        else {
            *label = 0;
        }
        image = sg::make_image(&depthStencilImageDescription);
        if (!sg::is_valid(image) || sg::query_image_state(image) != SG_RESOURCESTATE_VALID) {
            if (sg::is_valid(image)) {
                sg::destroy_image(image);
            }
            return sg_image { SG_INVALID_ID };
        }
        /* Track via Effect label map so residual handles are freed on Effect::destroy. */
        const_cast<Effect *>(effect)->setImageLabel(image, label[0] ? label : m_name.c_str());
        m_allDepthStencilImages.insert(tinystl::make_pair(key, image));
    }
    return image;
}

void
RenderTargetDepthStencilImageContainer::configure(const Vector2UI16 &size, const Vector2 &scaleFactor,
    int numMipLevels, int sampleCount, sg_pixel_format format)
{
    RenderTargetColorImageContainer::setDescription(
        size, numMipLevels, sampleCount, format, m_depthStencilImageDescription);
    // Allocate only when a pass binds this target, at the actual attachment size.
    m_scaleFactor = scaleFactor;
}

void
RenderTargetDepthStencilImageContainer::resizeWithScale(const Vector2UI16 &size, int maxImageSize)
{
    if (m_scaleFactor.x > 0 && m_scaleFactor.y > 0) {
        Vector2SI32 newSize(Vector2(size) * m_scaleFactor);
        const nanoem_f32_t currentMaxSize = nanoem_f32_t(glm::max(newSize.x, newSize.y));
        const nanoem_f32_t ratio = maxImageSize > 0 && currentMaxSize > maxImageSize ?
            nanoem_f32_t(maxImageSize) / currentMaxSize :
            1.0f;
        newSize.x = Inline::saturateInt32(glm::max(Inline::roundInt32(newSize.x * ratio), nanoem_u32_t(1)));
        newSize.y = Inline::saturateInt32(glm::max(Inline::roundInt32(newSize.y * ratio), nanoem_u32_t(1)));
        if (newSize.x != m_depthStencilImageDescription.width || newSize.y != m_depthStencilImageDescription.height) {
            m_depthStencilImageDescription.width = newSize.x;
            m_depthStencilImageDescription.height = newSize.y;
            m_dirty = true;
        }
    }
}

void
RenderTargetDepthStencilImageContainer::setSampleCount(int value)
{
    if (m_depthStencilImageDescription.sample_count != value) {
        m_depthStencilImageDescription.sample_count = value;
        m_dirty = true;
    }
}

void
RenderTargetDepthStencilImageContainer::invalidate(Effect *effect)
{
    if (m_dirty) {
        destroy(effect);
        m_dirty = false;
    }
}

void
RenderTargetDepthStencilImageContainer::setImageDescription(const sg_image_desc &value)
{
    m_depthStencilImageDescription = value;
    if (m_depthStencilImageDescription.num_mipmaps == 1) {
        RenderState::normalizeMinFilter(m_depthStencilImageDescription.min_filter);
    }
    m_dirty = true;
}

void
RenderTargetDepthStencilImageContainer::destroy(Effect *effect) NANOEM_DECL_NOEXCEPT
{
    SG_PUSH_GROUPF("effect::RenderDepthImageContainer::destroy(name=%s)", m_name.c_str());
    for (DepthStencilImageMap::const_iterator it = m_allDepthStencilImages.begin(), end = m_allDepthStencilImages.end();
         it != end; ++it) {
        effect->removeImageLabel(it->second);
        sg::destroy_image(it->second);
    }
    m_allDepthStencilImages.clear();
    SG_POP_GROUP();
}

const char *
RenderTargetDepthStencilImageContainer::nameConstString() const NANOEM_DECL_NOEXCEPT
{
    return m_name.c_str();
}

const sg_image_desc &
RenderTargetDepthStencilImageContainer::depthStencilImageDescription() const NANOEM_DECL_NOEXCEPT
{
    return m_depthStencilImageDescription;
}

} /* namespace effect */
} /* namespace nanoem */
