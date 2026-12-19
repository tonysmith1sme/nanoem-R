/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Model.h"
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
