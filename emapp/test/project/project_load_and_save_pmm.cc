/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Accessory.h"
#include "emapp/CommandRegistrator.h"
#include "emapp/Effect.h"
#include "emapp/FileUtils.h"
#include "emapp/ICamera.h"
#include "emapp/ILight.h"
#include "emapp/Model.h"
#include "emapp/PhysicsEngine.h"
#include "emapp/Progress.h"
#include "emapp/StringUtils.h"
#include "emapp/internal/project/PMM.h"
#include "emapp/model/Constraint.h"
#include "emapp/model/Material.h"
#include "nanoem/ext/mutable.h"

#include "bx/timer.h"

using namespace nanoem;
using namespace test;

namespace {
struct MaterialPassProbe {
    static MaterialPassProbe *active;
    sg::PFN_sgx_begin_pass m_begin;
    int m_draws = 0, m_clears = 0;

    MaterialPassProbe()
        : m_begin(sg::begin_pass)
    {
        active = this;
        sg::begin_pass = begin;
    }
    ~MaterialPassProbe()
    {
        sg::begin_pass = m_begin;
        active = nullptr;
    }
    static void APIENTRY begin(sg_pass pass, const sg_pass_action *action)
    {
        ++active->m_draws;
        if (action->colors[0].action == SG_ACTION_CLEAR || action->depth.action == SG_ACTION_CLEAR) {
            ++active->m_clears;
        }
        active->m_begin(pass, action);
    }
};
MaterialPassProbe *MaterialPassProbe::active = nullptr;
} /* namespace anonymous */

TEST_CASE("project_load_empty_pmm_should_error", "[emapp][project]")
{
    TestScope scope;
    Error error;
    ProjectPtr first = scope.createProject();
    internal::project::PMM pmm(first->m_project);
    CHECK_FALSE(pmm.load(0, 0, error, nullptr));
    CHECK(error.hasReason());
    CHECK_THAT(error.reasonConstString(), Catch::Equals("Loading PMM error: Invalid signature"));
}

TEST_CASE("project_load_pmm", "[emapp][project][test]")
{
    TestScope scope;
    Error error;
    ProjectPtr first = scope.createProject();
    Project *project = first->m_project;
    project->setFileURI(URI::createFromFilePath("standard.pmm"));
    ByteArray bytes;
    {
        FileReaderScope scope(project->translator());
        Error error;
        scope.open(project->fileURI(), error);
        FileUtils::read(scope, bytes, error);
    }
    internal::project::PMM pmm(project);
    pmm.load(bytes.data(), bytes.size(), error, nullptr);
}

TEST_CASE("project_load_pmm_uses_lone_camera_and_light_keyframes_instead_of_editor_state", "[emapp][project]")
{
    TestScope scope;
    Error error;
    ByteArray bytes;
    const Vector3 lookAt(-0.45f, 17.2f, 0.5f), angle(0.1f, 0.2f, 0.3f);
    const Vector3 color(0.75f, 0.65f, 0.55f), direction(0.25f, -0.5f, 0.35f);
    {
        ProjectPtr first = scope.createProject();
        Project *project = first->m_project;
        CommandRegistrator registrator(project);
        ICamera *camera = project->globalCamera();
        camera->setLookAt(lookAt);
        camera->setAngle(angle);
        camera->setDistance(27);
        camera->setFov(38);
        registrator.registerAddCameraKeyframesCommandByCurrentLocalFrameIndex();
        ILight *light = project->globalLight();
        light->setColor(color);
        light->setDirection(direction);
        registrator.registerAddLightKeyframesCommandByCurrentLocalFrameIndex();
        REQUIRE(project->cameraMotion()->countAllKeyframes() == 1);
        REQUIRE(project->lightMotion()->countAllKeyframes() == 1);
        // PMM stores the editor state separately from the registered values at frame zero.
        camera->setLookAt(Vector3(0));
        camera->setAngle(Vector3(0));
        camera->setDistance(15);
        camera->setFov(30);
        light->setColor(Vector3(0.5f));
        light->setDirection(Vector3(-1));
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    ProjectPtr second = scope.createProject();
    Project *project = second->m_project;
    internal::project::PMM pmm(project);
    REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
    for (auto frame : { 0, 1, 0 }) {
        project->seek(frame, true);
        CHECK_THAT(project->globalCamera()->lookAt(), Equals(lookAt));
        CHECK_THAT(project->globalCamera()->angle(), Equals(angle));
        CHECK(project->globalCamera()->distance() == Approx(27));
        CHECK(project->globalCamera()->fov() == 38);
        CHECK_THAT(project->globalLight()->color(), Equals(color));
        CHECK_THAT(project->globalLight()->direction(), Equals(direction));
    }
}

TEST_CASE("project_load_pmm_gravity_tracks_follow_seeks_and_survive_resaving", "[emapp][project][physics]")
{
    TestScope scope;
    Error error;
    ByteArray bytes;
    const Vector3 down(0, -1, 0), right(1, 0, 0);
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        PhysicsEngine::GravityKeyframeList frames;
        frames.push_back({ 110, right, 9.8f, 20, true });
        frames.push_back({ 0, down, 5.8f, 10, false });
        project->physicsEngine()->setGravityKeyframes(frames);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    for (int i = 0; i < 2; ++i) {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        internal::project::PMM pmm(project);
        REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
        const PhysicsEngine *engine = project->physicsEngine();
        REQUIRE(engine->gravityKeyframes().size() == 2);
        for (auto frame : { 0, 55, 110, 120, 0 }) {
            project->seek(frame, true);
            const float t = frame >= 110 ? 1.0f : frame / 110.0f;
            const Vector3 direction(glm::normalize(glm::mix(down, right, t)));
            CHECK(engine->acceleration() == Approx(5.8f + 4 * t));
            CHECK_THAT(engine->direction(), Equals(direction));
            CHECK(engine->noise() == Approx(10 + 10 * t));
            CHECK(engine->isNoiseEnabled() == (frame >= 110));
            if (engine->isAvailable()) {
                REQUIRE(engine->gravity());
                CHECK_THAT(glm::make_vec3(engine->gravity()), Equals(direction * engine->acceleration()));
            }
        }
        project->seek(55, true);
        bytes.clear();
        REQUIRE(pmm.save(bytes, error));
    }
}

TEST_CASE("project_load_pmm_bone_physics_preserves_enabled_and_disabled", "[emapp][project][physics]")
{
    TestScope scope;
    Error error;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/bone-physics.pmm");
    for (bool enabled : { false, true }) {
        ByteArray bytes;
        {
            ProjectPtr context = scope.createProject();
            Project *project = context->m_project;
            project->setFileURI(uri);
            Model *model = context->createModel();
            project->addModel(model);
            nanoem_rsize_t count;
            auto frames = nanoemMotionGetAllBoneKeyframeObjects(project->resolveMotion(model)->data(), &count);
            REQUIRE(count > 0);
            nanoem_status_t status = NANOEM_STATUS_SUCCESS;
            for (nanoem_rsize_t i = 0; i < count; i++) {
                auto *keyframe = nanoemMutableMotionBoneKeyframeCreateAsReference(frames[i], &status);
                nanoemMutableMotionBoneKeyframeSetPhysicsSimulationEnabled(keyframe, enabled);
                nanoemMutableMotionBoneKeyframeDestroy(keyframe);
            }
            REQUIRE(status == NANOEM_STATUS_SUCCESS);
            internal::project::PMM pmm(project);
            REQUIRE(pmm.save(bytes, error));
        }
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
        REQUIRE(project->allModels()->size() == 1);
        Motion *motion = project->resolveMotion(project->allModels()->front());
        nanoem_rsize_t count;
        auto frames = nanoemMotionGetAllBoneKeyframeObjects(motion->data(), &count);
        REQUIRE(count > 0);
        for (nanoem_rsize_t i = 0; i < count; i++) {
            CHECK((nanoemMotionBoneKeyframeIsPhysicsSimulationEnabled(frames[i]) != 0) == enabled);
        }
    }
}

TEST_CASE("project_load_pmm_restores_ik_switches_at_model_keyframes", "[emapp][project]")
{
    TestScope scope;
    Error error;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/model-ik.pmm");
    ByteArray bytes;
    nanoem_rsize_t count;
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        Model *model = context->createModel();
        project->addModel(model);
        auto *motion = project->resolveMotion(model)->data();
        auto *initial = nanoemMotionFindModelKeyframeObject(motion, 0);
        auto states = nanoemMotionModelKeyframeGetAllConstraintStateObjects(initial, &count);
        REQUIRE(count >= 2);
        nanoem_status_t status = NANOEM_STATUS_SUCCESS;
        auto *mutableMotion = nanoemMutableMotionCreateAsReference(motion, &status);
        auto *next = nanoemMutableMotionModelKeyframeCreate(motion, &status);
        nanoemMutableMotionModelKeyframeSetVisible(next, true);
        for (nanoem_rsize_t i = 0; i < count; i++) {
            auto *state = nanoemMutableMotionModelKeyframeConstraintStateCreateAsReference(states[i], &status);
            nanoemMutableMotionModelKeyframeConstraintStateSetEnabled(state, i % 2 != 0);
            nanoemMutableMotionModelKeyframeConstraintStateDestroy(state);
            auto *other = nanoemMutableMotionModelKeyframeConstraintStateCreateMutable(next, &status);
            nanoemMutableMotionModelKeyframeConstraintStateSetBoneName(
                other, nanoemMotionModelKeyframeConstraintStateGetBoneName(states[i]), &status);
            nanoemMutableMotionModelKeyframeConstraintStateSetEnabled(other, i % 2 == 0);
            nanoemMutableMotionModelKeyframeAddConstraintState(next, other, &status);
            nanoemMutableMotionModelKeyframeConstraintStateDestroy(other);
        }
        nanoemMutableMotionAddModelKeyframe(mutableMotion, next, 10, &status);
        nanoemMutableMotionModelKeyframeDestroy(next);
        nanoemMutableMotionDestroy(mutableMotion);
        REQUIRE(status == NANOEM_STATUS_SUCCESS);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    project->setFileURI(uri);
    internal::project::PMM pmm(project);
    REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
    REQUIRE(project->allModels()->size() == 1);
    Model *model = project->allModels()->front();
    auto *motion = project->resolveMotion(model)->data();
    for (nanoem_frame_index_t frame : { 0, 10, 5 }) {
        project->seek(frame, true);
        auto *keyframe = nanoemMotionFindModelKeyframeObject(motion, frame == 10 ? 10 : 0);
        nanoem_rsize_t numStates;
        auto states = nanoemMotionModelKeyframeGetAllConstraintStateObjects(keyframe, &numStates);
        REQUIRE(numStates == count);
        for (nanoem_rsize_t i = 0; i < numStates; i++) {
            const bool enabled = frame == 10 ? i % 2 == 0 : i % 2 != 0;
            CHECK((nanoemMotionModelKeyframeConstraintStateIsEnabled(states[i]) != 0) == enabled);
            const auto *name = nanoemMotionModelKeyframeConstraintStateGetBoneName(states[i]);
            const auto *constraint = model::Constraint::cast(model->findConstraint(name));
            REQUIRE(constraint);
            CHECK(constraint->isEnabled() == enabled);
        }
    }
}

TEST_CASE("project_load_pmm_static_gravity_is_editable", "[emapp][project][physics]")
{
    TestScope scope;
    Error error;
    ByteArray bytes;
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->physicsEngine()->setAcceleration(0);
        project->physicsEngine()->setDirection(Vector3(1, 0, 0));
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    internal::project::PMM pmm(project);
    REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
    PhysicsEngine *engine = project->physicsEngine();
    CHECK(engine->acceleration() == Approx(0));
    CHECK_THAT(engine->direction(), Equals(Vector3(1, 0, 0)));
    engine->setAcceleration(3.5f);
    engine->apply();
    project->seek(1, true);
    CHECK(engine->acceleration() == Approx(3.5f));
}

TEST_CASE("project_load_pmm_accessory_editor_transform_and_registered_euler_angles", "[emapp][project]")
{
    TestScope scope;
    Error error;
    ByteArray bytes;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/accessory-transform.pmm");
    const Vector3 translation(1.5f, 0, 0.1f), rotation(glm::radians(Vector3(-0.2f, 15, 30)));
    const Vector3 editorTranslation(8, -3, 0.5f), editorRotation(-0.125f, 0.25f, 0.5f);
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        Accessory *accessory = context->createAccessory();
        project->addAccessory(accessory);
        accessory->setTranslation(translation);
        accessory->setOrientation(rotation);
        CommandRegistrator registrator(project);
        registrator.registerAddAccessoryKeyframesCommandByCurrentLocalFrameIndex(accessory);
        accessory->setTranslation(editorTranslation);
        accessory->setOrientation(editorRotation);
        accessory->setScaleFactor(1.25f);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    // Check the actual MMD layout independently of the reader.
    const nanoem_f32_t editorRecord[] = { -0.125f, 0.25f, 0.5f, 1.25f, 8, -3, 0.5f };
    bool found = false;
    for (size_t i = 0; i + sizeof(editorRecord) <= bytes.size(); ++i) {
        if (memcmp(bytes.data() + i, editorRecord, sizeof(editorRecord)) == 0) {
            found = true;
            break;
        }
    }
    REQUIRE(found);
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    project->setFileURI(uri);
    internal::project::PMM pmm(project);
    REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
    REQUIRE(project->allAccessories()->size() == 1);
    const Accessory *accessory = project->allAccessories()->front();
    CHECK_THAT(accessory->translation(), Equals(editorTranslation));
    CHECK_THAT(accessory->orientation(), Equals(editorRotation));
    CHECK(accessory->scaleFactor() == Approx(1.25f));
    project->seek(1, true);
    project->seek(0, true);
    CHECK_THAT(accessory->translation(), Equals(translation));
    // Two conversions between Euler angles and a quaternion introduce small rounding errors.
    CHECK(glm::length(accessory->orientation() - rotation) < 1e-6f);
}

TEST_CASE("project_load_pmm_preserves_portrait_aspect_during_first_layout", "[emapp][project]")
{
    TestScope scope;
    Error error;
    ByteArray bytes;
    const Vector2UI16 portrait(2160, 3840);
    {
        ProjectPtr first = scope.createProject();
        first->m_project->setViewportImageSize(portrait);
        internal::project::PMM pmm(first->m_project);
        REQUIRE(pmm.save(bytes, error));
    }
    ProjectPtr second = scope.createProject();
    Project *project = second->m_project;
    project->setUniformedViewportImageSizeEnabled(true);
    internal::project::PMM pmm(project);
    REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
    project->resizeUniformedViewportLayout(Vector4UI16(0, 0, 900, 512));
    REQUIRE(project->resetAllPasses());
    CHECK(project->logicalScaleUniformedViewportImageSize() == Vector2UI16(288, 512));
    project->resizeUniformedViewportLayout(Vector4UI16(0, 0, 180, 640));
    REQUIRE(project->resetAllPasses());
    CHECK(project->logicalScaleUniformedViewportImageSize() == Vector2UI16(180, 320));
    CHECK(project->viewportImageSize() == portrait);
}

TEST_CASE("project_load_pmm_reconnects_moved_asset_directories_and_emm_bindings", "[emapp][project][effect]")
{
    TestScope scope;
    Error error;
    ByteArray bytes;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/moved-assets.pmm");
    String emmPath(uri.absolutePathByDeletingPathExtension());
    emmPath.append(".emm");
    const URI metadata = URI::createFromFilePath(emmPath);
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        Model *model = context->createModel("effects/main.pmx");
        model->setFileURI(URI::createFromFilePath("D:/missing-project/UserFile/MME/effects/main.pmx"));
        project->addModel(model);
        for (const char *path : { "D:/missing-library/effects/main.x",
                 "D:/missing-library/wrong-directory/main.x", "D:/missing-library/other/test.x",
                 "D:/missing-library/../effects/main.x", "D:/missing-library/./effects/main.x" }) {
            auto *accessory = context->createAccessory();
            accessory->setFileURI(URI::createFromFilePath(path));
            project->addAccessory(accessory);
        }
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
        const char emm[] = "[Object]\nPmd1=D:\\missing-project\\UserFile\\MME\\effects\\main.pmx\n"
                           "Acs2=D:\\missing-library\\effects\\main.x\n"
                           "[Effect]\nPmd1=D:\\missing-library\\effects\\empty-shadow.fx\n"
                           "Acs2=D:\\missing-library\\effects\\parameters\\material\\color.fx\n"
                           "Pmd1[0]=D:\\missing-library\\old-model\\parameters\\material\\alpha_layer.fx\n";
        FileWriterScope writer;
        REQUIRE(writer.open(metadata, error));
        FileUtils::write(writer.writer(), emm, sizeof(emm) - 1, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
    }
    ProjectPtr context = scope.createProject();
    auto *project = context->m_project;
    project->setFileURI(uri);
    internal::project::PMM pmm(project);
    const bool loaded = pmm.load(bytes.data(), bytes.size(), error, nullptr);
    scope.deleteFile(metadata.absolutePathConstString());
    INFO(error.reasonConstString());
    REQUIRE(loaded);
    REQUIRE(project->allModels()->size() == 1);
    REQUIRE(project->allAccessories()->size() == 1);
    const auto *model = project->allModels()->front();
    const auto *accessory = project->allAccessories()->front();
    CHECK(model->fileURI().absolutePath() == String(NANOEM_TEST_FIXTURE_PATH "/effects/main.pmx"));
    CHECK(accessory->fileURI().absolutePath() == String(NANOEM_TEST_FIXTURE_PATH "/effects/main.x"));
    const auto *modelEffect = project->upcastEffect(model->activeEffect());
    const auto *accessoryEffect = project->upcastEffect(accessory->activeEffect());
    REQUIRE(modelEffect);
    REQUIRE(accessoryEffect);
    CHECK(modelEffect->fileURI().lastPathComponent() == String("empty-shadow.fx"));
    CHECK(accessoryEffect->fileURI().lastPathComponent() == String("color.fx"));
    nanoem_rsize_t count;
    const auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count > 0);
    const Effect *subset = model::Material::cast(materials[0])->effect();
    REQUIRE(subset);
    CHECK(subset->fileURI().absolutePath() ==
        String(NANOEM_TEST_FIXTURE_PATH "/effects/parameters/material/alpha_layer.fx"));
    CHECK(project->effectErrors().empty());
}

TEST_CASE("project_load_pmm_resolves_main_and_offscreen_sources_in_order", "[emapp][project][effect]")
{
    TestScope scope;
    Error error;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/import-layers.pmm");
    const URI nativeURI = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/import-layers.nmm");
    ByteArray bytes, nativeBytes, defaultBytes;
    StringList files;
    auto write = [&](const char *name, const void *data, size_t size) {
        String path(NANOEM_TEST_OUTPUT_PATH "/");
        path.append(name);
        FileWriterScope writer;
        REQUIRE(writer.open(URI::createFromFilePath(path), error));
        FileUtils::write(writer.writer(), data, size, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
        files.push_back(path);
        return URI::createFromFilePath(path);
    };
    auto read = [&](const char *name, Project *project) {
        ByteArray data;
        FileReaderScope reader(project->translator());
        String path(NANOEM_TEST_FIXTURE_PATH "/");
        path.append(name);
        REQUIRE(reader.open(URI::createFromFilePath(path), error));
        FileUtils::read(reader, data, error);
        return data;
    };
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        const ByteArray accessoryBytes = read("test.x", project);
        for (const char *name : { "owner.x", "stock.x", "unassigned.x" }) {
            Accessory *accessory = context->createAccessory();
            accessory->setFileURI(write(name, accessoryBytes.data(), accessoryBytes.size()));
            project->addAccessory(accessory);
        }
        const ByteArray modelBytes = read("test.pmx", project);
        Model *model = context->createModel();
        model->setFileURI(write("layer.pmx", modelBytes.data(), modelBytes.size()));
        project->addModel(model);
        model->setEdgeSizeScaleFactor(0.625f);
        const char emm[] = "[Object]\nAcs1 = owner.x\nAcs2 = stock.x\nAcs3 = unassigned.x\nPmd4 = layer.pmx\n"
                           "[Effect]\nDefault = import-default.fx\nAcs1 = import-owner.fx\nAcs2 = none\n"
                           "Pmd4 = none\nPmd4.show = false\nPmd4[0] = import-face.fx\n"
                           "[Effect@Mask]\nOwner = Pmd4@Mask\nAcs2 = import-shadow.fx\n"
                           "Pmd4[0] = missing-subset.fx\nPmd4[0].show = true\n"
                           "[Effect@Mask(1)]\nOwner = Acs1\nAcs2 = hide\nAcs3.show = false\nAcs3 = none\n"
                           "Pmd4[0].show = false\nPmd4[0] = import-mask.fx\nPmd4[99999] = import-face.fx\n"
                           "Pmd4[-1] = hide\nPmd4[bad].show = true\nPmd4[0]x = none\n";
        write("import-layers.emm", emm, sizeof(emm) - 1);
        const char valid[] = "float4 vs(float4 p:POSITION):POSITION{return p;}\n"
                             "float4 ps():COLOR0{return 1;}\n"
                             "technique T<string Script=\"RenderColorTarget0=;Pass=P;\";>"
                             "{pass P{VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps();}}";
        const char owner[] = "shared texture2D Mask: OFFSCREENRENDERTARGET <\n"
                             "string DefaultEffect = \"self = hide; * = import-passive.fx;\"; >;\n"
                             "sampler2D MaskSampler = sampler_state { Texture = <Mask>; };\n"
                             "float4 vs(float4 p:POSITION):POSITION{return p;}\n"
                             "float4 ps():COLOR0{return tex2D(MaskSampler, float2(0,0));}\n"
                             "technique T{pass P{VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps();}}";
        write("import-owner.fx", owner, sizeof(owner) - 1);
        // The child declares its own private Mask despite the shared parent target.
        const size_t prefix = sizeof("shared ") - 1;
        write("import-passive.fx", owner + prefix, sizeof(owner) - 1 - prefix);
        for (const char *name :
            { "stock.fx", "import-default.fx", "import-shadow.fx", "import-face.fx", "import-mask.fx" }) {
            write(name, valid, sizeof(valid) - 1);
        }
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        internal::project::PMM pmm(project);
        const bool loaded = pmm.load(bytes.data(), bytes.size(), error, nullptr);
        INFO(error.reasonConstString());
        REQUIRE(loaded);
        REQUIRE(project->allAccessories()->size() == 3);
        REQUIRE(project->allModels()->size() == 1);
        Accessory *owner = project->findAccessoryByURI(URI::createFromFilePath(files[0]));
        Accessory *stock = project->findAccessoryByURI(URI::createFromFilePath(files[1]));
        Accessory *unassigned = project->findAccessoryByURI(URI::createFromFilePath(files[2]));
        Model *model = project->allModels()->front();
        REQUIRE(owner);
        REQUIRE(stock);
        REQUIRE(unassigned);
        CHECK(model->edgeSizeScaleFactor() == Approx(0.625f));
        project->seek(1, true);
        project->seek(0, true);
        CHECK(model->edgeSizeScaleFactor() == Approx(0.625f));
        auto name = [&](IEffect *fx) {
            Effect *effect = project->upcastEffect(fx);
            return effect ? effect->fileURI().lastPathComponent() : String();
        };
        CHECK(name(owner->activeEffect()) == String("import-owner.fx"));
        CHECK(name(stock->activeEffect()).empty());
        CHECK(name(unassigned->activeEffect()) == String("import-default.fx"));
        CHECK(name(model->activeEffect()).empty());
        CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled("Main"));
        CHECK_FALSE(owner->isOffscreenPassiveRenderTargetEffectEnabled("Mask"));
        CHECK_FALSE(stock->isOffscreenPassiveRenderTargetEffectEnabled("Mask"));
        String nested = Project::nestedOffscreenPrefix(model, "Mask");
        nested.append("Mask");
        CHECK(name(stock->findOffscreenPassiveRenderTargetEffect(nested)) == String("import-shadow.fx"));
        CHECK(project->isEffectLogVisible());
        REQUIRE(project->effectErrors().size() == 1);
        CHECK(strstr(project->effectErrors().front().c_str(), "missing-subset.fx") != nullptr);
        CHECK_FALSE(unassigned->isOffscreenPassiveRenderTargetEffectEnabled("Mask"));
        CHECK(unassigned->findOffscreenPassiveRenderTargetEffect("Mask"));
        CHECK(model->isOffscreenPassiveRenderTargetEffectEnabled("Mask"));
        CHECK(name(model->findOffscreenPassiveRenderTargetEffect("Mask")) == String("import-passive.fx"));
        nanoem_rsize_t numMaterials = 0;
        auto materials = nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
        REQUIRE(numMaterials == 1);
        model::Material *material = model::Material::cast(materials[0]);
        REQUIRE(material);
        CHECK(name(material->effect()) == String("import-face.fx"));
        CHECK(material->effectBinding("Main").m_enabled);
        CHECK(name(material->effectBinding("Mask").m_effect) == String("import-mask.fx"));
        CHECK_FALSE(material->effectBinding("Mask").m_enabled);
        const auto &fallback = material->effectBinding(nested);
        CHECK(fallback.m_enabled);
        CHECK_FALSE(fallback.m_effect);
        CHECK(fallback.m_useDefault);
        CHECK(material->effectBindings().size() == 3);
        project->attachModelMaterialEffect(material, nested, nullptr);
        CHECK_FALSE(material->effectBinding(nested).m_useDefault);
        project->attachModelMaterialEffect(material, nested, material->effect());
        stock->setOffscreenPassiveRenderTargetEffectEnabled(nested, false);
        project->setFileURI(nativeURI);
        REQUIRE(project->saveAsBinary(nativeBytes, Project::kBinaryFormatNative, error));
        project->attachModelMaterialEffect(material, nested, nullptr);
        project->attachModelMaterialEffect(material, "Mask", nullptr, true);
        material->setEffectEnabled("Main", false);
        REQUIRE(project->saveAsBinary(defaultBytes, Project::kBinaryFormatNative, error));
        project->attachModelMaterialEffect(material, "Mask", material->effect());
        CHECK_FALSE(material->effectBinding("Mask").m_enabled);
        CHECK(material->effectBinding("Mask").m_effect == material->effect());
        project->releaseAllOffscreenRenderTarget(project->upcastEffect(owner->activeEffect()));
        CHECK(material->effectBinding("Mask").m_enabled);
        CHECK_FALSE(material->effectBinding("Mask").m_effect);
        CHECK(name(material->effect()) == String("import-face.fx"));
        CHECK(material->effectBindings().size() == 1);
    }
    for (bool useDefault : { false, true }) {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(nativeURI);
        const bool loaded = project->loadFromBinary(
            useDefault ? defaultBytes : nativeBytes, Project::kBinaryFormatNative, error, nullptr);
        INFO(error.reasonConstString());
        REQUIRE(loaded);
        REQUIRE(project->allModels()->size() == 1);
        Model *model = project->allModels()->front();
        nanoem_rsize_t numMaterials = 0;
        auto materials = nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
        REQUIRE(numMaterials == 1);
        model::Material *material = model::Material::cast(materials[0]);
        REQUIRE(material);
        REQUIRE(material->effect());
        CHECK(material->effect()->fileURI().lastPathComponent() == String("import-face.fx"));
        CHECK(material->effectBinding("Main").m_enabled == !useDefault);
        Accessory *stock = project->findAccessoryByURI(URI::createFromFilePath(files[1]));
        REQUIRE(stock);
        // The adjacent stock.fx must not supersede the original EMM's explicit "none".
        CHECK_FALSE(project->upcastEffect(stock->activeEffect()));
        CHECK(stock->isOffscreenPassiveRenderTargetEffectEnabled("Main"));
        CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled("Main"));
        String nested = Project::nestedOffscreenPrefix(model, "Mask");
        nested.append("Mask");
        const Effect *shadow = project->upcastEffect(stock->findOffscreenPassiveRenderTargetEffect(nested));
        REQUIRE(shadow);
        CHECK(shadow->fileURI().lastPathComponent() == String("import-shadow.fx"));
        CHECK_FALSE(stock->isOffscreenPassiveRenderTargetEffectEnabled(nested));
        CHECK(material->effectBinding(nested).m_effect == (useDefault ? nullptr : material->effect()));
        const auto &mask = material->effectBinding("Mask");
        CHECK_FALSE(mask.m_enabled);
        CHECK(mask.m_useDefault == useDefault);
        if (useDefault) {
            CHECK_FALSE(mask.m_effect);
        }
        else {
            REQUIRE(mask.m_effect);
            CHECK(mask.m_effect->fileURI().lastPathComponent() == String("import-mask.fx"));
        }
        // Restoring a material's RenderColorTarget0= must not erase previously drawn subsets.
        model->setVisible(true);
        model->setOffscreenPassiveRenderTargetEffectEnabled("Main", true);
        project->setCurrentRenderPass(project->viewportPrimaryPass());
        project->flushAllCommandBuffers();
        MaterialPassProbe probe;
        model->draw(IDrawable::kDrawTypeColor);
        project->flushAllCommandBuffers();
        CHECK(probe.m_clears == 0);
        CHECK((probe.m_draws > 0) == !useDefault);
    }
    for (const String &file : files) {
        scope.deleteFile(file.c_str());
    }
}

#if BX_PLATFORM_WINDOWS
TEST_CASE("project_load_pmm_prefers_original_paths_then_longest_decoded_suffix", "[emapp][project][effect]")
{
    TestScope scope;
    Error error;
    String root;
    StringUtils::format(root, NANOEM_TEST_OUTPUT_PATH "/moved-%lld", static_cast<long long>(bx::getHPCounter()));
    StringList files, directories;
    auto mkdir = [&](const char *suffix) {
        String path(root);
        path.append(suffix);
        MutableWideString wide;
        StringUtils::getWideCharString(path.c_str(), wide);
        REQUIRE(CreateDirectoryW(wide.data(), nullptr));
        directories.push_back(path);
    };
    mkdir("");
    mkdir("/effects");
    mkdir(u8"/\u6ee4\u955c");
    mkdir(u8"/\u6ee4\u955c/effects");
    auto write = [&](const char *suffix, const void *data, size_t size) {
        String path(root);
        path.append(suffix);
        FileWriterScope writer;
        REQUIRE(writer.open(URI::createFromFilePath(path), error));
        FileUtils::write(writer.writer(), data, size, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
        files.push_back(path);
    };
    String projectPath(root);
    projectPath.append("/test.pmm");
    const URI uri = URI::createFromFilePath(projectPath);
    ByteArray bytes;
    {
        auto context = scope.createProject();
        auto *project = context->m_project;
        project->setFileURI(uri);
        FileReaderScope reader(project->translator());
        REQUIRE(reader.open(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/effects/main.x"), error));
        ByteArray data;
        FileUtils::read(reader, data, error);
        write("/effects/main.x", data.data(), data.size());
        write(u8"/\u6ee4\u955c/effects/main.x", data.data(), data.size());
        for (const char *path : { NANOEM_TEST_FIXTURE_PATH "/effects/main.x", "D:/missing/ABCX/effects/main.x" }) {
            auto *object = context->createAccessory();
            object->setFileURI(URI::createFromFilePath(path));
            project->addAccessory(object);
        }
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
        // Shift-JIS and GBK both leave a valid suffix, but only GBK preserves the parent directory.
        const char old[] = "ABCX\\effects\\main.x";
        const char gbk[] = "\xc2\xcb\xbe\xb5\\effects\\main.x";
        bool replaced = false;
        for (size_t i = 0; i + sizeof(old) <= bytes.size(); ++i) {
            if (memcmp(bytes.data() + i, old, sizeof(old)) == 0) {
                memcpy(bytes.data() + i, gbk, sizeof(gbk));
                replaced = true;
                break;
            }
        }
        REQUIRE(replaced);
    }
    auto context = scope.createProject();
    auto *project = context->m_project;
    project->setFileURI(uri);
    internal::project::PMM pmm(project);
    const bool loaded = pmm.load(bytes.data(), bytes.size(), error, nullptr);
    for (const String &file : files) {
        scope.deleteFile(file.c_str());
    }
    while (!directories.empty()) {
        MutableWideString wide;
        StringUtils::getWideCharString(directories.back().c_str(), wide);
        CHECK(RemoveDirectoryW(wide.data()));
        directories.pop_back();
    }
    REQUIRE(loaded);
    REQUIRE(project->allAccessories()->size() == 2);
    CHECK(project->findAccessoryByURI(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/effects/main.x")));
    CHECK(project->findAccessoryByURI(URI::createFromFilePath(files[1])));
}

TEST_CASE("project_load_pmm_resolves_mixed_encodings_per_emm_material_path", "[emapp][project][effect]")
{
    TestScope scope;
    Error error;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/mixed-encodings.pmm");
    const char *models[] = { "eye-gbk.pmx", "eye-sjis.pmx", "eye-utf8.pmx", "duplicate.pmx" };
    const char *sources[] = { "\xe6\x9e\x9c\xe5\x86\xbb\xe7\x9c\xbcMME.fx", "\xe7\x9e\xb3.fx",
        "\xe7\x9c\xbc\xe7\x99\xbd.fx", "duplicate.fx" };
    const char emm[] = "[Object]\nPmd1=\xce\xd2\xcf\xeb\xca\xbd" "1.pmx\nPmd2=eye-sjis.pmx\nPmd3=eye-utf8.pmx\n"
                       "Pmd4=duplicate.pmx\n"
                       "[Effect]\nPmd1[0]=\xb9\xfb\xb6\xb3\xd1\xdbMME.fx\nPmd2[0]=\x93\xb5.fx\n"
                       "Pmd3[0]=\xe7\x9c\xbc\xe7\x99\xbd.fx\n"
                       "Pmd1=\xce\xd2\xcf\xeb\xca\xbd-missing.fx\nPmd2=\x93\xb5-missing.fx\n"
                       "Pmd3=\xe7\x9c\xbc\xe7\x99\xbd-missing.fx\n"
                       "Pmd4=\xce\xd2\xcf\xeb\xca\xbd-missing.fx\nPmd4[0]=duplicate.fx\n";
    const char fx[] = "float4 vs(float4 p:POSITION):POSITION{return p;}\n"
                      "float4 ps():COLOR0{return 1;}\n"
                      "technique T{pass P{VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps();}}";
    ByteArray bytes;
    StringList files;
    auto write = [&](const char *name, const void *data, size_t size) {
        String path(NANOEM_TEST_OUTPUT_PATH "/");
        path.append(name);
        const URI file = URI::createFromFilePath(path);
        FileWriterScope writer;
        REQUIRE(writer.open(file, error));
        FileUtils::write(writer.writer(), data, size, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
        files.push_back(path);
        return file;
    };
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        FileReaderScope reader(project->translator());
        REQUIRE(reader.open(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/test.pmx"), error));
        ByteArray data;
        FileUtils::read(reader, data, error);
        for (size_t i = 0; i < BX_COUNTOF(models); i++) {
            Model *model = context->createModel();
            model->setFileURI(write(models[i], data.data(), data.size()));
            project->addModel(model);
            write(sources[i], fx, sizeof(fx) - 1);
        }
        write("mixed-encodings.emm", emm, sizeof(emm) - 1);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
        // Simulate a GBK writer. This byte sequence cannot round-trip through CP932.
        const char encoded[] = "\xce\xd2\xcf\xeb\xca\xbd" "1.pmx";
        const char original[] = "eye-gbk.pmx";
        bool replaced = false;
        for (size_t i = 0; i + sizeof(original) <= bytes.size(); ++i) {
            if (memcmp(bytes.data() + i, original, sizeof(original)) == 0) {
                memcpy(bytes.data() + i, encoded, sizeof(encoded));
                replaced = true;
                break;
            }
        }
        REQUIRE(replaced);
        write("\xe6\x88\x91\xe6\x83\xb3\xe5\xbc\x8f" "1.pmx", data.data(), data.size());
    }
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        internal::project::PMM pmm(project);
        struct Diagnostics : Project::IDiagnostics {
            void addNotFoundFileURI(const URI &file) NANOEM_DECL_OVERRIDE
            {
                m_paths.push_back(file.lastPathComponent());
            }
            void addDigestMismatchFileURI(const URI &) NANOEM_DECL_OVERRIDE
            {
            }
            StringList m_paths;
        } diagnostics;
        REQUIRE(pmm.load(bytes.data(), bytes.size(), error, &diagnostics));
        REQUIRE(diagnostics.m_paths.size() == 3);
        REQUIRE(project->effectErrors().size() == 3);
        const char *missing[] = { u8"\u6211\u60f3\u5f0f-missing.fx", u8"\u77b3-missing.fx", u8"\u773c\u767d-missing.fx" };
        for (const char *path : missing) {
            INFO(path);
            int count = 0;
            for (const String &message : project->effectErrors()) {
                count += strstr(message.c_str(), path) != nullptr;
            }
            CHECK(count == 1);
            count = 0;
            for (const String &entry : diagnostics.m_paths) {
                count += entry == String(path);
            }
            CHECK(count == 1);
        }
        REQUIRE(project->allModels()->size() == BX_COUNTOF(models));
        for (size_t i = 0; i < BX_COUNTOF(models); i++) {
            INFO(models[i]);
            Model *model = project->findModelByURI(URI::createFromFilePath(files[i == 0 ? files.size() - 1 : i * 2]));
            REQUIRE(model);
            nanoem_rsize_t numMaterials;
            auto materials = nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
            REQUIRE(numMaterials == 1);
            const Effect *effect = model::Material::cast(materials[0])->effect();
            CHECK(effect);
            if (effect) {
                CHECK(effect->fileURI().lastPathComponent() == String(sources[i]));
            }
        }
    }
    for (const String &file : files) {
        scope.deleteFile(file.c_str());
    }
}
#endif

TEST_CASE("project_load_pmm_keeps_repeated_offscreen_owners_independent", "[emapp][project][effect]")
{
    TestScope scope;
    Error error;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/two-owners.pmm");
    ByteArray bytes;
    const char emm[] = "[Object]\nAcs1=" NANOEM_TEST_FIXTURE_PATH "/test.x\n"
                       "Acs2=" NANOEM_TEST_FIXTURE_PATH "/test.x\nPmd3=" NANOEM_TEST_FIXTURE_PATH "/test.pmx\n"
                       "[Effect]\nAcs1=two-owners.fx\nAcs2=two-owners.fx\nPmd3=none\n"
                       "[Effect@Mask(1)]\nOwner=Acs2\nPmd3=none\n"
                       "[Effect@Mask]\nOwner=Acs1\nPmd3=none\nPmd3.show=false\nPmd3[0].show=false\n";
    const char source[] = "texture2D Mask: OFFSCREENRENDERTARGET < string DefaultEffect=\"self=hide;*=none;\"; >;\n"
                          "sampler2D s = sampler_state { Texture = <Mask>; };\n"
                          "float4 vs(float4 p:POSITION):POSITION{return p;}\n"
                          "float4 ps():COLOR0{return tex2D(s, float2(0,0));}\n"
                          "technique T{pass P{VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps();}}";
    StringList files;
    auto write = [&](const char *name, const void *data, size_t size) {
        String path(NANOEM_TEST_OUTPUT_PATH "/");
        path.append(name);
        FileWriterScope writer;
        REQUIRE(writer.open(URI::createFromFilePath(path), error));
        FileUtils::write(writer.writer(), data, size, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
        files.push_back(path);
        return URI::createFromFilePath(path);
    };
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        for (int i = 0; i < 2; ++i) {
            project->addAccessory(context->createAccessory());
        }
        project->addModel(context->createModel());
        write("two-owners.emm", emm, sizeof(emm) - 1);
        write("two-owners.fx", source, sizeof(source) - 1);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.load(bytes.data(), bytes.size(), error, nullptr));
        REQUIRE(project->effectErrors().empty());
        REQUIRE(project->allAccessories()->size() == 2);
        REQUIRE(project->allModels()->size() == 1);
        Accessory *first = project->allAccessories()->front(), *second = project->allAccessories()->back();
        Model *model = project->allModels()->front();
        nanoem_rsize_t count = 0;
        auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
        REQUIRE(count == 1);
        model::Material *material = model::Material::cast(materials[0]);
        REQUIRE(material);
        auto check = [&]() {
            Effect *a = project->resolveEffect(first), *b = project->resolveEffect(second);
            REQUIRE(a);
            REQUIRE(b);
            REQUIRE(a != b);
            effect::OffscreenRenderTargetOptionList left, right;
            a->getAllOffscreenRenderTargetOptions(left);
            b->getAllOffscreenRenderTargetOptions(right);
            REQUIRE(left.size() == 1);
            REQUIRE(right.size() == 1);
            CHECK(left.front().m_name == String("Mask"));
            CHECK(right.front().m_name == String("Mask(1)"));
            CHECK(left.front().m_colorImage.id != right.front().m_colorImage.id);
            CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled("Mask"));
            CHECK(model->isOffscreenPassiveRenderTargetEffectEnabled("Mask(1)"));
            CHECK_FALSE(material->effectBinding("Mask").m_enabled);
            CHECK(material->effectBinding("Mask(1)").m_enabled);
        };
        check();
        Progress progress(project, 0);
        REQUIRE(project->reloadDrawableEffect(second, progress, error));
        check();
        project->releaseAllOffscreenRenderTarget(project->resolveEffect(second));
        CHECK_FALSE(model->findOffscreenPassiveRenderTargetEffect("Mask(1)"));
        CHECK(model->findOffscreenPassiveRenderTargetEffect("Mask"));
        CHECK_FALSE(material->effectBinding("Mask").m_enabled);
    }
    for (const String &file : files) {
        scope.deleteFile(file.c_str());
    }
}

TEST_CASE("project_load_pmm_continues_after_an_invalid_effect_constructor", "[emapp][project][effect]")
{
    TestScope scope;
    Error error;
    const URI uri = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/partial-effects.pmm");
    ByteArray bytes;
    StringList files;
    auto write = [&](const char *name, const void *data, size_t size) {
        String path(NANOEM_TEST_OUTPUT_PATH "/");
        path.append(name);
        FileWriterScope writer;
        REQUIRE(writer.open(URI::createFromFilePath(path), error));
        FileUtils::write(writer.writer(), data, size, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
        files.push_back(path);
        return URI::createFromFilePath(path);
    };
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        ByteArray accessoryBytes;
        FileReaderScope reader(project->translator());
        REQUIRE(reader.open(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/test.x"), error));
        FileUtils::read(reader, accessoryBytes, error);
        for (const char *name : { "short-vector.x", "next-vector.x" }) {
            Accessory *accessory = context->createAccessory();
            accessory->setFileURI(write(name, accessoryBytes.data(), accessoryBytes.size()));
            project->addAccessory(accessory);
        }
        const char emm[] = "[Object]\nA0=short-vector.x\nA1=next-vector.x\n"
                           "[Effect]\nA0=short-vector.fx\nA1=next-vector.fx\n";
        write("partial-effects.emm", emm, sizeof(emm) - 1);
        const char invalid[] = "float2 uv; float4 vs(float4 p:POSITION):POSITION{return p;}\n"
                               "float4 ps():COLOR0{return float4(uv, 1);}\n"
                               "technique T{pass P{VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps();}}";
        const char valid[] = "float4 vs(float4 p:POSITION):POSITION{return p;}\n"
                             "float4 ps():COLOR0{return 1;}\n"
                             "technique T{pass P{VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps();}}";
        write("short-vector.fx", invalid, sizeof(invalid) - 1);
        write("next-vector.fx", valid, sizeof(valid) - 1);
        internal::project::PMM pmm(project);
        REQUIRE(pmm.save(bytes, error));
    }
    {
        ProjectPtr context = scope.createProject();
        Project *project = context->m_project;
        project->setFileURI(uri);
        internal::project::PMM pmm(project);
        const bool loaded = pmm.load(bytes.data(), bytes.size(), error, nullptr);
        INFO(error.reasonConstString());
        REQUIRE(loaded);
        REQUIRE(project->allAccessories()->size() == 2);
        Accessory *first = project->findAccessoryByURI(URI::createFromFilePath(files[0]));
        Accessory *second = project->findAccessoryByURI(URI::createFromFilePath(files[1]));
        REQUIRE(first);
        REQUIRE(second);
        CHECK_FALSE(project->upcastEffect(first->activeEffect()));
        REQUIRE(project->upcastEffect(second->activeEffect()));
        CHECK(project->upcastEffect(second->activeEffect())->fileURI().lastPathComponent() == String("next-vector.fx"));
    }
    for (const String &file : files) {
        scope.deleteFile(file.c_str());
    }
}
