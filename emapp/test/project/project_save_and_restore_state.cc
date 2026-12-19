/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "./project.h"

#include "emapp/Accessory.h"
#include "emapp/DirectionalLight.h"
#include "emapp/FileUtils.h"
#include "emapp/Grid.h"
#include "emapp/IAudioPlayer.h"
#include "emapp/IFileManager.h"
#include "emapp/Model.h"
#include "emapp/PerspectiveCamera.h"
#include "emapp/ShadowCamera.h"

using namespace nanoem;
using namespace test;

TEST_CASE("project_viewport_supersampling_preserves_output_and_layout", "[emapp][project][viewport]")
{
    TestScope scope;
    ProjectPtr context = scope.createProject();
    Project *project = context->m_project;
    CHECK(project->isSMAAEnabled());
    CHECK_FALSE(project->isSSAAEnabled());
    project->setUniformedViewportImageSizeEnabled(false);
    project->setViewportDevicePixelRatio(1.0f);
    const Vector2UI16 outputSize(641, 359);
    project->resizeUniformedViewportImage(outputSize);
    REQUIRE(project->resetAllPasses());
    CHECK(project->deviceScaleViewportPrimaryImageSize() == outputSize);
    CHECK(project->viewportOutputPass().id == project->viewportPrimaryPass().id);
    project->setSSAAEnabled(true);
    REQUIRE(project->resetAllPasses());
    CHECK(project->logicalScaleUniformedViewportImageSize() == outputSize);
    CHECK(project->deviceScaleViewportPrimaryImageSize() == Vector2UI16(962, 539));
    CHECK(project->viewportOutputPass().id != project->viewportPrimaryPass().id);
    CHECK(project->viewportOutputImage().id != project->viewportPrimaryImage().id);
    sg_pass_desc pass = {};
    REQUIRE(project->getRenderPassDescription(project->viewportOutputPass(), pass));
    CHECK(pass.color_attachments[0].image.id == project->viewportOutputImage().id);
    project->setSMAAEnabled(false);
    CHECK(project->isSSAAEnabled());
    project->setSSAAEnabled(false);
    REQUIRE(project->resetAllPasses());
    CHECK(project->deviceScaleViewportPrimaryImageSize() == outputSize);
    CHECK(project->viewportOutputImage().id == project->viewportPrimaryImage().id);
}

TEST_CASE("project_save_and_restore_should_not_restore_different", "[emapp][project]")
{
    TestScope scope;
    Application *application = scope.application();
    BX_UNUSED_1(application);
    Project::SaveState *state = nullptr;
    ProjectPtr first = scope.createProject();
    Accessory *accessory = first->createAccessory();
    first->m_project->addAccessory(accessory);
    first->m_project->setActiveAccessory(accessory);
    Model *model = first->createModel();
    first->m_project->addModel(model);
    first->m_project->setActiveModel(model);
    first->m_project->saveState(state);
    ProjectPtr second = scope.createProject();
    second->m_project->restoreState(state, false);
    second->m_project->destroyState(state);
    REQUIRE(second->m_project->activeAccessory() == nullptr);
    REQUIRE(second->m_project->activeModel() == nullptr);
}
