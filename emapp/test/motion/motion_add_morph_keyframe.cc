/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/CommandRegistrator.h"
#include "emapp/IMotionKeyframeSelection.h"
#include "emapp/Model.h"

using namespace nanoem;
using namespace test;

TEST_CASE("motion_hidden_controller_keeps_animated_morph_weights", "[emapp][motion][effect]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    Model *controller = context->createModel();
    project->addModel(controller);
    project->setActiveModel(controller);
    nanoem_rsize_t count = 0;
    auto morphs = nanoemModelGetAllMorphObjects(controller->data(), &count);
    REQUIRE(count > 0);
    model::Morph *morph = model::Morph::cast(morphs[0]);
    REQUIRE(morph);
    CommandRegistrator registrator(project);
    controller->setVisible(false);
    registrator.registerAddModelKeyframesCommandByCurrentLocalFrameIndex(controller);
    morph->setWeight(0.08f);
    registrator.registerAddMorphKeyframesCommandByAllMorphs(controller);
    project->seek(10, true);
    project->update();
    morph->setWeight(0.28f);
    registrator.registerAddMorphKeyframesCommandByAllMorphs(controller);
    morph->setWeight(0);
    project->seek(0, true);
    project->update();
    CHECK_FALSE(controller->isVisible());
    CHECK(morph->weight() == Approx(0.08f));
    project->seek(5, true);
    project->update();
    CHECK_FALSE(controller->isVisible());
    CHECK(morph->weight() == Approx(0.18f));
    project->seek(10, true);
    project->update();
    CHECK_FALSE(controller->isVisible());
    CHECK(morph->weight() == Approx(0.28f));

    // The preview can issue several seeks before the next staging buffer upload.
    project->seek(0, true);
    project->seek(8, true);
    CHECK(morph->weight() == Approx(0.24f));
    project->seek(3, 0.5f, true);
    project->update();
    CHECK(morph->weight() == Approx(0.15f));
}

TEST_CASE("motion_add_morph_keyframe", "[emapp][motion]")
{
    TestScope scope;
    {
        ProjectPtr first = scope.createProject();
        Project *project = first->withRecoverable();
        Model *other1Model = first->createModel();
        Model *other2Model = first->createModel();
        Model *activeModel = first->createModel();
        {
            project->addModel(other1Model);
            project->addModel(other2Model);
            project->addModel(activeModel);
            project->setActiveModel(activeModel);
            project->seek(1337, true);
            const nanoem_model_morph_t *firstMorph = TestScope::findRandomMorph(activeModel);
            activeModel->setActiveMorph(firstMorph);
            model::Morph *morph = model::Morph::cast(firstMorph);
            morph->setWeight(0.42f);
        }
        CommandRegistrator registrator(project);
        registrator.registerAddMorphKeyframesCommandByAllMorphs(activeModel);
        const nanoem_unicode_string_t *name =
            nanoemModelMorphGetName(activeModel->activeMorph(), NANOEM_LANGUAGE_TYPE_FIRST_ENUM);
        SECTION("adding morph keyframe")
        {
            CHECK(first->countAllMorphKeyframes(activeModel) == 60);
            CHECK(first->countAllMorphKeyframes(other1Model) == 30);
            CHECK(first->countAllMorphKeyframes(other2Model) == 30);
            const nanoem_motion_morph_keyframe_t *keyframe = first->findMorphKeyframe(activeModel, name, 1337);
            CHECK(keyframe);
            CHECK_FALSE(first->findMorphKeyframe(other1Model, name, 1337));
            CHECK_FALSE(first->findMorphKeyframe(other2Model, name, 1337));
            CHECK(nanoemMotionMorphKeyframeGetWeight(keyframe) == Approx(0.42f));
            CHECK(project->resolveMotion(activeModel)->selection()->contains(keyframe));
            CHECK(project->duration() == 1337);
            CHECK(first->motionDuration(activeModel) == 1337);
            CHECK(first->motionDuration(other1Model) == 0);
            CHECK(first->motionDuration(other2Model) == 0);
            CHECK(project->resolveMotion(activeModel)->isDirty());
            CHECK_FALSE(project->resolveMotion(other1Model)->isDirty());
            CHECK_FALSE(project->resolveMotion(other2Model)->isDirty());
            CHECK_FALSE(scope.hasAnyError());
        }
        project->handleUndoAction();
        SECTION("undo")
        {
            CHECK(first->countAllMorphKeyframes(activeModel) == 30);
            CHECK(first->countAllMorphKeyframes(other1Model) == 30);
            CHECK(first->countAllMorphKeyframes(other2Model) == 30);
            CHECK(project->duration() == project->baseDuration());
            CHECK(first->motionDuration(activeModel) == 0);
            CHECK(first->motionDuration(other1Model) == 0);
            CHECK(first->motionDuration(other2Model) == 0);
            CHECK_FALSE(first->findMorphKeyframe(activeModel, name, 1337));
            CHECK_FALSE(first->findMorphKeyframe(other1Model, name, 1337));
            CHECK_FALSE(first->findMorphKeyframe(other2Model, name, 1337));
            CHECK_FALSE(scope.hasAnyError());
        }
        project->handleRedoAction();
        SECTION("redo")
        {
            CHECK(first->countAllMorphKeyframes(activeModel) == 60);
            CHECK(first->countAllMorphKeyframes(other1Model) == 30);
            CHECK(first->countAllMorphKeyframes(other2Model) == 30);
            const nanoem_motion_morph_keyframe_t *keyframe = first->findMorphKeyframe(activeModel, name, 1337);
            CHECK(keyframe);
            CHECK_FALSE(first->findMorphKeyframe(other1Model, name, 1337));
            CHECK_FALSE(first->findMorphKeyframe(other2Model, name, 1337));
            CHECK(nanoemMotionMorphKeyframeGetWeight(keyframe) == Approx(0.42f));
            CHECK(project->duration() == 1337);
            CHECK(project->resolveMotion(activeModel)->selection()->contains(keyframe));
            CHECK(first->motionDuration(activeModel) == 1337);
            CHECK(first->motionDuration(other1Model) == 0);
            CHECK(first->motionDuration(other2Model) == 0);
            CHECK_FALSE(scope.hasAnyError());
        }
        SECTION("recovery")
        {
            ProjectPtr second = scope.createProject();
            Project *project2 = second.get()->m_project;
            scope.recover(project2);
            Model *activeModel2 = project2->activeModel();
            CHECK(second->countAllMorphKeyframes(activeModel2) == 60);
            const nanoem_motion_morph_keyframe_t *keyframe = second->findMorphKeyframe(activeModel2, name, 1337);
            CHECK(keyframe);
            CHECK(nanoemMotionMorphKeyframeGetWeight(keyframe) == Approx(0.42f));
            CHECK(project2->duration() == 1337);
            CHECK(second->motionDuration(activeModel2) == 1337);
            CHECK_FALSE(scope.hasAnyError());
        }
    }
    SECTION("crash (may not be crashed unless ASAN)")
    {
        {
            ProjectPtr first = scope.createProject();
            Project *project = first->m_project;
            Model *activeModel = first->createModel();
            project->addModel(activeModel);
            project->setBezierCurveAdjustmentEnabled(false);
            project->setActiveModel(activeModel);
            project->seek(1337, true);
            const nanoem_model_morph_t *firstMorph = TestScope::findRandomMorph(activeModel);
            activeModel->setActiveMorph(firstMorph);
            model::Morph *morph = model::Morph::cast(firstMorph);
            morph->setWeight(0.42f);
            CommandRegistrator registrator(project);
            registrator.registerAddMorphKeyframesCommandByAllMorphs(activeModel);
            project->removeModel(activeModel);
            project->destroyModel(activeModel);
        }
        SUCCEED("should not be crashed");
    }
}
