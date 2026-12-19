/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Model.h"
#include "emapp/internal/SkinningMorphData.h"
#include "emapp/model/Vertex.h"
#include "nanoem/ext/mutable.h"

using namespace nanoem;

TEST_CASE("model_is_loadable", "[emapp][model]")
{
    CHECK(Model::isLoadableExtension("pmd"));
    CHECK(Model::isLoadableExtension("pmx"));
    CHECK(Model::isLoadableExtension("Pmd"));
    CHECK(Model::isLoadableExtension("Pmx"));
    CHECK(Model::isLoadableExtension("PMD"));
    CHECK(Model::isLoadableExtension("PMX"));
}

TEST_CASE("model_ground_shadow_toggle_is_independent_of_shadow_mapping", "[emapp][model][shadow]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Model *model = context->createModel();
    for (bool shadowMap : { true, false }) {
        model->setShadowMapEnabled(shadowMap);
        model->setGroundShadowEnabled(!shadowMap);
        CHECK(model->isGroundShadowEnabled() == !shadowMap);
        model->setGroundShadowEnabled(shadowMap);
        CHECK(model->isGroundShadowEnabled() == shadowMap);
        CHECK(model->isShadowMapEnabled() == shadowMap);
    }
}

TEST_CASE("model_vertex_edge_combines_material_and_vertex_scale_once", "[emapp][model]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Model *model = context->createModel();
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *mv = nanoemMutableModelVertexCreate(model->data(), &status);
    auto *mm = nanoemMutableModelMaterialCreate(model->data(), &status);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    nanoemMutableModelVertexSetEdgeSize(mv, 0.5f);
    nanoemMutableModelMaterialSetEdgeSize(mm, 0.6f);
    auto *vertexPtr = nanoemMutableModelVertexGetOriginObject(mv);
    auto *materialPtr = nanoemMutableModelMaterialGetOriginObject(mm);
    model::Vertex *vertex = model::Vertex::create();
    vertex->bind(vertexPtr);
    CHECK(bx::simd_x(vertex->m_simd.m_info) == Approx(0.5f));
    vertex->setMaterial(materialPtr);
    CHECK(bx::simd_x(vertex->m_simd.m_info) == Approx(0.3f));
    vertex->setMaterial(materialPtr);
    vertex->initialize(vertexPtr);
    CHECK(bx::simd_x(vertex->m_simd.m_info) == Approx(0.3f));
    nanoemMutableModelMaterialSetEdgeSize(mm, 0);
    vertex->initialize(vertexPtr);
    CHECK(bx::simd_x(vertex->m_simd.m_info) == 0);
    nanoemMutableModelMaterialSetEdgeSize(mm, 1.6f);
    vertex->initialize(vertexPtr);
    CHECK(bx::simd_x(vertex->m_simd.m_info) == Approx(0.8f));
    vertex->setMaterial(nullptr);
    CHECK(bx::simd_x(vertex->m_simd.m_info) == Approx(0.5f));
    CHECK(nanoemModelVertexGetEdgeSize(vertexPtr) == Approx(0.5f));
    nanoemMutableModelVertexDestroy(mv);
    nanoemMutableModelMaterialDestroy(mm);
}

TEST_CASE("model_vertex_edge_refreshes_after_reassigning_faces", "[emapp][model]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Model *model = context->createModel();
    model->updateStagingVertexBuffer();
    CHECK_FALSE(model->isStagingVertexBufferDirty());
    model->setEdgeSizeScaleFactor(model->edgeSizeScaleFactor() + 0.25f);
    CHECK(model->isStagingVertexBufferDirty());

    nanoem_rsize_t numMaterials;
    auto materials = nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
    REQUIRE(numMaterials == 1);
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *mm = nanoemMutableModelCreateAsReference(model->data(), &status);
    auto *material = nanoemMutableModelMaterialCreateAsReference(materials[0], &status);
    nanoemMutableModelMaterialSetEdgeSize(material, 0.6f);
    nanoemMutableModelMaterialSetNumVertexIndices(material, 3);
    nanoemMutableModelMaterialDestroy(material);
    model::Vertex *vertices[4];
    for (auto &vertex : vertices) {
        auto *mv = nanoemMutableModelVertexCreate(model->data(), &status);
        nanoemMutableModelVertexSetEdgeSize(mv, 0.5f);
        nanoemMutableModelInsertVertexObject(mm, mv, -1, &status);
        vertex = model::Vertex::create();
        vertex->bind(nanoemMutableModelVertexGetOriginObject(mv));
        nanoemMutableModelVertexDestroy(mv);
    }
    const nanoem_u32_t original[] = { 0, 1, 2 }, changed[] = { 3, 1, 2 };
    for (const auto *indices : { original, changed, original }) {
        nanoemMutableModelSetVertexIndices(mm, indices, 3, &status);
        model->rebuildIndexBuffer();
        CHECK(vertices[indices[0]]->material() == materials[0]);
        CHECK(bx::simd_x(vertices[indices[0]]->m_simd.m_info) == Approx(0.3f));
        CHECK(vertices[3 - indices[0]]->material() == nullptr);
        CHECK(bx::simd_x(vertices[3 - indices[0]]->m_simd.m_info) == Approx(0.5f));
    }
    nanoemMutableModelDestroy(mm);
    CHECK(status == NANOEM_STATUS_SUCCESS);
}

TEST_CASE("model_physics_edit_only_updates_simulated_buffers", "[emapp][model][physics]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Model *model = context->createModel();
    model->setVisible(true);
    model->setPhysicsSimulationEnabled(true);
    model->updateStagingVertexBuffer();
    model->updatePhysicsSimulationInEditMode();
    CHECK_FALSE(model->isStagingVertexBufferDirty());
    model->markStagingVertexBufferDirty();
    model->updatePhysicsSimulationInEditMode();
    CHECK(model->isStagingVertexBufferDirty());
    model->updateStagingVertexBuffer();

    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *mm = nanoemMutableModelCreateAsReference(model->data(), &status);
    auto *body = nanoemMutableModelRigidBodyCreate(model->data(), &status);
    nanoemMutableModelInsertRigidBodyObject(mm, body, -1, &status);
    nanoemMutableModelRigidBodyDestroy(body);
    nanoemMutableModelDestroy(mm);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    model->updatePhysicsSimulationInEditMode();
    CHECK(model->isStagingVertexBufferDirty());
    model->updateStagingVertexBuffer();
    model->setPhysicsSimulationEnabled(false);
    model->updatePhysicsSimulationInEditMode();
    CHECK_FALSE(model->isStagingVertexBufferDirty());
    model->setVisible(false);
    model->setPhysicsSimulationEnabled(true);
    model->updatePhysicsSimulationInEditMode();
    CHECK_FALSE(model->isStagingVertexBufferDirty());
}

TEST_CASE("model_vertex_preserves_tiled_uv_and_accumulates_each_morph_channel", "[emapp][model][morph]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Model *model = context->createModel();
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *mv = nanoemMutableModelVertexCreate(model->data(), &status);
    auto *mm = nanoemMutableModelMorphCreate(model->data(), &status);
    auto *position = nanoemMutableModelMorphVertexCreate(mm, &status);
    auto *uv = nanoemMutableModelMorphUVCreate(mm, &status);
    REQUIRE(status == NANOEM_STATUS_SUCCESS);
    const nanoem_f32_t base[] = { -0.25f, 1.0f, 0, 0 }, extra[] = { 2, 3, 4, 5 };
    const nanoem_f32_t offset[] = { 4, 5, 6, 0 }, delta[] = { 0.25f, -0.5f, 2, 4 };
    nanoemMutableModelVertexSetTexCoord(mv, base);
    nanoemMutableModelVertexSetAdditionalUV(mv, extra, 3);
    nanoemMutableModelMorphVertexSetPosition(position, offset);
    nanoemMutableModelMorphUVSetPosition(uv, delta);
    model::Vertex *vertex = model::Vertex::create();
    vertex->bind(nanoemMutableModelVertexGetOriginObject(mv));
    CHECK(bx::simd_x(vertex->m_simd.m_texcoord) == Approx(-0.25f));
    CHECK(bx::simd_y(vertex->m_simd.m_texcoord) == Approx(1.0f));
    vertex->deform(nanoemMutableModelMorphVertexGetOriginObject(position), 0.5f);
    vertex->deform(nanoemMutableModelMorphUVGetOriginObject(uv), 0, 0.25f);
    vertex->deform(nanoemMutableModelMorphUVGetOriginObject(uv), 4, 0.5f);
    vertex->deform(nanoemMutableModelMorphUVGetOriginObject(uv), 0, 0.75f);
    Model::VertexUnit unit;
    for (int i = 0; i < 2; ++i) {
        unit.prepareSkinning(nullptr, vertex);
        CHECK(bx::simd_x(unit.m_texcoord) == Approx(0.0f));
        CHECK(bx::simd_y(unit.m_texcoord) == Approx(0.5f));
        CHECK(bx::simd_x(unit.m_uva[0]) == Approx(0.0f));
        CHECK(bx::simd_x(unit.m_uva[3]) == Approx(2.125f));
        CHECK(bx::simd_w(unit.m_uva[3]) == Approx(7.0f));
        CHECK(bx::simd_x(vertex->m_simd.m_delta) == Approx(2.0f));
    }
    vertex->initialize(vertex->data());
    unit.prepareSkinning(nullptr, vertex);
    CHECK(bx::simd_x(unit.m_texcoord) == Approx(-0.25f));
    CHECK(bx::simd_y(unit.m_texcoord) == Approx(1.0f));
    CHECK(bx::simd_w(unit.m_uva[3]) == Approx(5.0f));
    CHECK(bx::simd_x(vertex->m_simd.m_delta) == Approx(0.0f));
    nanoemMutableModelMorphUVDestroy(uv);
    nanoemMutableModelMorphVertexDestroy(position);
    nanoemMutableModelMorphDestroy(mm);
    nanoemMutableModelVertexDestroy(mv);
}

TEST_CASE("model_vertex_sparse_skinning_offsets_keep_weights_and_uv_channels", "[emapp][model][morph]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Model *model = context->m_project->createModel();
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *mm = nanoemMutableModelCreateAsReference(model->data(), &status);
    nanoemMutableModelSetFormatType(mm, NANOEM_MODEL_FORMAT_TYPE_PMX_2_1);
    nanoemMutableModelSetAdditionalUVSize(mm, 4);
    nanoem_rsize_t numVertices, numMorphs;
    nanoemModelGetAllVertexObjects(model->data(), &numVertices);
    nanoemModelGetAllMorphObjects(model->data(), &numMorphs);
    REQUIRE(numVertices == 0);
    REQUIRE(numMorphs == 0);
    for (int i = 0; i < 4; ++i) {
        auto *v = nanoemMutableModelVertexCreate(model->data(), &status);
        nanoemMutableModelInsertVertexObject(mm, v, -1, &status);
        nanoemMutableModelVertexDestroy(v);
    }
    auto vertices = nanoemModelGetAllVertexObjects(model->data(), &numVertices);
    const internal::SkinningMorphData empty(model->data());
    REQUIRE(empty.m_offsets.size() == 5);
    CHECK(empty.m_offsets.back() == 0);
    CHECK(empty.m_deltas.empty());
    const nanoem_f32_t delta[] = { 0.25f, 0.5f, 1.0f, 2.0f };
    const nanoem_model_morph_type_t types[] = { NANOEM_MODEL_MORPH_TYPE_MATERIAL, NANOEM_MODEL_MORPH_TYPE_VERTEX,
        NANOEM_MODEL_MORPH_TYPE_TEXTURE, NANOEM_MODEL_MORPH_TYPE_UVA4 };
    for (auto type : types) {
        auto *morph = nanoemMutableModelMorphCreate(model->data(), &status);
        nanoemMutableModelMorphSetType(morph, type);
        if (type == NANOEM_MODEL_MORPH_TYPE_VERTEX) {
            for (int i : { 3, 1, -1 }) {
                auto *item = nanoemMutableModelMorphVertexCreate(morph, &status);
                nanoemMutableModelMorphVertexSetVertexObject(item, i >= 0 ? vertices[i] : nullptr);
                nanoemMutableModelMorphVertexSetPosition(item, delta);
                nanoemMutableModelMorphInsertVertexMorphObject(morph, item, -1, &status);
                REQUIRE(status == NANOEM_STATUS_SUCCESS);
                nanoemMutableModelMorphVertexDestroy(item);
            }
        }
        else if (type != NANOEM_MODEL_MORPH_TYPE_MATERIAL) {
            auto *item = nanoemMutableModelMorphUVCreate(morph, &status);
            nanoemMutableModelMorphUVSetVertexObject(item, vertices[1]);
            nanoemMutableModelMorphUVSetPosition(item, delta);
            nanoemMutableModelMorphInsertUVMorphObject(morph, item, -1, &status);
            REQUIRE(status == NANOEM_STATUS_SUCCESS);
            nanoemMutableModelMorphUVDestroy(item);
        }
        nanoemMutableModelInsertMorphObject(mm, morph, -1, &status);
        REQUIRE(status == NANOEM_STATUS_SUCCESS);
        nanoemMutableModelMorphDestroy(morph);
    }
    const internal::SkinningMorphData data(model->data());
    REQUIRE(data.m_offsets.size() == 5);
    CHECK(data.m_offsets[0] == 0);
    CHECK(data.m_offsets[1] == 0);
    CHECK(data.m_offsets[2] == 3);
    CHECK(data.m_offsets[3] == 3);
    CHECK(data.m_offsets[4] == 4);
    REQUIRE(data.m_deltas.size() == 4);
    CHECK(data.m_deltas[0].m_weightIndex == 2);
    CHECK(data.m_deltas[0].m_channel == 0);
    CHECK(data.m_deltas[0].m_value[2] == Approx(1.0f));
    CHECK(data.m_deltas[1].m_weightIndex == 3);
    CHECK(data.m_deltas[1].m_channel == 1);
    CHECK(data.m_deltas[2].m_weightIndex == 4);
    CHECK(data.m_deltas[2].m_channel == 5);
    CHECK(data.m_deltas[2].m_value[3] == Approx(2.0f));
    CHECK(data.m_deltas[3].m_weightIndex == 2);
    CHECK(data.m_deltas[3].m_channel == 0);
    nanoemMutableModelDestroy(mm);
    context->m_project->destroyModel(model);
}
