/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Effect.h"
#include "emapp/effect/RenderTargetColorImageContainer.h"
#include "emapp/effect/RenderTargetDepthStencilImageContainer.h"
#include "emapp/effect/RenderTargetNormalizer.h"
#include "emapp/effect/TextureUtils.h"
#include "emapp/internal/RenderPassOrder.h"

using namespace nanoem;

namespace {
struct PixelCenterTrace {
    static unsigned int states;
    static void APIENTRY record(bool enabled) { states = states * 10 + (enabled ? 1 : 2); }
    sg::PFN_sgx_apply_d3d9_pixel_center m_saved;
    PixelCenterTrace()
        : m_saved(sg::apply_d3d9_pixel_center)
    {
        states = 0;
        sg::apply_d3d9_pixel_center = record;
    }
    ~PixelCenterTrace() { sg::apply_d3d9_pixel_center = m_saved; }
};
unsigned int PixelCenterTrace::states = 0;
} /* namespace anonymous */

TEST_CASE("effect_restore_pixel_center_for_quads_in_a_merged_pass", "[emapp][effect]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    project->flushAllCommandBuffers();
    sg_shader_desc sd = {};
    sd.vs.source = sd.fs.source = "void main() {}";
    const sg_shader shader = sg::make_shader(&sd);
    sg_pipeline_desc pd = {};
    pd.shader = shader;
    pd.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT4;
    const sg_pipeline pipeline = sg::make_pipeline(&pd);
    REQUIRE(sg::query_pipeline_state(pipeline) == SG_RESOURCESTATE_VALID);
    PixelCenterTrace trace;
    const sg_bindings bindings = {};
    const sg_pass_action action = {};
    for (bool geometry : { false, true, true, false, false }) {
        sg::PassBlock block(project->sharedSerialDrawQueue(), project->viewportPrimaryPass(), action);
        block.applyPipelineBindings(pipeline, bindings, geometry);
    }
    CHECK(trace.states == 0);
    project->flushAllCommandBuffers();
    CHECK(trace.states == 12);
    sg::destroy_pipeline(pipeline);
    sg::destroy_shader(shader);
}

TEST_CASE("effect_texture_value_expands_packed_texels_to_float4_in_place", "[emapp][effect]")
{
    ByteArray values;
    values.resize(2 * sizeof(Vector4));
    const nanoem_u8_t bytes[] = { 255, 0, 0, 255, 0, 128, 255, 0 };
    memcpy(values.data(), bytes, sizeof(bytes));
    REQUIRE(effect::TextureUtils::expandTextureValues(SG_PIXELFORMAT_BGRA8, values));
    Vector4 output[2];
    memcpy(output, values.data(), sizeof(output));
    CHECK(output[0] == Vector4(0, 0, 1, 1));
    CHECK(output[1] == Vector4(1, 128 / 255.0f, 0, 0));
    const nanoem_u16_t halves[] = { 0x3800, 0xc000, 0x3c00, 0 };
    memcpy(values.data(), halves, sizeof(halves));
    REQUIRE(effect::TextureUtils::expandTextureValues(SG_PIXELFORMAT_RG16F, values));
    memcpy(output, values.data(), sizeof(output));
    CHECK(output[0] == Vector4(0.5f, -2, 0, 1));
    CHECK(output[1] == Vector4(1, 0, 0, 1));
    CHECK_FALSE(effect::TextureUtils::expandTextureValues(SG_PIXELFORMAT_DEPTH, values));
}

TEST_CASE("effect_mip_levels_follow_the_decoded_size_and_survive_resize", "[emapp][effect]")
{
    CHECK(effect::TextureUtils::mipLevels(1, 1, 0) == 1);
    CHECK(effect::TextureUtils::mipLevels(1, 8, 0) == 4);
    CHECK(effect::TextureUtils::mipLevels(15, 3, 99) == 4);
    CHECK(effect::TextureUtils::mipLevels(8, 8, 2) == 2);
    effect::RenderTargetColorImageContainer target("MipChain");
    sg_image_desc desc = {};
    desc.num_mipmaps = 5;
    target.setColorImageDescription(desc);
    target.setScaleFactor(Vector2(1));
    target.resizeWithScale(Vector2UI16(1, 1), 4096);
    CHECK(target.colorImageDescription().num_mipmaps == 1);
    target.resizeWithScale(Vector2UI16(32, 16), 8);
    CHECK(target.colorImageDescription().width == 8);
    CHECK(target.colorImageDescription().height == 4);
    CHECK(target.colorImageDescription().num_mipmaps == 4);
    target.resizeWithScale(Vector2UI16(32, 16), 4096);
    CHECK(target.colorImageDescription().num_mipmaps == 5);
}

TEST_CASE("effect_immutable_mipmaps_include_odd_edges_and_filter_in_linear_space", "[emapp][effect]")
{
    const nanoem_u8_t pixels[] = { 0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0 };
    ByteArray storage[SG_MAX_MIPMAPS];
    sg_image_desc desc = {};
    desc.width = 3;
    desc.height = 1;
    desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    desc.num_mipmaps = SG_MAX_MIPMAPS;
    desc.data.subimage[0][0] = sg_range { pixels, sizeof(pixels) };
    effect::TextureUtils::generateMipmaps(desc, storage);
    CHECK(desc.num_mipmaps == 2);
    CHECK(desc.data.subimage[0][1].size == 4);
    CHECK(desc.data.subimage[0][1].ptr == storage[1].data());
    CHECK(storage[1][0] == 85);
    desc.width = 2;
    desc.pixel_format = SG_PIXELFORMAT_SRGB8A8;
    effect::TextureUtils::generateMipmaps(desc, storage);
    CHECK(storage[1][0] == 188);
    CHECK(storage[1][3] == 128);
    desc.data.subimage[0][0].size = 4;
    effect::TextureUtils::generateMipmaps(desc, storage);
    CHECK(desc.num_mipmaps == 1);
}

TEST_CASE("effect_scaled_targets_are_reused_only_for_unchanged_sizes_and_samples", "[emapp][effect]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Effect *owner = context->m_project->createEffect();
    effect::RenderTargetColorImageContainer color("Screen");
    effect::RenderTargetDepthStencilImageContainer depth("Depth");
    color.setAntialiasEnabled(false);
    color.create(owner, Vector2UI16(32, 16), Vector2(0.5f), 1, 1, SG_PIXELFORMAT_RGBA8);
    depth.configure(Vector2UI16(32, 16), Vector2(0.5f), 1, 1, SG_PIXELFORMAT_DEPTH_STENCIL);
    const sg_image firstColor = color.colorImageHandle();
    const sg_image firstDepth = depth.findImage(owner, color.colorImageDescription());
    REQUIRE(sg::is_valid(firstColor));
    REQUIRE(sg::is_valid(firstDepth));
    const auto reset = [&](Vector2UI16 size, int samples) {
        color.resizeWithScale(size, 0);
        color.setSampleCount(samples);
        color.invalidate(owner);
        depth.resizeWithScale(size, 0);
        depth.setSampleCount(color.colorImageDescription().sample_count);
        depth.invalidate(owner);
    };
    reset(Vector2UI16(64, 32), 4);
    CHECK(color.colorImageHandle().id == firstColor.id);
    CHECK(depth.findImage(owner, color.colorImageDescription()).id == firstDepth.id);
    reset(Vector2UI16(96, 48), 4);
    const sg_image nextColor = color.colorImageHandle();
    const sg_image nextDepth = depth.findImage(owner, color.colorImageDescription());
    CHECK(nextColor.id != firstColor.id);
    CHECK(nextDepth.id != firstDepth.id);
    CHECK(color.colorImageDescription().width == 48);
    CHECK(depth.depthStencilImageDescription().height == 24);
    color.setAntialiasEnabled(true);
    reset(Vector2UI16(96, 48), 4);
    CHECK(color.colorImageHandle().id != nextColor.id);
    CHECK(depth.findImage(owner, color.colorImageDescription()).id != nextDepth.id);
    CHECK(color.colorImageDescription().sample_count == 4);
    CHECK(depth.depthStencilImageDescription().sample_count == 4);
    color.destroy(owner);
    depth.destroy(owner);
    context->m_project->destroyEffect(owner);
}

TEST_CASE("effect_shared_color_targets_keep_their_sampling_policy_on_resize", "[emapp][effect]")
{
    effect::RenderTargetColorImageContainer owner("Shared"), alias("Shared");
    owner.setAntialiasEnabled(false);
    owner.setSampleCount(8);
    CHECK(owner.colorImageDescription().sample_count == 1);
    alias.share(&owner);
    effect::RenderTargetColorImageContainer copy(alias);
    for (int samples = 1; samples <= 8; samples *= 2) {
        alias.setSampleCount(samples);
        copy.setSampleCount(samples);
        CHECK(alias.colorImageDescription().sample_count == 1);
        CHECK(copy.colorImageDescription().sample_count == 1);
    }
    owner.setAntialiasEnabled(true);
    owner.setSampleCount(4);
    alias.inherit(&owner);
    CHECK(alias.colorImageDescription().sample_count == 4);
    alias.setSampleCount(2);
    CHECK(alias.colorImageDescription().sample_count == 2);
}

TEST_CASE("effect_offscreen_mrt_initializes_each_image_once_per_frame", "[emapp][effect]")
{
    internal::OffscreenColorWrites writes;
    sg_pass_desc desc = {};
    desc.color_attachments[0].image.id = 1;
    sg_pass_action clear = {}, load = {};
    clear.colors[0].action = SG_ACTION_CLEAR;
    clear.colors[0].value.r = 0.5f;
    writes.recordClear(desc, clear);
    load.colors[0].action = load.colors[1].action = SG_ACTION_LOAD;
    load.depth.action = load.stencil.action = SG_ACTION_LOAD;
    desc.color_attachments[1].image.id = 2;
    sg_pass_action action = load;
    writes.prepareDraw(desc, action);
    CHECK(action.colors[0].action == SG_ACTION_LOAD);
    CHECK(action.colors[1].action == SG_ACTION_CLEAR);
    CHECK(action.colors[1].value.r == 0.0f);
    CHECK(action.colors[1].value.a == 0.0f);
    CHECK(action.depth.action == SG_ACTION_LOAD);
    CHECK(action.stencil.action == SG_ACTION_LOAD);
    action = load;
    writes.prepareDraw(desc, action);
    CHECK(action.colors[1].action == SG_ACTION_LOAD);
    // A second set can bind a fresh RT0 and reuse a previously drawn target in another slot.
    desc.color_attachments[0].image.id = 3;
    desc.color_attachments[1].image.id = 1;
    action = load;
    writes.prepareDraw(desc, action);
    CHECK(action.colors[0].action == SG_ACTION_CLEAR);
    CHECK(action.colors[1].action == SG_ACTION_LOAD);
    writes.reset();
    action = load;
    writes.prepareDraw(desc, action);
    CHECK(action.colors[0].action == SG_ACTION_CLEAR);
    CHECK(action.colors[1].action == SG_ACTION_CLEAR);
    // Leave explicit, single-target accumulation alone.
    desc.color_attachments[0].image.id = 4;
    desc.color_attachments[1].image.id = SG_INVALID_ID;
    action = load;
    writes.prepareDraw(desc, action);
    CHECK(action.colors[0].action == SG_ACTION_LOAD);
}

TEST_CASE("effect_pass_order_only_extends_a_preserving_tail", "[emapp][effect]")
{
    const sg_pass first = { 1 }, second = { 2 };
    sg_pass_action action = {};
    CHECK(internal::RenderPassOrder::canAppend(first, first, action));
    CHECK_FALSE(internal::RenderPassOrder::canAppend(first, second, action));
    CHECK_FALSE(internal::RenderPassOrder::canAppend(second, first, action));
    action.colors[0].action = SG_ACTION_LOAD;
    action.colors[1].action = SG_ACTION_CLEAR;
    CHECK_FALSE(internal::RenderPassOrder::canAppend(first, first, action));
    action.colors[1].action = SG_ACTION_LOAD;
    action.depth.action = SG_ACTION_CLEAR;
    CHECK_FALSE(internal::RenderPassOrder::canAppend(first, first, action));
    action.depth.action = SG_ACTION_LOAD;
    action.stencil.action = SG_ACTION_DONTCARE;
    CHECK_FALSE(internal::RenderPassOrder::canAppend(first, first, action));
    action.stencil.action = SG_ACTION_LOAD;
    CHECK(internal::RenderPassOrder::canAppend(first, first, action));
}

TEST_CASE("effect_feedback_checks_the_final_vertex_and_pixel_bindings", "[emapp][effect]")
{
    const sg_image invalid = { SG_INVALID_ID }, target = { 11 }, other = { 12 };
    sg_bindings bindings = {};
    sg_image_desc desc = {};
    desc.width = 640;
    desc.height = 480;
    desc.sample_count = 1;
    CHECK_FALSE(effect::RenderTargetPlan::samples(bindings, invalid));
    CHECK_FALSE(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 640, 480, 1));
    bindings.vs_images[SG_MAX_SHADERSTAGE_IMAGES - 1] = target;
    CHECK(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 640, 480, 1));
    bindings.vs_images[SG_MAX_SHADERSTAGE_IMAGES - 1] = other;
    CHECK_FALSE(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 640, 480, 1));
    bindings.fs_images[3] = target;
    CHECK(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 640, 480, 1));
    bindings.fs_images[3] = invalid;
    CHECK(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 320, 480, 1));
    CHECK(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 640, 240, 1));
    CHECK(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 640, 480, 4));
    desc.sample_count = 0;
    CHECK_FALSE(effect::RenderTargetPlan::needsIntermediate(bindings, target, desc, 640, 480, 1));
}

TEST_CASE("effect_pass_preserves_per_attachment_formats_and_masks", "[emapp][effect]")
{
    effect::RenderTargetPlan plan;
    plan.m_format.setNumColorAttachemnts(2);
    plan.m_format.setColorPixelFormat(SG_PIXELFORMAT_RGBA16F, 0);
    plan.m_format.setColorPixelFormat(SG_PIXELFORMAT_R32F, 1);
    plan.m_format.setNumSamples(4);
    plan.m_format.setDepthPixelFormat(SG_PIXELFORMAT_DEPTH_STENCIL);
    sg_pipeline_desc pipeline = {};
    pipeline.colors[0].blend.enabled = true;
    pipeline.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE;
    pipeline.colors[1].write_mask = SG_COLORMASK_R;
    plan.configure(pipeline);
    CHECK(pipeline.color_count == 2);
    CHECK(pipeline.colors[0].pixel_format == SG_PIXELFORMAT_RGBA16F);
    CHECK(pipeline.colors[1].pixel_format == SG_PIXELFORMAT_R32F);
    CHECK(pipeline.colors[0].blend.enabled);
    CHECK(pipeline.colors[1].blend.enabled);
    CHECK(pipeline.colors[1].blend.dst_factor_rgb == SG_BLENDFACTOR_ONE);
    CHECK(pipeline.colors[1].write_mask == SG_COLORMASK_R);
    CHECK(pipeline.depth.pixel_format == SG_PIXELFORMAT_DEPTH_STENCIL);
    CHECK(pipeline.sample_count == 4);
}

TEST_CASE("effect_viewport_clear_is_consumed_at_the_first_pass_after_a_target_change", "[emapp][effect]")
{
    effect::ScriptCommandMap commands;
    int color = 0, depth = 0;
    bool external = false;
    Effect::parseScript("RenderColorTarget0=;Clear=Depth;Pass=Reuse;Pass=Reuse;", commands, color, depth, external);
    CHECK(color == 2);
    CHECK(depth == -1);
    CHECK_FALSE(external);
    commands.clear();
    Effect::parseScript("RenderColorTarget0=;RenderColorTarget0=Work;Pass=Reuse;", commands, color, depth, external);
    CHECK(color == -1);
    CHECK(depth == -1);
    commands.clear();
    Effect::parseScript("RenderColorTarget0=;Clear=Color;Pass=Reuse;", commands, color, depth, external);
    CHECK(color == -1);
    CHECK(depth == 2);
}

TEST_CASE("effect_script_keeps_the_final_draw_and_nested_loop_boundaries", "[emapp][effect]")
{
    effect::ScriptCommandMap commands;
    Effect::parseScript("LoopByCount=N;LoopByCount=M;Draw=Geometry;LoopEnd=;LoopEnd=;Draw=Buffer", commands);
    REQUIRE(commands.size() == 6);
    CHECK(commands.back().first == effect::kScriptCommandTypeDraw);
    CHECK(commands.back().second == String("Buffer"));
    effect::LoopCounter::Stack stack;
    stack.push_back(effect::LoopCounter("N", 0, 0));
    CHECK_FALSE(effect::LoopCounter::isScriptCommandIgnorable(commands[1].first, stack));
    CHECK(effect::LoopCounter::isScriptCommandIgnorable(commands[2].first, stack));
    CHECK_FALSE(effect::LoopCounter::isScriptCommandIgnorable(commands[3].first, stack));
}
