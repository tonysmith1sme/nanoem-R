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
#include "emapp/model/Vertex.h"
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

namespace {
void
appendMorphLink(nanoem_model_morph_t *parent, const nanoem_model_morph_t *target, float weight)
{
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *morph = nanoemMutableModelMorphCreateAsReference(parent, &status);
    if (nanoemModelMorphGetType(parent) == NANOEM_MODEL_MORPH_TYPE_FLIP) {
        auto *item = nanoemMutableModelMorphFlipCreate(morph, &status);
        nanoemMutableModelMorphFlipSetMorphObject(item, target);
        nanoemMutableModelMorphFlipSetWeight(item, weight);
        nanoemMutableModelMorphInsertFlipMorphObject(morph, item, -1, &status);
        nanoemMutableModelMorphFlipDestroy(item);
    }
    else {
        auto *item = nanoemMutableModelMorphGroupCreate(morph, &status);
        nanoemMutableModelMorphGroupSetMorphObject(item, target);
        nanoemMutableModelMorphGroupSetWeight(item, weight);
        nanoemMutableModelMorphInsertGroupMorphObject(morph, item, -1, &status);
        nanoemMutableModelMorphGroupDestroy(item);
    }
    nanoemMutableModelMorphDestroy(morph);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
}

model::Vertex *
appendVertexWithOffsets(Model *model, nanoem_model_morph_t *position, nanoem_model_morph_t *uv)
{
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *mm = nanoemMutableModelCreateAsReference(model->data(), &status);
    auto *mv = nanoemMutableModelVertexCreate(model->data(), &status);
    nanoemMutableModelVertexSetType(mv, NANOEM_MODEL_VERTEX_TYPE_BDEF1);
    nanoemMutableModelInsertVertexObject(mm, mv, -1, &status);
    auto *ptr = nanoemMutableModelVertexGetOriginObject(mv);
    auto *vertex = model::Vertex::create();
    vertex->bind(ptr);
    vertex->setupBoneBinding(ptr, model);
    const float offset[] = { 1, 0, 0, 0 };
    auto *pm = nanoemMutableModelMorphCreateAsReference(position, &status);
    auto *p = nanoemMutableModelMorphVertexCreate(pm, &status);
    nanoemMutableModelMorphVertexSetVertexObject(p, ptr);
    nanoemMutableModelMorphVertexSetPosition(p, offset);
    nanoemMutableModelMorphInsertVertexMorphObject(pm, p, -1, &status);
    nanoemMutableModelMorphVertexDestroy(p);
    nanoemMutableModelMorphDestroy(pm);
    auto *um = nanoemMutableModelMorphCreateAsReference(uv, &status);
    auto *u = nanoemMutableModelMorphUVCreate(um, &status);
    nanoemMutableModelMorphUVSetVertexObject(u, ptr);
    nanoemMutableModelMorphUVSetPosition(u, offset);
    nanoemMutableModelMorphInsertUVMorphObject(um, u, -1, &status);
    nanoemMutableModelMorphUVDestroy(u);
    nanoemMutableModelMorphDestroy(um);
    nanoemMutableModelVertexDestroy(mv);
    nanoemMutableModelDestroy(mm);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    model->rebuildAllVertexBuffers(false);
    return vertex;
}
} /* namespace anonymous */

TEST_CASE("model_group_morph_combines_direct_and_shared_weights_once_in_any_order", "[emapp][model][morph]")
{
    TestScope scope;
    auto context = scope.createProject();
    auto *model = context->createModel();
    auto *before = appendMorph(model, "Before", NANOEM_MODEL_MORPH_TYPE_GROUP);
    auto *position = appendMorph(model, "Wink", NANOEM_MODEL_MORPH_TYPE_VERTEX);
    auto *uv = appendMorph(model, "Highlight", NANOEM_MODEL_MORPH_TYPE_TEXTURE);
    auto *after = appendMorph(model, "After", NANOEM_MODEL_MORPH_TYPE_GROUP);
    auto *vertex = appendVertexWithOffsets(model, position, uv);
    for (auto *child : { position, uv }) {
        appendMorphLink(before, child, 0.5f);
        appendMorphLink(after, child, -0.25f);
        model::Morph::cast(child)->setWeight(0.125f);
    }
    model::Morph::cast(before)->setWeight(0.75f);
    model::Morph::cast(after)->setWeight(0.5f);
    for (bool checkDirty : { false, true, true }) {
        model->deformAllMorphs(checkDirty);
        CHECK(bx::simd_x(vertex->m_simd.m_delta) == Approx(0.375f));
        CHECK(bx::simd_x(vertex->m_simd.m_deltaUVA[0]) == Approx(0.375f));
        CHECK(model::Morph::cast(position)->weight() == Approx(0.125f));
        CHECK(model::Morph::cast(position)->effectiveWeight() == Approx(0.375f));
        CHECK(model::Morph::cast(uv)->effectiveWeight() == Approx(0.375f));
        CHECK(model::Morph::cast(uv)->weight() == Approx(0.125f));
    }
    model->markStagingVertexBufferDirty();
    model->updateStagingVertexBuffer();
    model::Morph::cast(before)->setWeight(0);
    model::Morph::cast(after)->setWeight(0);
    model::Morph::cast(uv)->setDirty(false);
    model::Morph::cast(position)->setDirty(false);
    model->deformAllMorphs(true);
    CHECK(bx::simd_x(vertex->m_simd.m_delta) == Approx(0.125f));
    CHECK(bx::simd_x(vertex->m_simd.m_deltaUVA[0]) == Approx(0.125f));
}

TEST_CASE("model_group_morph_edit_preserves_manual_child_and_registers_only_its_input", "[emapp][model][morph]")
{
    TestScope scope;
    auto context = scope.createProject();
    auto *project = context->m_project;
    Model *model = context->createModel();
    nanoem_rsize_t count;
    const auto *materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count > 0);
    auto *material = model::Material::cast(materials[0]);
    const float base = material->base().m_diffuseOpacity;
    auto *opacity = appendOpacityMorph(model, materials[0]);
    auto *group = appendMorph(model, "Blink", NANOEM_MODEL_MORPH_TYPE_GROUP);
    auto *disabled = appendMorph(model, "Inactive", NANOEM_MODEL_MORPH_TYPE_GROUP);
    appendMorphLink(group, opacity, 0.5f);
    appendMorphLink(disabled, opacity, 1.0f);
    project->addModel(model);
    project->setActiveModel(model);
    auto *child = model::Morph::cast(opacity);
    child->setWeight(0.25f);
    DraggingMorphSliderState state(group, model, project, 0);
    for (float value : { 0.5f, 0.0f, 1.0f }) {
        state.deform(value);
        CHECK(child->weight() == Approx(0.25f));
        CHECK(material->color().m_diffuseOpacity == Approx(base * (0.75f - value * 0.5f)));
    }
    state.commit();
    CHECK(child->weight() == Approx(0.25f));
    project->handleUndoAction();
    CHECK(child->weight() == Approx(0.25f));
    CHECK(material->color().m_diffuseOpacity == Approx(base * 0.75f));
    project->handleRedoAction();
    CHECK(child->weight() == Approx(0.25f));
    CHECK(material->color().m_diffuseOpacity == Approx(base * 0.25f));
    CommandRegistrator(project).registerAddMorphKeyframesCommandByAllMorphs(model);
    project->seek(10, true);
    project->update();
    project->seek(0, true);
    project->update();
    CHECK(child->weight() == Approx(0.25f));
    CHECK(material->color().m_diffuseOpacity == Approx(base * 0.25f));
    CHECK_FALSE(child->isDirty());
}

TEST_CASE("model_group_morph_resolves_nested_flips_and_ignores_cycles", "[emapp][model][morph]")
{
    TestScope scope;
    auto context = scope.createProject();
    auto *model = context->createModel();
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *mm = nanoemMutableModelCreateAsReference(model->data(), &status);
    nanoemMutableModelSetFormatType(mm, NANOEM_MODEL_FORMAT_TYPE_PMX_2_1);
    nanoemMutableModelDestroy(mm);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    auto *choice = appendMorph(model, "Choice", NANOEM_MODEL_MORPH_TYPE_FLIP);
    auto *left = appendMorph(model, "Left", NANOEM_MODEL_MORPH_TYPE_VERTEX);
    auto *right = appendMorph(model, "Right", NANOEM_MODEL_MORPH_TYPE_TEXTURE);
    auto *nested = appendMorph(model, "Nested", NANOEM_MODEL_MORPH_TYPE_GROUP);
    auto *group = appendMorph(model, "Blink", NANOEM_MODEL_MORPH_TYPE_GROUP);
    auto *a = appendMorph(model, "CycleA", NANOEM_MODEL_MORPH_TYPE_GROUP);
    auto *b = appendMorph(model, "CycleB", NANOEM_MODEL_MORPH_TYPE_GROUP);
    appendMorphLink(a, b, 1);
    appendMorphLink(b, a, 1);
    appendMorphLink(a, left, 1);
    appendMorphLink(group, choice, 1);
    appendMorphLink(choice, left, 0.25f);
    appendMorphLink(choice, nested, 0.75f);
    appendMorphLink(nested, right, 0.5f);
    model::Morph::cast(a)->setWeight(1);
    auto *vertex = appendVertexWithOffsets(model, left, right);
    for (float value : { 0.5f, 1.0f, 0.0f, 0.5f }) {
        model::Morph::cast(group)->setWeight(value);
        model->deformAllMorphs(true);
        CHECK(model::Morph::cast(choice)->weight() == 0);
        CHECK(model::Morph::cast(choice)->effectiveWeight() == Approx(value));
        CHECK(bx::simd_x(vertex->m_simd.m_delta) == Approx(value == 0.5f ? 0.25f : 0));
        CHECK(bx::simd_x(vertex->m_simd.m_deltaUVA[0]) == Approx(value == 1 ? 0.375f : 0));
    }
}
