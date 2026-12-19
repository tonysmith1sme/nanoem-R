/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/CommandRegistrator.h"
#include "emapp/Model.h"
#include "emapp/StringUtils.h"
#include "emapp/internal/DraggingMorphState.h"
#include "emapp/model/Material.h"
#include "nanoem/ext/mutable.h"

using namespace nanoem;
using namespace nanoem::internal;
using namespace test;

TEST_CASE("model_dragging_morph", "[emapp][model]")
{
    TestScope scope;
    {
        ProjectPtr o = scope.createProject();
        Project *project = o->withRecoverable();
        Model *activeModel = o->createModel();
        project->addModel(activeModel);
        project->setActiveModel(activeModel);
        nanoem_rsize_t numMorphs;
        nanoem_model_morph_t *const *morphs = nanoemModelGetAllMorphObjects(activeModel->data(), &numMorphs);
        const nanoem_model_morph_t *activeMorph = morphs[0];
        std::unique_ptr<DraggingMorphSliderState> state(
            new DraggingMorphSliderState(activeMorph, activeModel, project, 0.0f));
        state->deform(0.42f);
        SECTION("commit")
        {
            state->commit();
            REQUIRE(model::Morph::cast(activeMorph)->weight() == Approx(0.42f));
        }
        SECTION("undo")
        {
            state->commit();
            project->handleUndoAction();
            REQUIRE(model::Morph::cast(activeMorph)->weight() == Approx(0.0f));
        }
        project->handleRedoAction();
        SECTION("undo and redo")
        {
            state->commit();
            project->handleUndoAction();
            project->handleRedoAction();
            REQUIRE(model::Morph::cast(activeMorph)->weight() == Approx(0.42f));
        }
        SECTION("recovery")
        {
            state->commit();
            project->handleUndoAction();
            project->handleRedoAction();
            ProjectPtr o2 = scope.createProject();
            Project *project2 = o2.get()->m_project;
            scope.recover(project2);
            nanoem_model_morph_t *const *morphs2 =
                nanoemModelGetAllMorphObjects(project2->activeModel()->data(), &numMorphs);
            const nanoem_model_morph_t *activeMorph2 = morphs2[0];
            REQUIRE(model::Morph::cast(activeMorph2)->weight() == Approx(0.42f));
        }
    }
}

namespace {
nanoem_model_morph_t *
appendMorph(Model *model, const char *name, nanoem_model_morph_type_t type)
{
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *project = model->project();
    auto *factory = project->unicodeStringFactory();
    auto *mm = nanoemMutableModelCreateAsReference(model->data(), &status);
    auto *morph = nanoemMutableModelMorphCreate(model->data(), &status);
    StringUtils::UnicodeStringScope scope(factory);
    REQUIRE(StringUtils::tryGetString(factory, name, scope));
    nanoemMutableModelMorphSetName(morph, scope.value(), NANOEM_LANGUAGE_TYPE_JAPANESE, &status);
    nanoemMutableModelMorphSetType(morph, type);
    nanoemMutableModelMorphSetCategory(morph, NANOEM_MODEL_MORPH_CATEGORY_OTHER);
    nanoemMutableModelInsertMorphObject(mm, morph, -1, &status);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    auto *ptr = nanoemMutableModelMorphGetOriginObject(morph);
    auto *object = model::Morph::create();
    object->bind(ptr);
    object->resetLanguage(ptr, factory, project->castLanguage());
    model->addMorphReference(ptr);
    nanoemMutableModelMorphDestroy(morph);
    nanoemMutableModelDestroy(mm);
    return ptr;
}

nanoem_model_morph_t *
appendOpacityMorph(Model *model, const nanoem_model_material_t *target)
{
    auto *ptr = appendMorph(model, "Opacity", NANOEM_MODEL_MORPH_TYPE_MATERIAL);
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *morph = nanoemMutableModelMorphCreateAsReference(ptr, &status);
    auto *item = nanoemMutableModelMorphMaterialCreate(morph, &status);
    nanoemMutableModelMorphMaterialSetMaterialObject(item, target);
    nanoemMutableModelMorphMaterialSetOperationType(item, NANOEM_MODEL_MORPH_MATERIAL_OPERATION_TYPE_MULTIPLY);
    nanoemMutableModelMorphMaterialSetDiffuseOpacity(item, 0.0f);
    nanoemMutableModelMorphInsertMaterialMorphObject(morph, item, -1, &status);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    nanoemMutableModelMorphMaterialDestroy(item);
    nanoemMutableModelMorphDestroy(morph);
    return ptr;
}
} /* namespace anonymous */

TEST_CASE("model_dragging_morph_keeps_keyframed_material_opacity", "[emapp][model][morph]")
{
    TestScope scope;
    auto context = scope.createProject();
    auto *project = context->m_project;
    auto *model = context->createModel();
    nanoem_rsize_t count;
    const auto *materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count > 0);
    auto *material = model::Material::cast(materials[0]);
    const float base = material->base().m_diffuseOpacity;
    REQUIRE(base > 0);
    auto *opacity = model::Morph::cast(appendOpacityMorph(model, materials[0]));
    const auto *blink = nanoemModelGetAllMorphObjects(model->data(), &count)[0];
    project->addModel(model);
    project->setActiveModel(model);
    opacity->setWeight(0.75f);
    CommandRegistrator(project).registerAddMorphKeyframesCommandByAllMorphs(model);
    project->seek(10, true);
    project->update();
    project->seek(0, true);
    project->update();
    REQUIRE_FALSE(opacity->isDirty());
    REQUIRE(material->color().m_diffuseOpacity == Approx(base * 0.25f));
    DraggingMorphSliderState state(blink, model, project, 0);
    for (float weight : { 0.0f, 0.5f, 1.0f }) {
        state.deform(weight);
        CHECK(material->color().m_diffuseOpacity == Approx(base * 0.25f));
        CHECK_FALSE(opacity->isDirty());
    }
    state.commit();
    project->handleUndoAction();
    CHECK(material->color().m_diffuseOpacity == Approx(base * 0.25f));
    project->handleRedoAction();
    CHECK(material->color().m_diffuseOpacity == Approx(base * 0.25f));
}
