/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/internal/AAPass.h"

#include "emapp/Project.h"

#include "emapp/private/CommonInclude.h"

namespace nanoem {
namespace internal {
namespace {
#include "emapp/private/shaders/smaa_fs_glsl_core33.h"
#include "emapp/private/shaders/smaa_fs_glsl_es3.h"
#if defined(__APPLE__)
#include "emapp/private/shaders/smaa_fs_msl_macos.h"
#include "emapp/private/shaders/blit_vs_msl_macos.h"
#endif
#include "emapp/private/shaders/smaa_fs_spirv.h"
#if defined(_WIN32)
#include "emapp/private/shaders/smaa_ps_dxbc.h"
#include "emapp/private/shaders/blit_vs_dxbc.h"
#endif /* _WIN32 */
#include "emapp/private/shaders/blit_vs_glsl_core33.h"
#include "emapp/private/shaders/blit_vs_glsl_es3.h"
#include "emapp/private/shaders/blit_vs_spirv.h"
#include "emapp/private/shaders/smaa_area.h"
#include "emapp/private/shaders/smaa_search.h"

sg_image
createTable(const void *data, size_t length, int width, int height, sg_pixel_format format)
{
    sg_image_desc desc = {};
    desc.width = width;
    desc.height = height;
    desc.pixel_format = format;
    desc.min_filter = desc.mag_filter = SG_FILTER_LINEAR;
    desc.wrap_u = desc.wrap_v = SG_WRAP_CLAMP_TO_EDGE;
    desc.data.subimage[0][0].ptr = data;
    desc.data.subimage[0][0].size = length;
    return sg::make_image(&desc);
}
} /* namespace anonymous */

bool
AAPass::Target::create(const Vector2UI16 &size)
{
    sg_image_desc image = {};
    image.render_target = true;
    image.width = size.x;
    image.height = size.y;
    image.pixel_format = SG_PIXELFORMAT_RGBA8;
    image.sample_count = 1;
    image.min_filter = image.mag_filter = SG_FILTER_LINEAR;
    image.wrap_u = image.wrap_v = SG_WRAP_CLAMP_TO_EDGE;
    m_image = sg::make_image(&image);
    if (sg::query_image_state(m_image) != SG_RESOURCESTATE_VALID) {
        return false;
    }
    sg_pass_desc pass = {};
    pass.color_attachments[0].image = m_image;
    m_pass = sg::make_pass(&pass);
    return sg::query_pass_state(m_pass) == SG_RESOURCESTATE_VALID;
}

void
AAPass::Target::destroy()
{
    sg::destroy_pass(m_pass);
    sg::destroy_image(m_image);
    m_pass = { SG_INVALID_ID };
    m_image = { SG_INVALID_ID };
}

AAPass::AAPass(Project *project)
    : BasePass(project)
{
}

AAPass::~AAPass() NANOEM_DECL_NOEXCEPT
{
}

void
AAPass::destroy() NANOEM_DECL_NOEXCEPT
{
    m_edges.destroy();
    m_weights.destroy();
    sg::destroy_image(m_area);
    sg::destroy_image(m_search);
    m_area = m_search = { SG_INVALID_ID };
    m_size = Vector2UI16(0);
    BasePass::destroy();
}

bool
AAPass::prepare(const Vector2UI16 &size)
{
    if (size != m_size) {
        m_edges.destroy();
        m_weights.destroy();
        m_size = size;
        if (!m_edges.create(size) || !m_weights.create(size)) {
            m_edges.destroy();
            m_weights.destroy();
            return false;
        }
        if (!sg::is_valid(m_area)) {
            m_area = createTable(g_nanoem_smaa_area_data, g_nanoem_smaa_area_size, 160, 80, SG_PIXELFORMAT_RG8);
            m_search = createTable(g_nanoem_smaa_search_data, g_nanoem_smaa_search_size, 64, 16, SG_PIXELFORMAT_R8);
        }
    }
    return sg::is_valid(m_weights.m_pass) && sg::query_image_state(m_area) == SG_RESOURCESTATE_VALID &&
        sg::query_image_state(m_search) == SG_RESOURCESTATE_VALID;
}

bool
AAPass::draw(sg::PassBlock::IDrawQueue *queue, sg_pass dest, sg_image source, const Vector2UI16 &size,
    const PixelFormat &format)
{
    if (!prepare(size)) {
        return false;
    }
    PixelFormat intermediate;
    intermediate.setNumColorAttachemnts(1);
    intermediate.setColorPixelFormat(SG_PIXELFORMAT_RGBA8, 0);
    intermediate.setDepthPixelFormat(SG_PIXELFORMAT_NONE);
    intermediate.setNumSamples(1);
    drawStage(queue, kEdges, m_edges.m_pass, source, m_area, size, intermediate);
    drawStage(queue, kWeights, m_weights.m_pass, m_edges.m_image, m_area, size, intermediate);
    drawStage(queue, kBlend, dest, source, m_weights.m_image, size, format);
    return true;
}

void
AAPass::downsample(sg::PassBlock::IDrawQueue *queue, sg_pass dest, sg_image source, const Vector2UI16 &size,
    const Vector2UI16 &outputSize, const PixelFormat &format)
{
    // SSAA works independently of SMAA, including when no lookup tables exist.
    drawStage(queue, kDownsample, dest, source, source, size, format, outputSize);
}

void
AAPass::drawStage(sg::PassBlock::IDrawQueue *queue, Stage stage, sg_pass dest, sg_image source, sg_image aux,
    const Vector2UI16 &size, const PixelFormat &format, const Vector2UI16 &outputSize)
{
    setupVertexBuffer();
    sg_pipeline pipeline = { SG_INVALID_ID };
    setupPipeline(format, pipeline);
    sg_pass_action pa = {};
    pa.colors[0].action = SG_ACTION_DONTCARE;
    pa.depth.action = pa.stencil.action = SG_ACTION_LOAD;
    sg_bindings bindings(m_bindings);
    bindings.fs_images[0] = source;
    bindings.fs_images[1] = aux;
    bindings.fs_images[2] = stage == kDownsample ? source : m_search;
    sg::PassBlock pb(queue, dest, pa);
    pb.applyPipelineBindings(pipeline, bindings);
    const Vector4 parameters[] = { Vector4(1.0f / size.x, 1.0f / size.y, size.x, size.y),
        Vector4(static_cast<nanoem_f32_t>(stage), outputSize.x, outputSize.y, 0) };
    pb.applyUniformBlock(SG_SHADERSTAGE_FS, parameters, sizeof(parameters));
    pb.draw(0, 4);
}

void
AAPass::setupVertexBuffer()
{
    sg_buffer &vb = m_bindings.vertex_buffers[0];
    if (!sg::is_valid(vb)) {
        sg::QuadVertexUnit vertices[4] = {};
        const float top = sg::query_features().origin_top_left ? 1.0f : -1.0f;
        for (int i = 0; i < 4; ++i) {
            vertices[i].m_position = Vector4(i & 1 ? 1 : -1, i & 2 ? -top : top, 0, 1);
            vertices[i].m_texcoord = Vector4(i & 1, i >> 1, 0, 0);
        }
        sg_buffer_desc vbd = {};
        vbd.size = vbd.data.size = sizeof(vertices);
        vbd.data.ptr = vertices;
        vb = sg::make_buffer(&vbd);
        nanoem_assert(sg::query_buffer_state(vb) == SG_RESOURCESTATE_VALID, "vertex buffer must be valid");
    }
}

void
AAPass::setupShaderDescription(sg_shader_desc &desc)
{
    const sg_backend backend = sg::query_backend();
#if defined(_WIN32)
    if (backend == SG_BACKEND_D3D11) {
        desc.fs.bytecode.ptr = g_nanoem_smaa_ps_dxbc_data;
        desc.fs.bytecode.size = g_nanoem_smaa_ps_dxbc_size;
        desc.vs.bytecode.ptr = g_nanoem_blit_vs_dxbc_data;
        desc.vs.bytecode.size = g_nanoem_blit_vs_dxbc_size;
    }
    else
#endif /* _WIN32 */
#if defined(__APPLE__)
    if (sg::is_backend_metal(backend)) {
        desc.fs.bytecode.ptr = g_nanoem_smaa_fs_msl_macos_data;
        desc.fs.bytecode.size = g_nanoem_smaa_fs_msl_macos_size;
        desc.vs.bytecode.ptr = g_nanoem_blit_vs_msl_macos_data;
        desc.vs.bytecode.size = g_nanoem_blit_vs_msl_macos_size;
    }
    else
#endif
    if (backend == SG_BACKEND_GLCORE33) {
        desc.fs.source = reinterpret_cast<const char *>(g_nanoem_smaa_fs_glsl_core33_data);
        desc.vs.source = reinterpret_cast<const char *>(g_nanoem_blit_vs_glsl_core33_data);
    }
    else if (backend == SG_BACKEND_GLES3) {
        desc.fs.source = reinterpret_cast<const char *>(g_nanoem_smaa_fs_glsl_es3_data);
        desc.vs.source = reinterpret_cast<const char *>(g_nanoem_blit_vs_glsl_es3_data);
    }
    else if (backend == SG_BACKEND_WGPU) {
        desc.fs.bytecode.ptr = g_nanoem_smaa_fs_spirv_data;
        desc.fs.bytecode.size = g_nanoem_smaa_fs_spirv_size;
        desc.vs.bytecode.ptr = g_nanoem_blit_vs_spirv_data;
        desc.vs.bytecode.size = g_nanoem_blit_vs_spirv_size;
    }
    const char *const samplers[] = { "SPIRV_Cross_Combinedu_sourceu_sourceSampler",
        "SPIRV_Cross_Combinedu_auxu_auxSampler", "SPIRV_Cross_Combinedu_searchu_searchSampler" };
    for (int i = 0; i < 3; ++i) {
        desc.fs.images[i] = sg_shader_image_desc { samplers[i], SG_IMAGETYPE_2D, SG_SAMPLERTYPE_FLOAT };
    }
    desc.fs.uniform_blocks[0].size = sizeof(Vector4) * 2;
    desc.fs.uniform_blocks[0].uniforms[0] = sg_shader_uniform_desc { "smaa_parameters_t", SG_UNIFORMTYPE_FLOAT4, 2 };
    desc.vs.entry = "nanoemVSMain";
    desc.fs.entry = "nanoemPSMain";
    desc.attrs[0] = sg_shader_attr_desc { "a_position", "SV_POSITION", 0 };
    desc.attrs[1] = sg_shader_attr_desc { "a_normal", "NORMAL", 0 };
    desc.attrs[2] = sg_shader_attr_desc { "a_texcoord0", "TEXCOORD", 0 };
#if defined(_WIN32)
    if (backend == SG_BACKEND_D3D11) {
        desc.attrs[3] = sg_shader_attr_desc { "a_texcoord1", "TEXCOORD", 1 };
        desc.attrs[4] = sg_shader_attr_desc { "a_texcoord2", "TEXCOORD", 2 };
        desc.attrs[5] = sg_shader_attr_desc { "a_texcoord3", "TEXCOORD", 3 };
        desc.attrs[6] = sg_shader_attr_desc { "a_texcoord4", "TEXCOORD", 4 };
        desc.attrs[7] = sg_shader_attr_desc { "a_color0", "COLOR", 0 };
    }
#endif /* _WIN32 */
}

void
AAPass::setupPipelineDescription(sg_pipeline_desc &desc)
{
    desc.primitive_type = SG_PRIMITIVETYPE_TRIANGLE_STRIP;
    desc.face_winding = SG_FACEWINDING_CW;
    desc.cull_mode = SG_CULLMODE_NONE;
    sg_layout_desc &ld = desc.layout;
    ld.buffers[0].stride = sizeof(sg::QuadVertexUnit);
    ld.attrs[0] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_position), SG_VERTEXFORMAT_FLOAT3 };
    ld.attrs[1] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_position), SG_VERTEXFORMAT_FLOAT3 };
    ld.attrs[2] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_texcoord), SG_VERTEXFORMAT_FLOAT2 };
#if defined(_WIN32)
    if (sg::query_backend() == SG_BACKEND_D3D11) {
        ld.attrs[3] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_texcoord), SG_VERTEXFORMAT_FLOAT4 };
        ld.attrs[4] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_texcoord), SG_VERTEXFORMAT_FLOAT4 };
        ld.attrs[5] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_texcoord), SG_VERTEXFORMAT_FLOAT4 };
        ld.attrs[6] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_texcoord), SG_VERTEXFORMAT_FLOAT4 };
        ld.attrs[7] = sg_vertex_attr_desc { 0, offsetof(sg::QuadVertexUnit, m_position), SG_VERTEXFORMAT_FLOAT4 };
    }
#endif /* _WIN32 */
}

const char *
AAPass::name() const NANOEM_DECL_NOEXCEPT
{
    return "SMAA";
}

} /* namespace internal */
} /* namespace nanoem */
