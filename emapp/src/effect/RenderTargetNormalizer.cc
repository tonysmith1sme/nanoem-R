/*
  Copyright (c) 2015-2023 hkrn All rights reserved

  This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
*/

#include "emapp/effect/RenderTargetNormalizer.h"

#include "emapp/Effect.h"
#include "emapp/Project.h"
#include "emapp/StringUtils.h"
#include "emapp/internal/BlitPass.h"
#include "emapp/private/CommonInclude.h"

namespace nanoem {
namespace effect {

RenderTargetNormalizer::RenderTargetNormalizer(Effect *effect)
    : m_effect(effect)
    , m_width(0)
    , m_height(0)
{
    m_origin.first.id = m_scratch.first.id = m_readPass.first.id = m_writePass.first.id = SG_INVALID_ID;
}

bool
RenderTargetNormalizer::create(sg_image origin, const sg_image_desc &desc, int width, int height, int samples)
{
    m_width = width;
    m_height = height;
    StringUtils::format(m_label, "Effects/%s/Intermediate/%u/%dx%d/%d", m_effect->nameConstString(), origin.id,
        width, height, samples);
    const char *label = m_label.c_str();
    m_origin.first = origin;
    m_origin.second = m_scratch.second = m_readPass.second = m_writePass.second = label;
    m_originFormat.setColorPixelFormat(desc.pixel_format, 0);
    m_originFormat.setNumSamples(desc.sample_count);
    m_originFormat.setDepthPixelFormat(SG_PIXELFORMAT_NONE);
    m_scratchFormat = m_originFormat;
    m_scratchFormat.setNumSamples(samples);
    sg_image_desc image = {};
    image.width = width;
    image.height = height;
    image.pixel_format = desc.pixel_format;
    image.render_target = true;
    image.sample_count = samples;
    image.min_filter = image.mag_filter = SG_FILTER_NEAREST;
    image.wrap_u = image.wrap_v = SG_WRAP_CLAMP_TO_EDGE;
    image.label = Inline::isDebugLabelEnabled() ? label : nullptr;
    m_scratch.first = sg::make_image(&image);
    if (sg::query_image_state(m_scratch.first) != SG_RESOURCESTATE_VALID) {
        return false;
    }
    m_effect->setImageLabel(m_scratch.first, label);
    sg_pass_desc pass = {};
    pass.label = image.label;
    pass.color_attachments[0].image = m_scratch.first;
    m_readPass.first = sg::make_pass(&pass);
    pass.color_attachments[0].image = origin;
    m_writePass.first = sg::make_pass(&pass);
    if (sg::query_pass_state(m_readPass.first) != SG_RESOURCESTATE_VALID ||
        sg::query_pass_state(m_writePass.first) != SG_RESOURCESTATE_VALID) {
        return false;
    }
    return true;
}

void
RenderTargetNormalizer::destroy()
{
    if (sg::is_valid(m_readPass.first)) {
        sg::destroy_pass(m_readPass.first);
    }
    if (sg::is_valid(m_writePass.first)) {
        sg::destroy_pass(m_writePass.first);
    }
    if (sg::is_valid(m_scratch.first)) {
        m_effect->removeImageLabel(m_scratch.first);
        sg::destroy_image(m_scratch.first);
    }
    m_readPass.first.id = m_writePass.first.id = m_scratch.first.id = SG_INVALID_ID;
}

bool
RenderTargetNormalizer::matches(sg_image origin, int width, int height, int samples) const
{
    return origin.id == m_origin.first.id && width == m_width && height == m_height &&
        samples == m_scratchFormat.numSamples();
}

sg_image
RenderTargetNormalizer::image() const
{
    return m_scratch.first;
}

void
RenderTargetNormalizer::read()
{
    Project *project = m_effect->project();
    project->sharedImageBlitter()->blit(
        project->sharedSerialDrawQueue(), m_readPass, m_origin, Vector4(0, 0, 1, 1), m_scratchFormat);
}

void
RenderTargetNormalizer::write()
{
    Project *project = m_effect->project();
    project->sharedImageBlitter()->blit(
        project->sharedSerialDrawQueue(), m_writePass, m_scratch, Vector4(0, 0, 1, 1), m_originFormat);
}

RenderTargetPlan::RenderTargetPlan()
    : m_width(0)
    , m_height(0)
{
    m_handle.id = SG_INVALID_ID;
    Inline::clearZeroMemory(m_copies);
}

bool
RenderTargetPlan::samples(const sg_bindings &bindings, sg_image target)
{
    if (target.id != SG_INVALID_ID) {
        for (int i = 0; i < SG_MAX_SHADERSTAGE_IMAGES; i++) {
            if (bindings.vs_images[i].id == target.id || bindings.fs_images[i].id == target.id) {
                return true;
            }
        }
    }
    return false;
}

bool
RenderTargetPlan::needsIntermediate(const sg_bindings &bindings, sg_image target, const sg_image_desc &desc,
    int width, int height, int samples)
{
    /* Independent blending says nothing about texture feedback. Sokol
     * accepts distinct color formats, but requires identical extents and MSAA. */
    return RenderTargetPlan::samples(bindings, target) || desc.width != width || desc.height != height ||
        (desc.sample_count > 0 ? desc.sample_count : 1) != samples;
}

void
RenderTargetPlan::configure(sg_pipeline_desc &pipeline) const
{
    pipeline.color_count = m_format.numColorAttachments();
    for (int i = 0; i < pipeline.color_count; i++) {
        pipeline.colors[i].pixel_format = m_format.colorPixelFormat(i);
        if (i > 0) {
            // D3D9 has one blend equation for all targets, but independent
            // COLORWRITEENABLE[0..3] masks. Only copy the blend equation.
            pipeline.colors[i].blend = pipeline.colors[0].blend;
        }
    }
    pipeline.depth.pixel_format = m_format.depthPixelFormat();
    pipeline.sample_count = m_format.numSamples();
}

void
RenderTargetPlan::read() const
{
    for (int i = 0; i < SG_MAX_COLOR_ATTACHMENTS; i++) {
        if (m_copies[i]) {
            m_copies[i]->read();
        }
    }
}

void
RenderTargetPlan::write() const
{
    for (int i = 0; i < SG_MAX_COLOR_ATTACHMENTS; i++) {
        if (m_copies[i]) {
            m_copies[i]->write();
        }
    }
}

} /* namespace effect */
} /* namespace nanoem */
