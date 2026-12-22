/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#if defined(NANOEM_ENABLE_ALEMBIC)
#include <Alembic/AbcCoreHDF5/All.h>
#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>

#include "../common.h"
#include "emapp/Accessory.h"
#include "emapp/BaseAudioPlayer.h"
#include "emapp/CommandRegistrator.h"
#include "emapp/Effect.h"
#include "emapp/FileUtils.h"
#include "emapp/IFileManager.h"
#include "emapp/IModalDialog.h"
#include "emapp/Model.h"
#include "emapp/Project.h"
#include "emapp/model/AlembicCache.h"
#include "emapp/src/protoc/application.pb-c.h"
#include <fstream>
#include <limits>

namespace {
using namespace Alembic::AbcGeom;
using nanoem::model::AlembicCache;

struct Fixture {
    std::string path = NANOEM_TEST_OUTPUT_PATH "/model_alembic.abc";
    ~Fixture()
    {
        std::remove(path.c_str());
    }
    template <typename Writer>
    void
    write(Writer writer, bool varying = false)
    {
        OArchive archive(writer, path);
        const auto sampling = archive.addTimeSampling(TimeSampling(0.04, 2.0));
        OXform parent(archive.getTop(), "character", sampling);
        OPolyMesh mesh(parent, "outfit", sampling);
        const V3f points[] = { { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 }, { 0, 2, 1 } };
        const int32_t indices[] = { 0, 1, 2, 3, 3, 2, 4 }, counts[] = { 4, 3 };
        const V2f texcoords[] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { 0.25f, 0.75f }, { 1, 1 }, { 0, 1 } };
        const OV2fGeomParam::Sample uv(V2fArraySample(texcoords, 7), kVertexScope);
        OPolyMeshSchema::Sample sample(
            V3fArraySample(points, 5), Int32ArraySample(indices, 7), Int32ArraySample(counts, 2), uv);
        mesh.getSchema().set(sample);
        auto set = mesh.getSchema().createFaceSet("cloth");
        const int32_t face = 1;
        set.getSchema().set(OFaceSetSchema::Sample(Int32ArraySample(&face, 1)));
        V3f moved[5];
        for (int i = 0; i < 5; ++i) {
            moved[i] = points[i] + V3f(0, 2, 0);
        }
        sample.setPositions(V3fArraySample(moved, 5));
        if (varying) {
            sample.setFaceIndices(Int32ArraySample(indices, 4));
            sample.setFaceCounts(Int32ArraySample(counts, 1));
        }
        mesh.getSchema().set(sample);
        for (int i = 0; i < 2; ++i) {
            XformSample xform;
            xform.setTranslation(V3d(i * 4, 0, 0));
            parent.getSchema().set(xform);
        }
    }
};
} /* namespace anonymous */

TEST_CASE("model_alembic_samples_and_face_sets", "[emapp][model][alembic]")
{
    Fixture fixture;
    bool hdf5 = false;
    SECTION("Ogawa")
    {
        fixture.write(Alembic::AbcCoreOgawa::WriteArchive());
    }
    SECTION("legacy HDF5")
    {
        hdf5 = true;
        fixture.write(Alembic::AbcCoreHDF5::WriteArchive());
    }
    AlembicCache cache;
    std::string error;
    INFO(error);
    REQUIRE(cache.open(fixture.path, error));
    CHECK(cache.isHDF5() == hdf5);
    CHECK(cache.firstSampleTime() == Approx(2));
    CHECK(cache.duration() == Approx(0.04));
    CHECK(cache.numPoints() == 5);
    CHECK(cache.numVertices() == 7);
    CHECK(cache.indices().size() == 9);
    REQUIRE(cache.parts().size() == 2);
    CHECK(cache.parts()[0].numIndices == 6);
    CHECK(cache.parts()[1].name == "cloth");
    CHECK(cache.parts()[1].numIndices == 3);
    auto renamed = cache.parts()[0];
    renamed.name = "renumbered";
    REQUIRE(renamed.matches(cache.parts()[0]));
    CHECK_FALSE(renamed.matches(cache.parts()[1]));
    renamed.uvMoments[2] += 0.25;
    CHECK_FALSE(renamed.matches(cache.parts()[0]));
    for (double s : { 0., 0.02, 0.04, 5., -5., 0.03, 0.01, 0. }) {
        const auto *frame = cache.read(s, 0.02, error);
        REQUIRE(frame);
        REQUIRE(frame->vertices.size() == 7);
        const auto &v = frame->vertices[0];
        CHECK(v.position[0] == Approx(std::max(0., std::min(s, .04)) * 100));
        CHECK(v.position[1] == Approx(std::max(0., std::min(s, .04)) * 50));
        CHECK(v.position[2] == Approx(-1));
        CHECK(v.normal[2] == Approx(1));
        CHECK(frame->vertices[4].uv[0] == Approx(0.25));
        CHECK(frame->vertices[4].uv[1] == Approx(0.25));
    }
    cache.settings().flipV = cache.settings().flipZ = false;
    cache.settings().scale = 2;
    cache.settings().translation[2] = 3;
    const auto *changed = cache.read(0, 0, error);
    REQUIRE(changed);
    CHECK(changed->vertices[0].position[2] == Approx(5));
    CHECK(changed->vertices[4].uv[1] == Approx(0.75));
}

TEST_CASE("model_alembic_rejects_invalid_or_changing_geometry", "[emapp][model][alembic]")
{
    Fixture fixture;
    std::string error;
    AlembicCache cache;
    CHECK_FALSE(cache.open(fixture.path + ".missing", error));
    CHECK_FALSE(error.empty());
    {
        std::ofstream output(fixture.path, std::ios::binary);
        output.write("Ogawa", 5);
    }
    CHECK_FALSE(cache.open(fixture.path, error));
    {
        std::ofstream output(fixture.path, std::ios::binary);
        const char unfinished[16] = "Ogawa";
        output.write(unfinished, sizeof(unfinished));
    }
    CHECK_FALSE(cache.open(fixture.path, error));
    CHECK(error.find("finished") != std::string::npos);
    fixture.write(Alembic::AbcCoreOgawa::WriteArchive(), true);
    CHECK_FALSE(cache.open(fixture.path, error));
    CHECK(error.find("topology") != std::string::npos);
    CHECK_FALSE(cache.read(0., 0., error));
}

TEST_CASE("model_alembic_visibility_animated_attributes_and_normals", "[emapp][model][alembic]")
{
    Fixture fixture;
    {
        OArchive archive(Alembic::AbcCoreOgawa::WriteArchive(), fixture.path);
        const auto sampling = archive.addTimeSampling(TimeSampling(0.04, 2.0));
        OXform parent(archive.getTop(), "garment", sampling);
        auto visible = CreateVisibilityProperty(parent, sampling);
        OPolyMesh mesh(parent, "cloth", sampling);
        const int32_t indices[] = { 0, 1, 2 }, count = 3;
        const V3f points[] = { { 0, 0, 0 }, { 100, 0, 0 }, { 0, 100, 0 } };
        for (int i = 0; i < 3; ++i) {
            visible.set(i == 0 ? kVisibilityHidden : kVisibilityDeferred);
            XformSample transform;
            transform.setTranslation(V3d(0, 900, 0));
            parent.getSchema().set(transform);
            const V2f uv(i * 0.25f, i * 0.125f);
            const V3f normal(i == 2 ? V3f(0, 1, 0) : V3f(1, 0, 0));
            mesh.getSchema().set(OPolyMeshSchema::Sample(V3fArraySample(points, 3), Int32ArraySample(indices, 3),
                Int32ArraySample(&count, 1), OV2fGeomParam::Sample(V2fArraySample(&uv, 1), kConstantScope),
                ON3fGeomParam::Sample(N3fArraySample(&normal, 1), kConstantScope)));
        }
    }
    AlembicCache cache;
    std::string error;
    INFO(error);
    REQUIRE(cache.open(fixture.path, error));
    CHECK(cache.settings().scale == Approx(0.01));
    CHECK(cache.duration() == Approx(0.08));
    const auto *frame = cache.read(0, 0.02, error);
    REQUIRE(frame);
    REQUIRE(frame->visible.size() == 1);
    CHECK_FALSE(frame->visible[0]);
    frame = cache.read(0.02, 0.02, error);
    REQUIRE(frame);
    CHECK_FALSE(frame->visible[0]);
    frame = cache.read(0.04, 0.02, error);
    REQUIRE(frame);
    CHECK(frame->visible[0]);
    CHECK(frame->vertices[2].position[1] == Approx(10));
    CHECK(frame->vertices[2].normal[0] == Approx(1));
    frame = cache.read(0.06, 0.02, error);
    REQUIRE(frame);
    CHECK(frame->vertices[0].uv[0] == Approx(0.375));
    CHECK(frame->vertices[0].uv[1] == Approx(0.8125));
    CHECK(frame->vertices[1].normal[0] == Approx(0.70710678));
    CHECK(frame->vertices[1].normal[1] == Approx(0.70710678));
    cache.settings().recomputeNormals = true;
    frame = cache.read(0.08, 0, error);
    REQUIRE(frame);
    CHECK(frame->vertices[0].normal[2] == Approx(1));
    cache.settings().recomputeNormals = false;
    frame = cache.read(0.08, 0, error);
    REQUIRE(frame);
    CHECK(frame->vertices[0].normal[1] == Approx(1));
    frame = cache.read(0, 0, error);
    REQUIRE(frame);
    CHECK_FALSE(frame->visible[0]);
}

TEST_CASE("model_alembic_recovers_after_a_bad_sample", "[emapp][model][alembic]")
{
    Fixture fixture;
    {
        OArchive archive(Alembic::AbcCoreOgawa::WriteArchive(), fixture.path);
        OPolyMesh mesh(archive.getTop(), "cloth");
        const int32_t indices[] = { 0, 1, 2 }, count = 3;
        V3f points[] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
        mesh.getSchema().set(OPolyMeshSchema::Sample(
            V3fArraySample(points, 3), Int32ArraySample(indices, 3), Int32ArraySample(&count, 1)));
        points[0].x = std::numeric_limits<float>::quiet_NaN();
        mesh.getSchema().set(OPolyMeshSchema::Sample(V3fArraySample(points, 3)));
        points[0].x = 2;
        mesh.getSchema().set(OPolyMeshSchema::Sample(V3fArraySample(points, 3)));
    }
    AlembicCache cache;
    std::string error;
    INFO(error);
    REQUIRE(cache.open(fixture.path, error));
    REQUIRE(cache.read(0, 1, error));
    CHECK_FALSE(cache.read(1, 1, error));
    CHECK(error.find("Non-finite") != std::string::npos);
    const auto *frame = cache.read(2, 1, error);
    REQUIRE(frame);
    CHECK(error.empty());
    CHECK(frame->vertices[0].position[0] == Approx(2));
    frame = cache.read(0, 0, error);
    REQUIRE(frame);
    CHECK(frame->vertices[0].position[0] == Approx(0));
}

TEST_CASE("model_alembic_import_and_render", "[emapp][model][alembic]")
{
    using namespace nanoem;
    Fixture fixture;
    fixture.write(Alembic::AbcCoreOgawa::WriteArchive());
    const URI uri(URI::createFromFilePath(fixture.path.c_str()));
    CHECK(Model::isAlembicFile(uri));
    CHECK(Model::isAlembicFile(URI::createFromFilePath("test.ABC")));
    CHECK_FALSE(Model::isLoadableExtension(uri));
    test::TestScope scope;
    auto object = scope.createProject();
    Project *project = object->m_project;
    Error error;
    REQUIRE(project->fileManager()->loadFromFile(uri, IFileManager::kDialogTypeLoadModelFile, project, error));
    REQUIRE_FALSE(error.hasReason());
    Model *model = project->activeModel();
    REQUIRE(model);
    REQUIRE(model->isAlembic());
    CHECK(model->numRenderVertices() == 7);
    CHECK(model->alembicDuration() == 2);
    CHECK(model->isUploaded());
    model->alembicCache()->settings().startFrame = 500;
    project->setBaseDuration(model->alembicDuration());
    project->setBaseDuration(project->audioPlayer());
    CHECK(project->duration() == 502);
    CHECK(project->playingSegment().m_to == 502);
    model->alembicCache()->settings().startFrame = 0;
    nanoem_rsize_t count;
    nanoemModelGetAllMaterialObjects(model->data(), &count);
    CHECK(count == 2);
    nanoemModelGetAllVertexObjects(model->data(), &count);
    CHECK(count == 0);
    BaseAudioPlayer::Clock clock;
    clock.seek({ 3600000, 30 });
    CHECK(clock.seconds() == Approx(120000));
    clock.start();
    clock.pause();
    CHECK(clock.seconds() >= 120000);
    clock.resume();
    CHECK(clock.seconds() >= 120000);
    clock.stop();
    CHECK(clock.seconds() == 0);
    project->seek(1, true);
    CHECK(project->audioPlayer()->currentRational().subdivide() == Approx(1.0 / project->baseFPS()).margin(0.001));
    project->update();
    project->setModelEditingEnabled(true);
    CHECK_FALSE(project->isModelEditingEnabled());
    ByteArray bytes;
    CHECK_FALSE(model->save(bytes, error));
    CHECK(error.hasReason());
}

TEST_CASE("model_alembic_offscreen_model_defaults", "[emapp][model][alembic][effect]")
{
    using namespace nanoem;
    Fixture fixture;
    fixture.write(Alembic::AbcCoreOgawa::WriteArchive());
    const URI uri(URI::createFromFilePath(fixture.path.c_str()));
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    project->setEffectPluginEnabled(true);
    Accessory *owner = context->createAccessory();
    project->addAccessory(owner);
    auto loadEffect = [&]() { REQUIRE(context->createSourceEffect(owner, "effects/alembic-offscreen.fx")); };
    auto loadModel = [&]() {
        Error error;
        REQUIRE(project->fileManager()->loadFromFile(uri, IFileManager::kDialogTypeLoadModelFile, project, error));
        REQUIRE_FALSE(error.hasReason());
    };
    SECTION("import into an existing scene")
    {
        loadEffect();
        loadModel();
    }
    SECTION("attach the renderer after importing")
    {
        loadModel();
        loadEffect();
    }
    Model *model = project->activeModel();
    REQUIRE(model);
    CHECK(model->fileURI().equalsTo(uri));
    for (const char *name : { "MaterialMap", "DepthMap", "ShadowMap", "LegacyMap" }) {
        INFO(name);
        CHECK(model->isOffscreenPassiveRenderTargetEffectEnabled(name));
        const Effect *passive = project->upcastEffect(model->findOffscreenPassiveRenderTargetEffect(name));
        CHECK(passive);
        if (passive) {
            CHECK(passive->fileURI().lastPathComponent() == String("main.fx"));
        }
    }
    CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled("ExcludedMap"));
    CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled("Lights"));
    CHECK_FALSE(owner->isOffscreenPassiveRenderTargetEffectEnabled("MaterialMap"));
    model->setOffscreenPassiveRenderTargetEffectEnabled("MaterialMap", false);
    project->seek(1, true);
    project->update();
    CHECK_FALSE(model->isOffscreenPassiveRenderTargetEffectEnabled("MaterialMap"));
}

TEST_CASE("model_alembic_drop_file_confirmation", "[emapp][model][alembic]")
{
    using namespace nanoem;
    Fixture fixture;
    fixture.write(Alembic::AbcCoreOgawa::WriteArchive());
    test::TestScope scope;
    auto object = scope.createProject();
    Project *project = object->m_project;
    Nanoem__Application__URI uri = NANOEM__APPLICATION__URI__INIT;
    uri.absolute_path = &fixture.path[0];
    Nanoem__Application__DropFileCommand drop = NANOEM__APPLICATION__DROP_FILE_COMMAND__INIT;
    drop.file_uri = &uri;
    Nanoem__Application__Command command = NANOEM__APPLICATION__COMMAND__INIT;
    command.type_case = NANOEM__APPLICATION__COMMAND__TYPE_DROP_FILE;
    command.drop_file = &drop;
    ByteArray data(nanoem__application__command__get_packed_size(&command));
    REQUIRE(nanoem__application__command__pack(&command, data.data()) == data.size());
    auto *application = scope.application();
    application->dispatchCommandMessage(data.data(), data.size(), project, false);
    auto *dialog = application->currentModalDialog();
    REQUIRE(dialog);
    CHECK(project->allModels()->empty());
    CHECK(dialog->buttons() == (IModalDialog::kButtonTypeCancel | IModalDialog::kButtonTypeOk));
    CHECK_FALSE(dialog->onAccepted(project));
    application->clearAllModalDialog();
    REQUIRE(project->allModels()->size() == 1);
    REQUIRE(project->activeModel());
    CHECK(project->activeModel()->isAlembic());
    CHECK(project->activeModel()->numRenderVertices() == 7);
}

TEST_CASE("model_alembic_match_textures", "[emapp][model][alembic]")
{
    using namespace nanoem;
    Fixture target, source;
    source.path = NANOEM_TEST_OUTPUT_PATH "/source.abc";
    source.write(Alembic::AbcCoreOgawa::WriteArchive());
    target.write(Alembic::AbcCoreOgawa::WriteArchive());
    const char *atlas = NANOEM_TEST_OUTPUT_PATH "/source_diffuse_1001.png";
    {
        std::ifstream input(NANOEM_TEST_FIXTURE_PATH "/1px.png", std::ios::binary);
        std::ofstream output(atlas, std::ios::binary);
        output << input.rdbuf();
        REQUIRE(output.good());
    }
    test::TestScope scope;
    auto object = scope.createProject();
    Project *project = object->m_project;
    Error error;
    const URI uri(URI::createFromFilePath(target.path.c_str()));
    REQUIRE(project->fileManager()->loadFromFile(uri, IFileManager::kDialogTypeLoadModelFile, project, error));
    Model *model = project->activeModel();
    REQUIRE(model);
    nanoem_rsize_t count;
    const auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count == 2);
    auto *first = model::Material::cast(materials[0]);
    auto *second = model::Material::cast(materials[1]);
    CHECK_FALSE(first->diffuseImage());
    const auto matches = model->bindAlembicTextures(URI::createFromFilePath(source.path.c_str()), error);
    std::remove(atlas);
    INFO(error.reasonConstString());
    CHECK(matches == 2);
    REQUIRE(first->diffuseImage());
    CHECK(first->diffuseImage() == second->diffuseImage());
    IDrawable::ImageViewMap images;
    model->getAllImageViews(images);
    CHECK(images.size() == 1);
    const URI another(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/1px.png"));
    REQUIRE(model->setAlembicTexture(0, another, error));
    CHECK(first->diffuseImage() != second->diffuseImage());
    model->getAllImageViews(images);
    CHECK(images.size() == 2);
    CHECK(model->setAlembicTexture(1, URI(), error));
    CHECK_FALSE(second->diffuseImage());
    model->getAllImageViews(images);
    CHECK(images.size() == 1);
    const IImageView *retained = first->diffuseImage();
    Error invalid;
    CHECK_FALSE(model->setAlembicTexture(0, uri, invalid));
    CHECK(invalid.hasReason());
    CHECK_FALSE(model->setAlembicTexture(0, URI::createFromFilePath("missing.png"), error));
    CHECK(first->diffuseImage() == retained);
    CHECK(model->alembicTextureURI(0) == another);
    CHECK(model->setAlembicTexture(0, URI(), error));
    CHECK(model->alembicTextureURI(0).isEmpty());
    model->getAllImageViews(images);
    CHECK(images.empty());
}

TEST_CASE("model_alembic_mtl_texture_paths", "[emapp][model][alembic]")
{
    using namespace nanoem;
    Fixture fixture;
    fixture.write(Alembic::AbcCoreOgawa::WriteArchive());
    const char *mtl = NANOEM_TEST_OUTPUT_PATH "/model_alembic.mtl";
    {
        std::ofstream output(mtl);
        output << "newmtl outfit\nmap_Kd \"" NANOEM_TEST_FIXTURE_PATH "/1px.png\"\n"
                  "newmtl cloth\nmap_Kd " NANOEM_TEST_OUTPUT_PATH "/model_alembic.abc\n";
        REQUIRE(output.good());
    }
    test::TestScope scope;
    auto object = scope.createProject();
    Project *project = object->m_project;
    const URI uri(URI::createFromFilePath(fixture.path.c_str()));
    Error error;
    const bool loaded =
        project->fileManager()->loadFromFile(uri, IFileManager::kDialogTypeLoadModelFile, project, error);
    std::remove(mtl);
    REQUIRE(loaded);
    REQUIRE_FALSE(error.hasReason());
    Model *model = project->activeModel();
    REQUIRE(model);
    nanoem_rsize_t count;
    const auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
    REQUIRE(count == 2);
    CHECK(model::Material::cast(materials[0])->diffuseImage());
    CHECK_FALSE(model::Material::cast(materials[1])->diffuseImage());
    CHECK(model->resolveImageURI(NANOEM_TEST_FIXTURE_PATH "/1px.png") ==
        URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/1px.png"));
}

TEST_CASE("model_alembic_external_project_reference", "[emapp][model][alembic][project]")
{
    using namespace nanoem;
    Fixture fixture;
    fixture.write(Alembic::AbcCoreOgawa::WriteArchive());
    bool archive = false, relative = false;
    SECTION("native")
    {
    }
    SECTION("relative archive with two instances")
    {
        relative = archive = true;
    }
    SECTION("relative native")
    {
        relative = true;
    }
    test::TestScope scope;
    ByteArray bytes;
    const URI projectURI(
        URI::createFromFilePath(archive ? NANOEM_TEST_OUTPUT_PATH "/abc.nma" : NANOEM_TEST_OUTPUT_PATH "/abc.nmm"));
    const URI cacheURI(URI::createFromFilePath(fixture.path.c_str()));
    const URI imageURI(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/1px.png"));
    Error error;
    {
        auto first = scope.createProject();
        Project *project = first->m_project;
        project->setFileURI(projectURI);
        project->setFilePathMode(relative ? Project::kFilePathModeRelative : Project::kFilePathModeAbsolute);
        if (archive) {
            REQUIRE(
                project->fileManager()->loadFromFile(cacheURI, IFileManager::kDialogTypeLoadModelFile, project, error));
        }
        REQUIRE(project->fileManager()->loadFromFile(cacheURI, IFileManager::kDialogTypeLoadModelFile, project, error));
        Model *model = project->activeModel();
        REQUIRE(model);
        project->setEffectPluginEnabled(true);
        REQUIRE(first->createSourceEffect(model, "effects/main.fx"));
        auto &s = model->alembicCache()->settings();
        s.startFrame = 480;
        s.recomputeNormals = true;
        s.scale = 0.012345678f;
        s.flipV = s.flipZ = false;
        s.translation[0] = -1.5f;
        s.translation[1] = 2.5f;
        s.translation[2] = 3.5f;
        nanoem_rsize_t count;
        auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
        model::Material::cast(materials[1])->setVisible(false);
        REQUIRE(model->setAlembicTexture(0, imageURI, error));
        Motion::FrameIndexList indices;
        indices.push_back(481);
        CommandRegistrator(project).registerAddModelKeyframesCommand(indices, model, project->resolveMotion(model));
        project->setBaseDuration(model->alembicDuration());
        project->seek(481, true);
        Error pmmError;
        CHECK_FALSE(project->saveAsBinary(bytes, Project::kBinaryFormatPMM, pmmError));
        CHECK(pmmError.hasReason());
        if (archive) {
            MemoryWriter writer(&bytes);
            REQUIRE(project->saveAsArchive(&writer, error));
        }
        else {
            REQUIRE(project->saveAsBinary(bytes, Project::kBinaryFormatNative, error));
        }
        REQUIRE_FALSE(error.hasReason());
    }
    {
        auto second = scope.createProject();
        Project *project = second->m_project;
        if (archive) {
            MemoryReader reader(&bytes);
            REQUIRE(project->loadFromArchive(&reader, projectURI, error));
        }
        else {
            project->setFileURI(projectURI);
            REQUIRE(project->loadFromBinary(bytes, Project::kBinaryFormatNative, error, nullptr));
        }
        INFO(error.reasonConstString());
        REQUIRE_FALSE(error.hasReason());
        REQUIRE(project->allModels()->size() == (archive ? 2 : 1));
        auto *model = project->activeModel();
        REQUIRE(model);
        REQUIRE(model->isAlembic());
        const auto *effect = project->resolveEffect(model);
        REQUIRE(effect);
        CHECK(effect->fileURI() == URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/effects/main.fx"));
        CHECK(effect->allImageResources().size() == 1);
        const auto &s = model->alembicCache()->settings();
        CHECK(model->fileURI() == cacheURI);
        CHECK(s.scale == 0.012345678f);
        CHECK(s.startFrame == 480);
        CHECK(s.recomputeNormals);
        CHECK_FALSE(s.flipV);
        CHECK_FALSE(s.flipZ);
        CHECK(s.translation[0] == -1.5f);
        CHECK(s.translation[1] == 2.5f);
        CHECK(s.translation[2] == 3.5f);
        CHECK(project->currentLocalFrameIndex() == 481);
        CHECK(project->duration() >= 482);
        CHECK(project->resolveMotion(model)->findModelKeyframe(481));
        if (archive) {
            CHECK_FALSE(project->resolveMotion(project->allModels()->front())->findModelKeyframe(481));
        }
        nanoem_rsize_t count;
        auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
        CHECK_FALSE(model::Material::cast(materials[1])->isVisible());
        REQUIRE(model::Material::cast(materials[0])->diffuseImage());
    }
}

TEST_CASE("model_alembic_missing_external_files", "[emapp][model][alembic][project]")
{
    using namespace nanoem;
    Fixture fixture;
    fixture.write(Alembic::AbcCoreOgawa::WriteArchive());
    Fixture image;
    image.path = NANOEM_TEST_OUTPUT_PATH "/outfit_override.png";
    Fixture atlas;
    atlas.path = NANOEM_TEST_OUTPUT_PATH "/model_alembic_diffuse_1001.png";
    {
        std::ifstream input(NANOEM_TEST_FIXTURE_PATH "/1px.png", std::ios::binary);
        std::ofstream output(atlas.path, std::ios::binary);
        output << input.rdbuf();
        REQUIRE(output.good());
    }
    const auto restoreImage = [&]() {
        std::ifstream input(NANOEM_TEST_FIXTURE_PATH "/1px.png", std::ios::binary);
        std::ofstream output(image.path, std::ios::binary);
        output << input.rdbuf();
        REQUIRE(output.good());
    };
    restoreImage();
    const bool archive = GENERATE(false, true);
    const URI projectURI(
        URI::createFromFilePath(archive ? NANOEM_TEST_OUTPUT_PATH "/abc.nma" : NANOEM_TEST_OUTPUT_PATH "/abc.nmm"));
    const URI cacheURI(URI::createFromFilePath(fixture.path.c_str()));
    const URI imageURI(URI::createFromFilePath(image.path.c_str()));
    struct Diagnostics : Project::IDiagnostics {
        void
        addNotFoundFileURI(const URI &file) NANOEM_DECL_OVERRIDE
        {
            missing.push_back(file);
        }
        void
        addDigestMismatchFileURI(const URI &) NANOEM_DECL_OVERRIDE
        {
            FAIL("Unexpected checksum mismatch");
        }
        URIList missing;
    } diagnostics;
    Error error;
    ByteArray bytes;
    test::TestScope scope;
    const auto save = [&](Project *project) {
        bytes.clear();
        if (archive) {
            MemoryWriter writer(&bytes);
            REQUIRE(project->saveAsArchive(&writer, error));
        }
        else {
            REQUIRE(project->saveAsBinary(bytes, Project::kBinaryFormatNative, error));
        }
        REQUIRE_FALSE(error.hasReason());
    };
    const auto load = [&](Project *project) {
        diagnostics.missing.clear();
        if (archive) {
            MemoryReader reader(&bytes);
            REQUIRE(project->loadFromArchive(&reader, projectURI, error, &diagnostics));
        }
        else {
            project->setFileURI(projectURI);
            REQUIRE(project->loadFromBinary(bytes, Project::kBinaryFormatNative, error, &diagnostics));
        }
        REQUIRE_FALSE(error.hasReason());
    };
    {
        auto object = scope.createProject();
        auto *project = object->m_project;
        project->setFileURI(projectURI);
        project->setFilePathMode(Project::kFilePathModeRelative);
        REQUIRE(project->fileManager()->loadFromFile(cacheURI, IFileManager::kDialogTypeLoadModelFile, project, error));
        REQUIRE(project->activeModel());
        Model *model = project->activeModel();
        REQUIRE(model->setAlembicTexture(1, imageURI, error));
        model->alembicCache()->settings().startFrame = 45;
        model->alembicCache()->settings().scale = 2;
        nanoem_rsize_t count;
        const auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
        REQUIRE(count == 2);
        model::Material::cast(materials[0])->setVisible(false);
        model::Material::cast(materials[1])->setEffectEnabled(Effect::kOffscreenOwnerNameMain, false);
        Motion::FrameIndexList frames;
        frames.push_back(46);
        CommandRegistrator(project).registerAddModelKeyframesCommand(frames, model, project->resolveMotion(model));
        project->seek(46, true);
        save(project);
    }
    REQUIRE(std::remove(image.path.c_str()) == 0);
    {
        auto object = scope.createProject();
        load(object->m_project);
        REQUIRE(object->m_project->activeModel());
        REQUIRE(diagnostics.missing.size() == 1);
        CHECK(diagnostics.missing.front() == imageURI);
        auto *model = object->m_project->activeModel();
        nanoem_rsize_t count;
        const auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
        REQUIRE(count == 2);
        CHECK(model::Material::cast(materials[0])->diffuseImage());
        CHECK_FALSE(model::Material::cast(materials[1])->diffuseImage());
        CHECK(model->alembicTextureURI(1) == imageURI);
        save(object->m_project);
    }
    restoreImage();
    {
        std::ofstream output(atlas.path, std::ios::binary);
        output << "invalid image";
    }
    {
        auto object = scope.createProject();
        load(object->m_project);
        REQUIRE(diagnostics.missing.size() == 1);
        CHECK(diagnostics.missing.front() == URI::createFromFilePath(atlas.path.c_str()));
        auto *model = object->m_project->activeModel();
        REQUIRE(model);
        nanoem_rsize_t count;
        const auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
        REQUIRE(count == 2);
        CHECK_FALSE(model::Material::cast(materials[0])->diffuseImage());
        CHECK(model::Material::cast(materials[1])->diffuseImage());
        CHECK(model->alembicTextureURI(1) == imageURI);
        REQUIRE(model->setAlembicTexture(0, URI(), error));
        save(object->m_project);
    }
    {
        auto object = scope.createProject();
        load(object->m_project);
        REQUIRE(diagnostics.missing.empty());
        REQUIRE(object->m_project->activeModel());
        CHECK(object->m_project->activeModel()->alembicTextureURI(0).isEmpty());
    }
    REQUIRE(std::remove(fixture.path.c_str()) == 0);
    {
        auto object = scope.createProject();
        load(object->m_project);
        REQUIRE(diagnostics.missing.size() == 1);
        CHECK(diagnostics.missing.front() == cacheURI);
        auto *project = object->m_project;
        REQUIRE(project->allModels()->size() == 1);
        CHECK(project->drawableOrderList()->size() == 1);
        auto *model = project->activeModel();
        REQUIRE(model);
        CHECK(model->isAlembic());
        CHECK_FALSE(model->alembicCache());
        CHECK(model->numRenderVertices() == 0);
        CHECK(project->resolveMotion(model)->findModelKeyframe(46));
        project->update();
        save(project);
    }
    Fixture moved;
    moved.path = NANOEM_TEST_OUTPUT_PATH "/moved_outfit.abc";
    const URI relocated(URI::createFromFilePath(moved.path.c_str()));
    {
        auto object = scope.createProject();
        auto *project = object->m_project;
        load(project);
        REQUIRE(diagnostics.missing.size() == 1);
        auto *model = project->activeModel();
        REQUIRE(model);
        CHECK_FALSE(model->alembicCache());
        CHECK(model->fileURI() == cacheURI);
        CHECK(project->resolveMotion(model)->findModelKeyframe(46));
        {
            OArchive writer(Alembic::AbcCoreOgawa::WriteArchive(), moved.path);
            OPolyMesh mesh(writer.getTop(), "different");
            const int32_t indices[] = { 0, 1, 2 }, count = 3;
            const V3f vertices[] = { { 0, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
            mesh.getSchema().set(OPolyMeshSchema::Sample(
                V3fArraySample(vertices, 3), Int32ArraySample(indices, 3), Int32ArraySample(&count, 1)));
        }
        Error wrong;
        CHECK_FALSE(model->relinkAlembic(relocated, wrong));
        CHECK(wrong.hasReason());
        CHECK_FALSE(model->alembicCache());
        CHECK(model->fileURI() == cacheURI);
        moved.write(Alembic::AbcCoreOgawa::WriteArchive());
        REQUIRE(model->relinkAlembic(relocated, error));
        REQUIRE(model->alembicCache());
        CHECK(model->isDirty());
        CHECK(model->numRenderVertices() == 7);
        CHECK(model->fileURI() == relocated);
        CHECK(model->alembicCache()->settings().startFrame == 45);
        CHECK(model->alembicCache()->settings().scale == Approx(2));
        CHECK(project->resolveMotion(model)->findModelKeyframe(46));
        CHECK(model->alembicTextureURI(1) == imageURI);
        project->update();
        save(project);
    }
    {
        auto object = scope.createProject();
        auto *project = object->m_project;
        load(project);
        REQUIRE(diagnostics.missing.empty());
        auto *model = project->activeModel();
        REQUIRE(model);
        REQUIRE(model->alembicCache());
        CHECK(model->fileURI() == relocated);
        CHECK(project->resolveMotion(model)->findModelKeyframe(46));
        CHECK(model->alembicCache()->settings().startFrame == 45);
        CHECK(model->alembicCache()->settings().scale == Approx(2));
        nanoem_rsize_t count;
        const auto materials = nanoemModelGetAllMaterialObjects(model->data(), &count);
        REQUIRE(count == 2);
        CHECK_FALSE(model::Material::cast(materials[0])->isVisible());
        CHECK_FALSE(model::Material::cast(materials[0])->diffuseImage());
        CHECK(model::Material::cast(materials[1])->diffuseImage());
        CHECK_FALSE(model::Material::cast(materials[1])->effectBinding(Effect::kOffscreenOwnerNameMain).m_enabled);
    }
}
#endif /* NANOEM_ENABLE_ALEMBIC */
