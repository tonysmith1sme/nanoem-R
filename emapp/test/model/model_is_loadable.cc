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
