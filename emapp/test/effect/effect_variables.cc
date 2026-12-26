/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Effect.h"
#include "emapp/ICamera.h"
#include "emapp/ILight.h"
#include "emapp/Model.h"
#include "emapp/Progress.h"
#include "emapp/StringUtils.h"
#include "emapp/effect/Technique.h"
#include "emapp/internal/ModelEffectSetting.h"
#include "nanoem/ext/mutable.h"

#include "glm/gtc/matrix_inverse.hpp"

using namespace nanoem;
using namespace nanoem::internal;
using namespace test;

namespace {

TEST_CASE("effect_particle_time_follows_capture_subframes", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    project->setUptimeSeconds(46.9);
    project->seek(30, true);
    CHECK(project->effectTimeSeconds(false).x == Approx(46.9));
    CHECK(project->effectTimeSeconds(true).x == Approx(1.0));
    project->setViewportCaptured(true);
    CHECK(project->effectTimeSeconds(false).x == Approx(1.0));
    project->setUptimeSeconds(90.0);
    CHECK(project->effectTimeSeconds(false).x == Approx(1.0));
    project->seek(30, 0.5f, true);
    CHECK(project->effectTimeSeconds(false).x == Approx(61.0 / 60));
    CHECK(project->effectTimeSeconds(false).y == Approx(1.0 / 60));
    project->seek(31, true);
    CHECK(project->effectTimeSeconds(true).y == Approx(1.0 / 60));
    project->seek(0, true);
    CHECK(project->effectTimeSeconds(false).y == 0.0);
    project->setViewportCaptured(false);
    CHECK(project->effectTimeSeconds(false).x == Approx(90.0));
}

static const Matrix4x4 kWorldMatrix = Matrix4x4(0.5);

TEST_CASE("effect_model_texture_inherits_alpha_blending", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    Model *model = context->createModel();
    project->addModel(model);
    Effect *fx = context->createSourceEffect(model, "effects/parameters/material/alpha_layer.fx", true);
    REQUIRE(fx);
    Progress progress(project, 0);
    Error error;
    fx->upload(effect::kAttachmentTypeNone, progress, error);
    nanoem_rsize_t count;
    nanoem_model_material_t *const *materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count > 0);
    auto *technique = static_cast<effect::Technique *>(
        fx->findTechnique(Effect::kPassTypeObject, materials[0], 0, count, model));
    REQUIRE(technique);
    effect::PipelineDescriptor pd;
    technique->overrideObjectPipelineDescription(model, pd);
    const sg_blend_state &blend = pd.m_body.colors[0].blend;
    CHECK(blend.enabled);
    CHECK(blend.src_factor_rgb == SG_BLENDFACTOR_SRC_ALPHA);
    CHECK(blend.dst_factor_rgb == SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
    SECTION("offscreen masks retain the coverage of opaque layers behind translucent texels")
    {
        sg_pass_desc pass = {};
        const sg_pass viewport = project->viewportPrimaryPass();
        REQUIRE(project->getRenderPassDescription(viewport, pass));
        project->overrideOffscreenRenderPass(pass, project->findRenderPassPixelFormat(viewport, 1));
        REQUIRE(project->isOffscreenRenderPassActive());
        REQUIRE(fx->findTechnique(Effect::kPassTypeObjectSelfShadow, materials[0], 0, count, model) == technique);
        effect::PipelineDescriptor mask;
        technique->overrideObjectPipelineDescription(model, mask);
        const sg_blend_state &state = mask.m_body.colors[0].blend;
        CHECK(state.enabled);
        CHECK(state.src_factor_rgb == SG_BLENDFACTOR_SRC_ALPHA);
        CHECK(state.dst_factor_rgb == SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
        CHECK(state.src_factor_alpha == SG_BLENDFACTOR_ONE);
        CHECK(state.dst_factor_alpha == SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
        effect::RenderState::convertPipeline(dx9rt::kRenderStateSeparateAlphaBlendEnable, 0, mask);
        technique->overrideObjectPipelineDescription(model, mask);
        CHECK(state.src_factor_alpha == state.src_factor_rgb);
        CHECK(state.dst_factor_alpha == state.dst_factor_rgb);
        effect::RenderState::convertPipeline(dx9rt::kRenderStateSeparateAlphaBlendEnable, 1, mask);
        effect::RenderState::convertPipeline(dx9rt::kRenderStateDestBlendAlpha, dx9rt::kBlendZero, mask);
        technique->overrideObjectPipelineDescription(model, mask);
        CHECK(state.dst_factor_alpha == SG_BLENDFACTOR_ZERO);
        effect::RenderState::convertPipeline(dx9rt::kRenderStateAlphaBlendEnable, 0, mask);
        technique->overrideObjectPipelineDescription(model, mask);
        CHECK_FALSE(state.enabled);
        project->overrideOffscreenRenderPass(sg_pass_desc {}, PixelFormat());
        REQUIRE_FALSE(project->isOffscreenRenderPassActive());
        REQUIRE(fx->findTechnique(Effect::kPassTypeObject, materials[0], 0, count, model) == technique);
        technique->overrideObjectPipelineDescription(model, pd);
        CHECK(blend.src_factor_alpha == SG_BLENDFACTOR_SRC_ALPHA);
    }
    effect::RenderState::convertPipeline(dx9rt::kRenderStateAlphaBlendEnable, 0, pd);
    technique->overrideObjectPipelineDescription(model, pd);
    CHECK_FALSE(blend.enabled);
}

static void
effectAccessoryEffectPass(const char *path, ProjectPtr &o, Effect::NamedByteArrayMap &uniformBuffer)
{
    Project *project = o.get()->m_project;
    Accessory *accessory = o->createAccessory();
    project->addAccessory(accessory);
    Effect *effect = o->createSourceEffect(accessory, path, true);
    Progress progress(project, 0);
    Error error;
    effect->upload(effect::kAttachmentTypeNone, progress, error);
    nanoem_rsize_t numMaterials;
    nanodxm_material_t *const *materials = nanodxmDocumentGetMaterials(accessory->data(), &numMaterials);
    ITechnique *technique = effect->findTechnique(Effect::kPassTypeObject, materials[0], 0, numMaterials, accessory);
    IPass *pass = technique->execute(accessory, false);
    pass->setGlobalParameters(accessory, project);
    pass->setCameraParameters(project->globalCamera(), kWorldMatrix);
    pass->setLightParameters(project->globalLight(), false);
    pass->setAllAccessoryParameters(accessory, project);
    pass->setMaterialParameters(materials[0]);
    pass->setShadowMapParameters(project->shadowCamera(), Matrix4x4(1));
    Effect::PassUniformBufferMap passUniformBuffer;
    effect->getPassUniformBuffer(passUniformBuffer);
    uniformBuffer = passUniformBuffer["P"];
}

static void
effectModelEffectPass(const char *path, ProjectPtr &o, Effect::NamedByteArrayMap &uniformBuffer)
{
    Project *project = o.get()->m_project;
    Model *model = o->createModel();
    project->addModel(model);
    Effect *effect = o->createSourceEffect(model, path, true);
    Progress progress(project, 0);
    Error error;
    effect->upload(effect::kAttachmentTypeNone, progress, error);
    nanoem_rsize_t numMaterials;
    nanoem_model_material_t *const *materials = nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
    ITechnique *technique = effect->findTechnique(Effect::kPassTypeObject, materials[0], 0, numMaterials, model);
    IPass *pass = technique->execute(model, false);
    pass->setGlobalParameters(model, project);
    pass->setCameraParameters(project->globalCamera(), kWorldMatrix);
    pass->setLightParameters(project->globalLight(), false);
    pass->setAllModelParameters(model, project);
    pass->setMaterialParameters(materials[0]);
    pass->setShadowMapParameters(project->shadowCamera(), Matrix4x4(1));
    Effect::PassUniformBufferMap passUniformBuffer;
    effect->getPassUniformBuffer(passUniformBuffer);
    uniformBuffer = passUniformBuffer["P"];
}

static nanoem_f32_t
extractFloat(const Effect::NamedByteArrayMap &uniformBuffer, const char *name)
{
    Effect::NamedByteArrayMap::const_iterator it = uniformBuffer.find(name);
    return it != uniformBuffer.end() ? *reinterpret_cast<const nanoem_f32_t *>(it->second.data()) : FLT_MAX;
}

static Vector3
extractVector3(const Effect::NamedByteArrayMap &uniformBuffer, const char *name)
{
    Effect::NamedByteArrayMap::const_iterator it = uniformBuffer.find(name);
    return it != uniformBuffer.end() ? glm::make_vec3(reinterpret_cast<const nanoem_f32_t *>(it->second.data()))
                                     : Vector3(FLT_MAX);
}

static Vector4
extractVector4(const Effect::NamedByteArrayMap &uniformBuffer, const char *name)
{
    Effect::NamedByteArrayMap::const_iterator it = uniformBuffer.find(name);
    return it != uniformBuffer.end() ? glm::make_vec4(reinterpret_cast<const nanoem_f32_t *>(it->second.data()))
                                     : Vector4(FLT_MAX);
}

static Matrix4x4
extractMatrix(const Effect::NamedByteArrayMap &uniformBuffer, const char *name)
{
    Effect::NamedByteArrayMap::const_iterator it = uniformBuffer.find(name);
    return it != uniformBuffer.end() ? glm::make_mat4(reinterpret_cast<const nanoem_f32_t *>(it->second.data()))
                                     : Matrix4x4(FLT_MAX);
}

} /* namespace anonymous */

namespace {
static int s_textureReadCount;
static void APIENTRY
readTextureValuesForTest(sg_image, sg_buffer, void *data, size_t size)
{
    ++s_textureReadCount;
    for (size_t i = 0; i < size / sizeof(Vector4); ++i) {
        const Vector4 value(s_textureReadCount, 0.25f, 0.5f, 1.0f + i);
        memcpy(static_cast<nanoem_u8_t *>(data) + i * sizeof(value), &value, sizeof(value));
    }
}
} /* namespace anonymous */

TEST_CASE("effect_toon_color_uses_the_bound_texture_with_pmx_path_separators", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Model *model = context->createModel();
    context->m_project->addModel(model);
    nanoem_rsize_t count = 0;
    auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count == 1);
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *factory = context->m_project->unicodeStringFactory();
    StringUtils::UnicodeStringScope path(factory);
    REQUIRE(StringUtils::tryGetString(factory, "textures\\toon.png", path));
    auto *texture = nanoemMutableModelTextureCreate(model->data(), &status);
    auto *material = nanoemMutableModelMaterialCreateAsReference(materials[0], &status);
    nanoemMutableModelTextureSetPath(texture, path.value(), &status);
    nanoemMutableModelMaterialSetToonShared(material, false);
    nanoemMutableModelMaterialSetToonTextureObject(material, texture, &status);
    nanoemMutableModelMaterialDestroy(material);
    nanoemMutableModelTextureDestroy(texture);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    model->createAllImages();
    const nanoem_u8_t pixels[] = { 255, 255, 255, 255, 64, 128, 192, 255 };
    sg_image_desc desc = {};
    desc.width = 1;
    desc.height = 2;
    SECTION("RGBA8")
    {
        desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    }
    SECTION("BGRA8")
    {
        desc.pixel_format = SG_PIXELFORMAT_BGRA8;
    }
    desc.data.subimage[0][0].ptr = pixels;
    desc.data.subimage[0][0].size = sizeof(pixels);
    REQUIRE(model->uploadImage("textures/toon.png", desc));
    Effect *fx = context->createSourceEffect(model, "effects/parameters/material/color.fx", true);
    REQUIRE(fx);
    auto *technique = fx->findTechnique(Effect::kPassTypeObject, materials[0], 0, count, model);
    REQUIRE(technique);
    auto *pass = technique->execute(model, false);
    REQUIRE(pass);
    pass->setMaterialParameters(materials[0]);
    Effect::PassUniformBufferMap uniforms;
    fx->getPassUniformBuffer(uniforms);
    const Vector4 expected =
        desc.pixel_format == SG_PIXELFORMAT_RGBA8 ? Vector4(64, 128, 192, 255) : Vector4(192, 128, 64, 255);
    CHECK_THAT(extractVector4(uniforms["P"], "material_toon"), Equals(expected / 255.0f));
}

TEST_CASE("effect_material_uniforms_follow_pmx_morphs", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Model *model = context->createModel();
    context->m_project->addModel(model);
    Effect *fx = context->createSourceEffect(model, "effects/parameters/material/color.fx", true);
    REQUIRE(fx);
    nanoem_rsize_t count = 0;
    auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count > 0);
    auto *material = model::Material::cast(materials[0]);
    auto *technique = fx->findTechnique(Effect::kPassTypeObject, materials[0], 0, count, model);
    REQUIRE(technique);
    auto *pass = technique->execute(model, false);
    REQUIRE(pass);
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *morph = nanoemMutableModelMorphCreate(model->data(), &status);
    auto *item = nanoemMutableModelMorphMaterialCreate(morph, &status);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    nanoemMutableModelMorphMaterialSetOperationType(item, NANOEM_MODEL_MORPH_MATERIAL_OPERATION_TYPE_MULTIPLY);
    nanoemMutableModelMorphMaterialSetDiffuseOpacity(item, 0);
    nanoemMutableModelMorphMaterialSetDiffuseColor(item, glm::value_ptr(Vector4(0.25f, 0.5f, 0.75f, 1)));
    const auto base = material->base();
    REQUIRE(base.m_diffuseOpacity > 0);
    for (float weight : { 1.0f, 0.5f, 0.0f }) {
        material->resetDeform();
        material->deform(nanoemMutableModelMorphMaterialGetOriginObject(item), weight);
        pass->setMaterialParameters(materials[0]);
        Effect::PassUniformBufferMap uniforms;
        fx->getPassUniformBuffer(uniforms);
        const Vector3 diffuse = base.m_diffuse * glm::mix(Vector3(1), Vector3(0.25f, 0.5f, 0.75f), weight);
        CHECK_THAT(extractVector4(uniforms["P"], "material_diffuse"),
            Equals(Vector4(diffuse, base.m_diffuseOpacity * (1 - weight))));
    }
    material->resetDeform();
    const auto edge = material->edge();
    CHECK(material->color().m_specularPower == Approx(base.m_specularPower));
    nanoemMutableModelMorphMaterialSetDiffuseOpacity(item, 0.5f);
    nanoemMutableModelMorphMaterialSetSpecularPower(item, 2.0f);
    nanoemMutableModelMorphMaterialSetEdgeOpacity(item, 0.5f);
    nanoemMutableModelMorphMaterialSetEdgeSize(item, 2.0f);
    nanoemMutableModelMorphMaterialSetSphereMapTextureBlend(item, glm::value_ptr(Vector4(0.5f)));
    nanoemMutableModelMorphMaterialSetToonTextureBlend(item, glm::value_ptr(Vector4(0.25f)));
    const auto *origin = nanoemMutableModelMorphMaterialGetOriginObject(item);
    material->deform(origin, 1.0f);
    material->deform(origin, 0.5f);
    CHECK_THAT(material->color().m_sphereTextureBlendFactor, Equals(Vector4(0.375f)));
    CHECK_THAT(material->color().m_toonTextureBlendFactor, Equals(Vector4(0.15625f)));
    nanoemMutableModelMorphMaterialSetOperationType(item, NANOEM_MODEL_MORPH_MATERIAL_OPERATION_TYPE_ADD);
    nanoemMutableModelMorphMaterialSetDiffuseOpacity(item, -0.1f);
    nanoemMutableModelMorphMaterialSetSpecularPower(item, 3.0f);
    nanoemMutableModelMorphMaterialSetEdgeOpacity(item, 0.1f);
    nanoemMutableModelMorphMaterialSetEdgeSize(item, 1.0f);
    material->deform(origin, 1.0f);
    material->deform(origin, 0.5f);
    CHECK(material->color().m_diffuseOpacity == Approx(base.m_diffuseOpacity * 0.375f - 0.15f));
    CHECK(material->color().m_specularPower == Approx(base.m_specularPower * 3.0f + 4.5f));
    CHECK(material->edge().m_opacity == Approx(edge.m_opacity * 0.375f + 0.15f));
    CHECK(material->edge().m_size == Approx(edge.m_size * 3.0f + 1.5f));
    nanoemMutableModelMorphMaterialDestroy(item);
    nanoemMutableModelMorphDestroy(morph);
}

TEST_CASE("effect_texture_value_reads_each_target_once_and_refreshes_after_frame_and_resize", "[emapp][effect]")
{
    struct ReadScope {
        sg::PFN_sgx_read_image saved;
        ReadScope()
            : saved(sg::read_image)
        {
            s_textureReadCount = 0;
            sg::read_image = readTextureValuesForTest;
        }
        ~ReadScope() { sg::read_image = saved; }
    };
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    Accessory *accessory = context->createAccessory();
    project->addAccessory(accessory);
    Effect *effect = context->createSourceEffect(accessory, "effects/parameters/texture_value.fx", true);
    REQUIRE(effect);
    nanoem_rsize_t numMaterials = 0;
    nanodxm_material_t *const *materials = nanodxmDocumentGetMaterials(accessory->data(), &numMaterials);
    REQUIRE(numMaterials > 0);
    ITechnique *technique = effect->findTechnique(Effect::kPassTypeObject, materials[0], 0, numMaterials, accessory);
    REQUIRE(technique);
    IPass *pass = technique->execute(accessory, false);
    REQUIRE(pass);
    ReadScope reader;
    auto check = [&](int expected) {
        pass->setGlobalParameters(accessory, project);
        Effect::PassUniformBufferMap uniforms;
        effect->getPassUniformBuffer(uniforms);
        CHECK(s_textureReadCount == expected);
        const Vector4 value(expected, 0.25f, 0.5f, 1.0f);
        CHECK(extractVector4(uniforms["P"], "singleValue") == value);
        for (const char *name : { "firstValue", "anotherValue" }) {
            const auto &bytes = uniforms["P"][name];
            REQUIRE(bytes.size() == 4 * sizeof(Vector4));
            CHECK(extractVector4(uniforms["P"], name) == value);
            const Vector4 last = glm::make_vec4(reinterpret_cast<const nanoem_f32_t *>(bytes.data()) + 12);
            CHECK(last == Vector4(expected, 0.25f, 0.5f, 4.0f));
        }
    };
    check(1);
    check(1);
    effect->markAllAnimatedImagesUpdatable();
    check(2);
    StringSet shared, offscreen;
    effect->resizeAllRenderTargetImages(Vector2UI16(64), shared, offscreen);
    check(3);
    // An ordinary producer invalidates the cached read in the same frame.
    effect->setRenderTargetColorImageDescription(accessory, 0, "Source");
    effect->clearRenderPass(accessory, "producer", "Color");
    effect->setRenderTargetColorImageDescription(accessory, 0, "");
    check(4);
    // A feedback pass must capture the old values before Clear=Color. The
    // geometry pass sees the same snapshot until the next frame.
    effect->markAllAnimatedImagesUpdatable();
    REQUIRE(technique->execute(accessory, false) == pass);
    CHECK(s_textureReadCount == 5);
    check(5);
    effect->clearRenderPass(accessory, "feedback", "Color");
    REQUIRE(technique->execute(accessory, false) == pass);
    check(5);
    effect->markAllAnimatedImagesUpdatable();
    check(6);
}

TEST_CASE("effect_shared_technique_recaptures_script_external_after_reset", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    Accessory *accessory = context->createAccessory();
    project->addAccessory(accessory);
    Effect *owner = context->createSourceEffect(accessory, "effects/parameters/texture_value.fx", true);
    REQUIRE(owner);
    effect::AnnotationMap annotations;
    annotations["script"].m_string = "RenderColorTarget0=Source;ScriptExternal=Color;RenderColorTarget0=;";
    effect::Technique technique(owner, "PostEffectTec", annotations, effect::PassList());
    REQUIRE(technique.hasScriptExternal());
    // The two prepasses share a technique. The first regular draw consumes its saved cursor.
    technique.execute(accessory, true);
    technique.execute(accessory, true);
    REQUIRE(sg::is_valid(project->scriptExternalRenderPass()));
    project->beginRenderPass(project->viewportPrimaryPass());
    technique.execute(accessory, false);
    CHECK_FALSE(technique.hasNextScriptCommand());
    technique.resetScriptCommandState();
    technique.resetScriptExternalColor();
    project->setCurrentRenderPass(project->viewportPrimaryPass());
    REQUIRE(sg::is_valid(project->currentRenderPass()));
    technique.execute(accessory, false);
    CHECK_FALSE(technique.hasNextScriptCommand());
    CHECK_FALSE(sg::is_valid(project->currentRenderPass()));
    CHECK_FALSE(sg::is_valid(project->scriptExternalRenderPass()));
}

TEST_CASE("effect_material_map_only_masks_builtin_main_in_scene_capture", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Project *project = o->m_project;
    Model *model = o->createModel();
    project->addModel(model);
    IEffect *main = model->activeEffect();
    nanoem_rsize_t numMaterials;
    nanoem_model_material_t *const *materials = nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
    REQUIRE(numMaterials > 0);
    auto hasTechnique = [&](const String &type) {
        return main->findTechnique(type, materials[0], 0, numMaterials, model) != nullptr;
    };
    const sg_pass capture = { 123 };
    project->setScriptExternalRenderPass(capture, Vector4(0), 1.0f);
    CHECK(hasTechnique(Effect::kPassTypeObject));
    model->setOffscreenDefaultRenderTargetEffect("MaterialMap");
    model->setOffscreenPassiveRenderTargetEffectEnabled("MaterialMap", false);
    CHECK_FALSE(hasTechnique(Effect::kPassTypeObject));
    CHECK_FALSE(hasTechnique(Effect::kPassTypeObjectSelfShadow));
    CHECK_FALSE(hasTechnique(Effect::kPassTypeShadow));
    model->setOffscreenPassiveRenderTargetEffectEnabled("MaterialMap", true);
    CHECK(hasTechnique(Effect::kPassTypeObject));
    model->setOffscreenPassiveRenderTargetEffectEnabled("MaterialMap", false);
    project->resetScriptExternalRenderPass();
    CHECK(hasTechnique(Effect::kPassTypeObject));
}

TEST_CASE("effect_dialog_widget_types_and_ranges_follow_annotations", "[emapp][effect]")
{
    using namespace nanoem::effect;
    AnnotationMap annotations;
    annotations["uivisible"].m_bool = true;
    UIWidgetParameter toggle(kParameterTypeBool, annotations, nullptr, nullptr);
    CHECK(toggle.m_widgetType == UIWidgetParameter::kUIWidgetTypeCheckbox);
    UIWidgetParameter numeric(kParameterTypeFloat, annotations, nullptr, nullptr);
    CHECK(numeric.m_widgetType == UIWidgetParameter::kUIWidgetTypeNumeric);
    annotations["uiwidget"].m_string = "slider";
    UIWidgetParameter slider(kParameterTypeFloat, annotations, nullptr, nullptr);
    CHECK(slider.m_widgetType == UIWidgetParameter::kUIWidgetTypeSlider);
    CHECK(slider.range == Vector2(0.0f, 1.0f));
    annotations["uiwidget"].m_string = "Spinner";
    annotations["uimin"].m_int = 15000;
    annotations["uimax"].m_int = 1;
    annotations["uivisible"].m_bool = false;
    UIWidgetParameter spinner(kParameterTypeInt, annotations, nullptr, nullptr);
    CHECK(spinner.m_widgetType == UIWidgetParameter::kUIWidgetTypeSpinner);
    CHECK(spinner.range == Vector2(1.0f, 15000.0f));
    CHECK_FALSE(spinner.m_visible);
}

TEST_CASE("effect_alpha_masks_preserve_the_alpha_channel_of_offscreen_targets", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Accessory *source = context->createAccessory();
    context->m_project->addAccessory(source);
    Effect *owner = context->createSourceEffect(source, "effects/alpha-target.fx", true);
    REQUIRE(owner);
    effect::OffscreenRenderTargetOptionList targets;
    owner->getAllOffscreenRenderTargetOptions(targets);
    REQUIRE(targets.size() == 3);
    for (const auto &target : targets) {
        INFO(target.m_name.c_str());
        const auto expected = target.m_name == String("Luminance") ? SG_PIXELFORMAT_R8 : SG_PIXELFORMAT_RGBA8;
        CHECK(target.m_colorImageDescription.pixel_format == expected);
    }
}

TEST_CASE("effect_dialog_reload_preserves_main_and_offscreen_overrides", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Project *project = o->m_project;
    project->setEffectPluginEnabled(true);
    Accessory *source = o->createAccessory();
    Model *model = o->createModel();
    project->addAccessory(source);
    project->addModel(model);
    Effect *owner = o->createSourceEffect(source, "effects/shared-offscreen.fx", true);
    REQUIRE(owner);
    const URI uri(owner->fileURI());
    const String name("s_normalMapRenderTarget");
    REQUIRE(project->findSharedRenderTargetImageContainer(name, owner));
    REQUIRE(model->findOffscreenPassiveRenderTargetEffect(name));
    source->setOffscreenPassiveRenderTargetEffectEnabled(Effect::kOffscreenOwnerNameMain, false);
    project->setOffscreenPassiveRenderTargetEffect(name, model, nullptr);
    model->setOffscreenPassiveRenderTargetEffectEnabled(name, false);
    Progress progress(project, 0);
    Error error;
    REQUIRE(project->reloadDrawableEffect(source, progress, error));
    REQUIRE_FALSE(error.hasReason());
    Effect *replacement = project->resolveEffect(source);
    REQUIRE(replacement);
    CHECK(replacement != owner);
    CHECK(replacement->fileURI().equalsTo(uri));
    CHECK(replacement->isPassUniformBufferInspectionEnabled());
    const auto *sharedTarget = project->findSharedRenderTargetImageContainer(name, replacement);
    REQUIRE(sharedTarget);
    effect::OffscreenRenderTargetOptionList targets;
    replacement->getAllOffscreenRenderTargetOptions(targets);
    REQUIRE(targets.size() == 1);
    CHECK(targets.front().m_name == name);
    CHECK_FALSE(source->isOffscreenPassiveRenderTargetEffectEnabled(Effect::kOffscreenOwnerNameMain));
    CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled(name));
    CHECK_FALSE(model->findOffscreenPassiveRenderTargetEffect(name));
    replacement->setFileURI(URI::createFromFilePath("missing-reload-effect.fx"));
    CHECK_FALSE(project->reloadDrawableEffect(source, progress, error));
    CHECK(project->resolveEffect(source) == replacement);
    CHECK(project->findSharedRenderTargetImageContainer(name, replacement) == sharedTarget);
}

TEST_CASE("effect_dialog_emd_none_clears_previous_assignments", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Project *project = o->m_project;
    Model *model = o->createModel();
    project->addModel(model);
    nanoem_rsize_t count = 0;
    nanoem_model_material_t *const *materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count > 0);
    model::Material *material = model::Material::cast(materials[0]);
    ModelEffectSetting settings(project);
    MutableString emptySettings;
    settings.save(model, emptySettings);
    Effect *effect = o->createSourceEffect(model, "effects/main.fx");
    REQUIRE(effect);
    project->attachModelMaterialEffect(material, effect);
    Progress progress(project, 0);
    Error error;
    MutableString assignedSettings;
    settings.save(model, assignedSettings);
    settings.load("[Effect]\nObj[]=none\nObj[0]invalid=none\n", model, progress, error);
    CHECK(material->effect() == effect);
    CHECK(project->resolveEffect(model) == effect);
    settings.load(emptySettings.data(), model, progress, error);
    CHECK_FALSE(error.hasReason());
    CHECK_FALSE(material->effect());
    CHECK_FALSE(project->resolveEffect(model));
    settings.load(assignedSettings.data(), model, progress, error);
    REQUIRE_FALSE(error.hasReason());
    CHECK(material->effect());
    CHECK(project->resolveEffect(model));
}

TEST_CASE("effect_dialog_attachments_release_only_their_own_binding", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Project *project = o->m_project;
    Accessory *source = o->createAccessory();
    Model *model = o->createModel();
    project->addAccessory(source);
    project->addModel(model);
    Effect *effect = o->createSourceEffect(source, "effects/main.fx");
    REQUIRE(effect);
    const URI uri(effect->fileURI());
    const String name("MaterialMap");
    model->setOffscreenPassiveRenderTargetEffectEnabled(name, false);
    project->addDrawableToAttachOffscreenRenderTargetEffect(name, model);
    Error error;
    project->attachEffectToSelectedDrawable(effect, error);
    REQUIRE_FALSE(error.hasReason());
    CHECK(model->isOffscreenPassiveRenderTargetEffectEnabled(name));
    model->setOffscreenPassiveRenderTargetEffectEnabled(name, false);
    project->attachEffectToSelectedDrawable(effect, error);
    CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled(name));
    nanoem_rsize_t count = 0;
    nanoem_model_material_t *const *materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count > 0);
    model::Material *material = model::Material::cast(materials[0]);
    project->attachModelMaterialEffect(material, effect);
    project->attachModelMaterialEffect(material, effect);
    project->setOffscreenPassiveRenderTargetEffect(Effect::kOffscreenOwnerNameMain, source, nullptr);
    CHECK(source->activeEffect() != effect);
    CHECK(model->findOffscreenPassiveRenderTargetEffect(name) == effect);
    project->setOffscreenPassiveRenderTargetEffect(name, model, nullptr);
    CHECK_FALSE(model->findOffscreenPassiveRenderTargetEffect(name));
    CHECK(material->effect() == effect);
    project->attachModelMaterialEffect(material, nullptr);
    CHECK_FALSE(material->effect());
    CHECK_FALSE(project->findEffect(uri));
}

TEST_CASE("effect_first_external_pass_captures_the_scene", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Project *project = o->m_project;
    const sg_pass scene = { 101 }, filter = { 102 };
    project->setScriptExternalRenderPass(scene, Vector4(0), 1.0f);
    project->setScriptExternalRenderPass(filter, Vector4(1), 1.0f);
    CHECK(project->scriptExternalRenderPass().id == scene.id);
    CHECK(project->currentRenderPass().id == scene.id);
    project->resetScriptExternalRenderPass();
    project->setScriptExternalRenderPass(filter, Vector4(1), 1.0f);
    CHECK(project->currentRenderPass().id == filter.id);
    project->resetScriptExternalRenderPass();
}

TEST_CASE("effect_ray_capture_tracks_only_the_first_owner_of_both_material_layers", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    Effect *owner = project->createEffect();
    Effect *filter = project->createEffect();
    effect::RenderTargetColorImageContainer material("MaterialMap"), normal("Gbuffer2RT"), depth("Gbuffer8RT");
    const sg_pass scene = { 101 }, next = { 102 };
    project->setSharedRenderTargetImageContainer("MaterialMap", owner, &material);
    project->setSharedRenderTargetImageContainer("Gbuffer2RT", owner, &normal);
    project->setScriptExternalRenderPass(scene, Vector4(0), 1.0f, owner);
    CHECK_FALSE(project->isRayMMDSceneCaptureActive());
    project->resetScriptExternalRenderPass();
    project->setSharedRenderTargetImageContainer("Gbuffer8RT", owner, &depth);
    project->setScriptExternalRenderPass(next, Vector4(0), 1.0f, filter);
    project->setScriptExternalRenderPass(scene, Vector4(0), 1.0f, owner);
    CHECK_FALSE(project->isRayMMDSceneCaptureActive());
    project->resetScriptExternalRenderPass();
    project->setScriptExternalRenderPass(scene, Vector4(0), 1.0f, owner);
    project->setScriptExternalRenderPass(next, Vector4(0), 1.0f, filter);
    CHECK(project->isRayMMDSceneCaptureActive());
    project->setCurrentRenderPass(next);
    CHECK_FALSE(project->isRayMMDSceneCaptureActive());
    project->setCurrentRenderPass(scene);
    CHECK(project->isRayMMDSceneCaptureActive());
    project->resetScriptExternalRenderPass();
    CHECK_FALSE(project->isRayMMDSceneCaptureActive());
    project->removeAllSharedRenderTargetImageContainers(owner);
    project->destroyEffect(filter);
    project->destroyEffect(owner);
}

TEST_CASE("effect_scene_capture_keeps_viewport_msaa_before_post_processing", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    project->setSampleLevel(2);
    REQUIRE(project->resetAllPasses());
    Accessory *accessory = context->createAccessory();
    project->addAccessory(accessory);
    Effect *owner = context->createSourceEffect(accessory, "effects/scene-capture.fx", true);
    REQUIRE(owner);
    REQUIRE(project->isEffectResolveChainActive());
    const auto capture = [&](const char *name, bool useViewport) {
        INFO(name);
        owner->setRenderTargetDepthStencilImageDescription(String());
        effect::AnnotationMap annotations;
        String script("RenderColorTarget0=");
        script.append(name);
        script.append(";ScriptExternal=Color;RenderColorTarget0=;");
        annotations["script"].m_string = script;
        effect::Technique technique(owner, "Capture", annotations, effect::PassList());
        technique.execute(accessory, true);
        const sg_pass scene = project->scriptExternalRenderPass();
        REQUIRE(sg::is_valid(scene));
        CHECK(project->currentRenderPass().id == scene.id);
        CHECK((scene.id == project->viewportPrimaryPass().id) == useViewport);
        CHECK(project->currentRenderPassPixelFormat().numSamples() == (useViewport ? 4 : 1));
        project->beginRenderPass(scene);
        technique.execute(accessory, false);
        CHECK_FALSE(sg::is_valid(project->scriptExternalRenderPass()));
    };
    capture("Scene", true);
    capture("HalfSize", false);
    capture("FullPrecision", false);
    capture("SingleSample", false);
    Effect::NamedRenderTargetColorImageContainerMap targets;
    owner->getAllRenderTargetImageContainers(targets);
    REQUIRE(targets.find("Scene") != targets.end());
    CHECK(targets["Scene"]->colorImageDescription().sample_count == 1);
    project->setSampleLevel(0);
    REQUIRE(project->resetAllPasses());
    CHECK_FALSE(project->isEffectResolveChainActive());
    capture("Scene", false);
}

TEST_CASE("effect_main_visibility_controls_script_order", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Accessory *accessory = o->createAccessory();
    o->m_project->addAccessory(accessory);
    const String &main = Effect::kOffscreenOwnerNameMain;
    REQUIRE(o->m_project->hasActiveScriptOrderEffect(IEffect::kScriptOrderTypeStandard));
    accessory->setOffscreenPassiveRenderTargetEffectEnabled(main, false);
    CHECK_FALSE(o->m_project->hasActiveScriptOrderEffect(IEffect::kScriptOrderTypeStandard));
    accessory->setOffscreenPassiveRenderTargetEffectEnabled(main, true);
    CHECK(o->m_project->hasActiveScriptOrderEffect(IEffect::kScriptOrderTypeStandard));
    accessory->setVisible(false);
    CHECK_FALSE(o->m_project->hasActiveScriptOrderEffect(IEffect::kScriptOrderTypeStandard));
}

TEST_CASE("effect_main_visibility_survives_offscreen_swaps", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Model *model = o->createModel();
    Accessory *accessory = o->createAccessory();
    o->m_project->addModel(model);
    o->m_project->addAccessory(accessory);
    IDrawable *drawables[] = { model, accessory };
    for (IDrawable *drawable : drawables) {
        const String &main = Effect::kOffscreenOwnerNameMain;
        IEffect *original = drawable->activeEffect();
        REQUIRE(drawable->isOffscreenPassiveRenderTargetEffectEnabled(main));
        drawable->setOffscreenPassiveRenderTargetEffectEnabled(main, false);
        drawable->setActiveEffect(nullptr);
        drawable->setActiveEffect(original);
        CHECK_FALSE(drawable->isOffscreenPassiveRenderTargetEffectEnabled(main));
        CHECK(drawable->findOffscreenPassiveRenderTargetEffect(main) == original);
        drawable->setOffscreenPassiveRenderTargetEffectEnabled(main, true);
        CHECK(drawable->isOffscreenPassiveRenderTargetEffectEnabled(main));
    }
}

TEST_CASE("effect_translucent_accessory_uses_diffuse_alpha_for_culling_and_blending", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    Accessory *accessory = project->createAccessory();
    const char mesh[] = "xof 0303txt 0032\nMesh plane {\n3;\n0;0;0;,\n1;0;0;,\n0;1;0;;\n1;\n3;0,1,2;;\n"
                        "MeshMaterialList {\n1;\n1;\n0;\nMaterial {\n1;1;1;0;;\n1;\n0;0;0;;\n0;0;0;;\n}\n}\n}\n";
    Error error;
    REQUIRE(accessory->load(reinterpret_cast<const nanoem_u8_t *>(mesh), sizeof(mesh) - 1, error));
    accessory->upload();
    project->addAccessory(accessory);
    Effect *fx = context->createSourceEffect(accessory, "effects/particle-accessory.fx");
    REQUIRE(fx);
    nanodxm_rsize_t count = 0;
    auto materials = nanodxmDocumentGetMaterials(accessory->data(), &count);
    REQUIRE(count == 1);
    REQUIRE(nanodxmMaterialGetDiffuse(materials[0]).a == 0.0f);
    REQUIRE(nanodxmMaterialGetEmissive(materials[0]).a == 1.0f);
    auto *technique = static_cast<effect::Technique *>(
        fx->findTechnique(Effect::kPassTypeObject, materials[0], 2, 4, accessory));
    REQUIRE(technique);
    effect::PipelineDescriptor pd;
    technique->overrideObjectPipelineDescription(accessory, pd);
    CHECK(pd.m_body.cull_mode == SG_CULLMODE_NONE);
    CHECK(pd.m_body.colors[0].blend.enabled);
    CHECK(pd.m_body.colors[0].blend.src_factor_rgb == SG_BLENDFACTOR_SRC_ALPHA);
    CHECK(pd.m_body.colors[0].blend.dst_factor_rgb == SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
    effect::RenderState::convertPipeline(dx9rt::kRenderStateAlphaBlendEnable, 0, pd);
    effect::RenderState::convertPipeline(dx9rt::kRenderStateCullMode, 2, pd);
    technique->overrideObjectPipelineDescription(accessory, pd);
    CHECK_FALSE(pd.m_body.colors[0].blend.enabled);
    CHECK(pd.m_body.cull_mode == SG_CULLMODE_BACK);
}

TEST_CASE("effect_accessory_particle_ground_shadow", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Accessory *accessory = o->createAccessory();
    o->m_project->addAccessory(accessory);
    Effect *effect = o->createSourceEffect(accessory, "effects/particle-accessory.fx");
    REQUIRE(effect);
    nanoem_rsize_t numMaterials;
    nanodxm_material_t *const *materials = nanodxmDocumentGetMaterials(accessory->data(), &numMaterials);
    REQUIRE(numMaterials > 0);
    // Reuse one material for the four Subset selections in the effect.
    auto find = [&](const String &type, nanoem_rsize_t index) {
        return effect->findTechnique(type, materials[0], index, 4, accessory);
    };
    REQUIRE(find(Effect::kPassTypeObjectSelfShadow, 0));
    CHECK_FALSE(find(Effect::kPassTypeShadow, 0));
    ITechnique *custom = find(Effect::kPassTypeShadow, 1);
    ITechnique *fallback = find(Effect::kPassTypeShadow, 2);
    REQUIRE(custom);
    REQUIRE(fallback);
    CHECK(custom != fallback);
    CHECK(find(Effect::kPassTypeShadow, 3) == fallback);
}

TEST_CASE("effect_only_ignores_unused_stateless_script_placeholders", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Accessory *accessory = context->createAccessory();
    Project *project = context->m_project;
    project->addAccessory(accessory);
    REQUIRE(context->createSourceEffect(accessory, "effects/unused-pass.fx"));
    const auto &errors = project->effectErrors();
    for (const auto &message : errors) {
        INFO(message.c_str());
        CHECK_FALSE(strstr(message.c_str(), "Placeholder"));
    }
    for (const char *name : { "WithState", "Required", "Automatic" }) {
        bool found = false;
        for (const auto &message : errors) {
            found |= strstr(message.c_str(), name) != nullptr;
        }
        INFO(name);
        CHECK(found);
    }
}

TEST_CASE("effect_empty_shadow_technique_suppresses_the_default_draw", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr o = scope.createProject();
    Model *model = o->createModel();
    o->m_project->addModel(model);
    Effect *effect = o->createSourceEffect(model, "effects/empty-shadow.fx");
    REQUIRE(effect);
    nanoem_rsize_t numMaterials;
    nanoem_model_material_t *const *materials = nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
    REQUIRE(numMaterials > 0);
    ITechnique *object = effect->findTechnique(Effect::kPassTypeObject, materials[0], 0, numMaterials, model);
    REQUIRE(object);
    CHECK(object->execute(model, false) != nullptr);
    object->resetScriptCommandState();
    ITechnique *shadow = effect->findTechnique(Effect::kPassTypeShadow, materials[0], 0, numMaterials, model);
    REQUIRE(shadow);
    CHECK(shadow != object);
    CHECK(shadow->execute(model, false) == nullptr);
    CHECK_FALSE(shadow->hasNextScriptCommand());
}

TEST_CASE("effect_parameters_camera_matrix", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        ICamera *camera = o.get()->m_project->globalCamera();
        Matrix4x4 view, projection;
        camera->getViewTransform(view, projection);
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/camera/matrix.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 6);
        CHECK(extractMatrix(uniformBuffer, "camera_world") == kWorldMatrix);
        CHECK(extractMatrix(uniformBuffer, "camera_view") == view);
        CHECK(extractMatrix(uniformBuffer, "camera_projection") == projection);
        CHECK(extractMatrix(uniformBuffer, "camera_world_view") == view * kWorldMatrix);
        CHECK(extractMatrix(uniformBuffer, "camera_view_projection") == projection * view);
        CHECK(extractMatrix(uniformBuffer, "camera_world_view_projection") == projection * view * kWorldMatrix);
    }
}

TEST_CASE("effect_parameters_camera_transpose_matrix", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        ICamera *camera = o.get()->m_project->globalCamera();
        Matrix4x4 view, projection;
        camera->getViewTransform(view, projection);
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/camera/matrix_transpose.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 6);
        CHECK(extractMatrix(uniformBuffer, "camera_transpose_world") == glm::transpose(kWorldMatrix));
        CHECK(extractMatrix(uniformBuffer, "camera_transpose_view") == glm::transpose(view));
        CHECK(extractMatrix(uniformBuffer, "camera_transpose_projection") == glm::transpose(projection));
        CHECK(extractMatrix(uniformBuffer, "camera_transpose_world_view") == glm::transpose(view * kWorldMatrix));
        CHECK(extractMatrix(uniformBuffer, "camera_transpose_view_projection") == glm::transpose(projection * view));
        CHECK(extractMatrix(uniformBuffer, "camera_transpose_world_view_projection") ==
            glm::transpose(projection * view * kWorldMatrix));
    }
}

TEST_CASE("effect_parameters_camera_inverse_matrix", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        ICamera *camera = o.get()->m_project->globalCamera();
        Matrix4x4 view, projection;
        camera->getViewTransform(view, projection);
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/camera/matrix_inverse.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 6);
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_world") == glm::inverse(kWorldMatrix));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_view") == glm::inverse(view));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_projection") == glm::inverse(projection));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_world_view") == glm::inverse(view * kWorldMatrix));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_view_projection") == glm::inverse(projection * view));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_world_view_projection") ==
            glm::inverse(projection * view * kWorldMatrix));
    }
}

TEST_CASE("effect_parameters_camera_inverse_transpose_matrix", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        ICamera *camera = o.get()->m_project->globalCamera();
        Matrix4x4 view, projection;
        camera->getViewTransform(view, projection);
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/camera/matrix_inverse_transpose.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 6);
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_transpose_world") ==
            glm::transpose(glm::inverse(kWorldMatrix)));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_transpose_view") == glm::transpose(glm::inverse(view)));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_transpose_projection") ==
            glm::transpose(glm::inverse(projection)));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_transpose_world_view") ==
            glm::transpose(glm::inverse(view * kWorldMatrix)));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_transpose_view_projection") ==
            glm::transpose(glm::inverse(projection * view)));
        CHECK(extractMatrix(uniformBuffer, "camera_inverse_transpose_world_view_projection") ==
            glm::transpose(glm::inverse(projection * view * kWorldMatrix)));
    }
}

TEST_CASE("effect_parameters_camera_position_direction", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        ICamera *camera = o.get()->m_project->globalCamera();
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/camera/position_direction.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 4);
        CHECK_THAT(extractVector3(uniformBuffer, "camera_position_3"), Equals(camera->position()));
        CHECK_THAT(extractVector4(uniformBuffer, "camera_position_4"), Equals(Vector4(camera->position(), 1)));
        CHECK_THAT(extractVector3(uniformBuffer, "camera_direction_3"), Equals(camera->direction()));
        CHECK_THAT(extractVector4(uniformBuffer, "camera_direction_4"), Equals(Vector4(camera->direction(), 0)));
    }
}

TEST_CASE("effect_parameters_light_position_direction", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        ILight *light = o.get()->m_project->globalLight();
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/light/position_direction.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 4);
        const Vector3 position(-light->direction());
        const Vector3 normalizedDirection(glm::normalize(light->direction()));
        CHECK_THAT(extractVector3(uniformBuffer, "light_position_3"), Equals(position));
        CHECK_THAT(extractVector4(uniformBuffer, "light_position_4"), Equals(Vector4(position, 0)));
        CHECK_THAT(extractVector3(uniformBuffer, "light_direction_3"), Equals(normalizedDirection));
        CHECK_THAT(extractVector4(uniformBuffer, "light_direction_4"), Equals(Vector4(normalizedDirection, 0)));
    }
}

TEST_CASE("effect_parameters_controlobjects_accessory", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        Effect::NamedByteArrayMap uniformBuffer;
        effectAccessoryEffectPass("effects/parameters/controlobjects/accessory.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 15);
        CHECK(extractFloat(uniformBuffer, "accessory_visible") == 1.0f);
        CHECK(extractFloat(uniformBuffer, "accessory_scaling") == 10.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "accessory_offset_3"), Equals(Vector3(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "accessory_offset_4"), Equals(Vector4(0, 0, 0, 1)));
        // CHECK(extractMatrix(uniformBuffer, "accessory_world_matrix") == Matrix4x4(10));
        CHECK(extractFloat(uniformBuffer, "accessory_x") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "accessory_y") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "accessory_z") == 0.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "accessory_xyz"), Equals(Vector3(0)));
        CHECK(extractFloat(uniformBuffer, "accessory_rx") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "accessory_ry") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "accessory_rz") == 0.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "accessory_rxyz"), Equals(Vector3(0)));
        CHECK(extractFloat(uniformBuffer, "accessory_si") == 10.0f);
        CHECK(extractFloat(uniformBuffer, "accessory_tr") == 1.0f);
    }
}

TEST_CASE("effect_parameters_controlobjects_model", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/controlobjects/model.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 9);
        CHECK(extractFloat(uniformBuffer, "model_visible") == 1.0f);
        CHECK(extractFloat(uniformBuffer, "model_scaling") == 1.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "model_offset_3"), Equals(Vector3(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "model_offset_4"), Equals(Vector4(0, 0, 0, 1)));
        CHECK(extractMatrix(uniformBuffer, "model_world_matrix") == Matrix4x4(1));
        CHECK_THAT(extractVector4(uniformBuffer, "model_bone_3"), Equals(Vector4(0, 0, 0, 1)));
        CHECK_THAT(extractVector4(uniformBuffer, "model_bone_4"), Equals(Vector4(0, 0, 0, 1)));
        CHECK(extractMatrix(uniformBuffer, "model_bone_4x4") == Matrix4x4(1));
        CHECK(extractFloat(uniformBuffer, "model_morph") == 0.0f);
    }
}

TEST_CASE("effect_parameters_controlobjects_no_such_accessory", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        Effect::NamedByteArrayMap uniformBuffer;
        effectAccessoryEffectPass("effects/parameters/controlobjects/no_such_accessory.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 17);
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_visible") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_scaling") == 10.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_accessory_offset_3"), Equals(Vector3(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "no_such_accessory_offset_4"), Equals(Vector4(0, 0, 0, 1)));
        CHECK(extractMatrix(uniformBuffer, "no_such_accessory_world_matrix") == glm::scale(Matrix4x4(1), Vector3(10)));
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_accessory_bone_3"), Equals(Vector3(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "no_such_accessory_bone_4"), Equals(Vector4(0, 0, 0, 1)));
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_x") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_y") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_z") == 0.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_accessory_xyz"), Equals(Vector3(0)));
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_rx") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_ry") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_rz") == 0.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_accessory_rxyz"), Equals(Vector3(0)));
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_si") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_accessory_tr") == 0.0f);
    }
}

TEST_CASE("effect_parameters_controlobjects_no_such_model", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/controlobjects/no_such_model.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 19);
        CHECK(extractFloat(uniformBuffer, "no_such_model_visible") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_model_scaling") == 1.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_model_offset_3"), Equals(Vector3(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "no_such_model_offset_4"), Equals(Vector4(0, 0, 0, 1)));
        CHECK(extractMatrix(uniformBuffer, "no_such_model_world_matrix") == Matrix4x4(1));
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_model_bone_3"), Equals(Vector3(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "no_such_model_bone_4"), Equals(Vector4(0, 0, 0, 1)));
        CHECK(extractMatrix(uniformBuffer, "no_such_model_bone_4x4") == Matrix4x4(1));
        CHECK(extractFloat(uniformBuffer, "no_such_model_morph") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_model_x") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_model_y") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_model_z") == 0.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_model_xyz"), Equals(Vector3(0)));
        CHECK(extractFloat(uniformBuffer, "no_such_model_rx") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_model_ry") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_model_rz") == 0.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "no_such_model_rxyz"), Equals(Vector3(0)));
        CHECK(extractFloat(uniformBuffer, "no_such_model_si") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "no_such_model_tr") == 0.0f);
    }
}

TEST_CASE("effect_parameters_controlobjects_ikbokeh_controller_probe", "[emapp][effect][probe]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        Model *controller = o.get()->m_project->createModel();
        String path(NANOEM_TEST_MME_PATH "/ikBokeh_v020a_SJ/ikBokehController.pmx");
        FileReaderScope reader(o.get()->m_project->translator());
        Error error;
        const URI &fileURI = URI::createFromFilePath(path);
        if (!FileUtils::exists(fileURI)) {
            WARN("ikBokeh controller fixture is not available");
            o.get()->m_project->destroyModel(controller);
            return;
        }
        if (!reader.open(fileURI, error)) {
            WARN(error.reasonConstString());
            o.get()->m_project->destroyModel(controller);
            return;
        }
        ByteArray bytes;
        FileUtils::read(reader, bytes, error);
        controller->setFileURI(fileURI);
        if (!controller->load(bytes, error)) {
            WARN(error.reasonConstString());
            o.get()->m_project->destroyModel(controller);
            return;
        }
        controller->setupAllBindings();
        controller->createAllImages();
        controller->upload();
        Progress progress(o.get()->m_project, 0);
        controller->loadAllImages(progress, error);
        controller->setVisible(true);
        REQUIRE(controller != nullptr);
        INFO(controller->fileURI().absolutePathConstString());
        o.get()->m_project->addModel(controller);
        REQUIRE(o->allModels().size() == 1);
        REQUIRE(o.get()->m_project->findModelByFilename("ikBokehController.pmx") != nullptr);
        Effect::NamedByteArrayMap uniformBuffer;
        effectAccessoryEffectPass("effects/parameters/controlobjects/ikbokeh_probe.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 4);
        CHECK(extractFloat(uniformBuffer, "has_controller") == 1.0f);
        CHECK(extractFloat(uniformBuffer, "test_mode") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "focus_distance") == 0.0f);
        CHECK_THAT(extractVector3(uniformBuffer, "ctrl_position"), Equals(Vector3(0)));
    }
}

TEST_CASE("effect_viewport_pixel_size_tracks_supersampled_scene", "[emapp][effect][viewport]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    project->setSSAAEnabled(true);
    REQUIRE(project->resetAllPasses());
    Effect::NamedByteArrayMap uniforms;
    effectModelEffectPass("effects/parameters/application.fx", context, uniforms);
    CHECK_THAT(extractVector4(uniforms, "viewport_size"), Equals(Vector4(1440, 720, 0, 0)));
    CHECK(project->deviceScaleUniformedViewportImageSize() == Vector2UI16(960, 480));
}

TEST_CASE("effect_capture_writes_fractional_time_uniforms", "[emapp][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    project->setViewportCaptured(true);
    project->seek(30, true);
    project->setUptimeSeconds(42);
    project->seek(30, 0.5f, true);
    Effect::NamedByteArrayMap uniforms;
    effectModelEffectPass("effects/parameters/application.fx", context, uniforms);
    CHECK(extractFloat(uniforms, "time") == Approx(61.0 / 60));
    CHECK(extractFloat(uniforms, "elapsed_time") == Approx(1.0 / 60));
    CHECK(extractFloat(uniforms, "time_sync_in_edit_mode") == Approx(61.0 / 60));
    CHECK(extractFloat(uniforms, "elapsed_time_sync_in_edit_mode") == Approx(1.0 / 60));
    project->setViewportCaptured(false);
}

TEST_CASE("effect_parameters_application", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        o.get()->m_project->setUptimeSeconds(40);
        o.get()->m_project->setUptimeSeconds(42);
        o.get()->m_project->seek(63, true);
        o.get()->m_project->seek(84, true);
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/application.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 9);
        CHECK_THAT(extractVector4(uniformBuffer, "viewport_size"), Equals(Vector4(960, 480, 0, 0)));
        CHECK(extractFloat(uniformBuffer, "time") == 42.0f);
        CHECK(extractFloat(uniformBuffer, "elapsed_time") == 2.0f);
        CHECK(extractFloat(uniformBuffer, "time_sync_in_edit_mode") == 2.8f);
        CHECK(extractFloat(uniformBuffer, "elapsed_time_sync_in_edit_mode") == 0.7f);
        CHECK_THAT(extractVector4(uniformBuffer, "mouse_position"), Equals(Vector4(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "left_mouse_down"), Equals(Vector4(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "middle_mouse_down"), Equals(Vector4(0)));
        CHECK_THAT(extractVector4(uniformBuffer, "right_mouse_down"), Equals(Vector4(0)));
    }
}

TEST_CASE("effect_parameters_builtin_variables", "[emapp][effect]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        Effect::NamedByteArrayMap uniformBuffer;
        effectModelEffectPass("effects/parameters/builtin_variables.fx", o, uniformBuffer);
        CHECK(uniformBuffer.size() == 10);
        CHECK(extractFloat(uniformBuffer, "parthf") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "spadd") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "transp") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "use_texture") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "use_spheremap") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "use_subtexture") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "use_toon") == 1.0f);
        CHECK(extractFloat(uniformBuffer, "opadd") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "VertexCount") == 0.0f);
        CHECK(extractFloat(uniformBuffer, "SubsetCount") == 1.0f);
    }
}
