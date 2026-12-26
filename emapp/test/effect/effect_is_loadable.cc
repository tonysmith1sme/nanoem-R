/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Accessory.h"
#include "emapp/Effect.h"
#include "emapp/FileUtils.h"
#include "emapp/Model.h"
#include "emapp/Progress.h"
#include "emapp/Project.h"
#include "emapp/StringUtils.h"

#include "bx/file.h"
#include "bx/timer.h"

using namespace nanoem;

TEST_CASE("effect_absolute_textures_preserve_their_drive_only_outside_archives", "[emapp][effect]")
{
    const URI source = URI::createFromFilePath("D:/scene/shaders/face.fx");
    const String image("C:/textures/character/face.png");
    CHECK(Project::resolveArchiveURI(source, image).absolutePath() == image);
    CHECK(Project::resolveArchiveURI(source, "d:/maps/hair.png").absolutePath() == String("d:/maps/hair.png"));
    CHECK(Project::resolveArchiveURI(source, "/maps/body.png").absolutePath() == String("/maps/body.png"));
    CHECK(Project::resolveArchiveURI(source, "../maps/skin.png").absolutePath() == String("D:/scene/maps/skin.png"));
    const URI archive = URI::createFromFilePath("D:/scene.nma", "effects/face.fx");
    const URI nested = Project::resolveArchiveURI(archive, image);
    CHECK(nested.absolutePath() == archive.absolutePath());
    CHECK(nested.fragment() == String("effects/C:/textures/character/face.png"));
}

TEST_CASE("effect_log_opens_once_per_distinct_error", "[emapp][effect]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    const URI uri(URI::createFromFilePath("Materials/Toon.fx"));
    CHECK_FALSE(project->isEffectLogVisible());
    project->reportEffectError(uri, "missing file");
    CHECK(project->isEffectLogVisible());
    project->setEffectLogVisible(false);
    project->reportEffectError(uri, "missing file");
    CHECK_FALSE(project->isEffectLogVisible());
    CHECK(project->effectErrors().size() == 1);
    project->reportEffectError(uri, "compile failed");
    CHECK(project->isEffectLogVisible());
    CHECK(project->effectErrors().size() == 2);
    project->clearEffectErrors();
    CHECK(project->effectErrors().empty());
}

#if BX_PLATFORM_WINDOWS
TEST_CASE("effect_texture_resolves_sjis_names_unpacked_as_gbk_after_exact_lookup", "[emapp][effect]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    project->setEffectPluginEnabled(true);
    Progress progress(project, 0);
    Error error;
    const URI source = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/texture-encoding.fx");
    const char *original = u8"lut-\u30c7\u30d5\u30a9\u30eb\u30e1.png";
    const char *extracted = u8"lut-\u50e8\u50fc\u50c5\u5116\u510a.png";
    String program;
    StringUtils::format(program,
        "texture map<string ResourceName=\"%s\";>;\n"
        "sampler2D smp=sampler_state{Texture=<map>;};\n"
        "float4 vs(float4 p:POSITION):POSITION{return p;}\n"
        "float4 ps():COLOR0{return tex2D(smp,float2(0,0));}\n"
        "technique T{pass P{VertexShader=compile vs_3_0 vs();PixelShader=compile ps_3_0 ps();}}\n",
        original);
    {
        FileWriterScope writer;
        REQUIRE(writer.open(source, error));
        FileUtils::write(writer.writer(), program, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
    }
    ByteArray png;
    FileReaderScope reader(project->translator());
    REQUIRE(reader.open(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/1px.png"), error));
    FileUtils::read(reader, png, error);
    REQUIRE_FALSE(error.hasReason());
    for (const char *name : { extracted, original }) {
        const URI image = Project::resolveArchiveURI(source, name);
        FileWriterScope writer;
        REQUIRE(writer.open(image, error));
        FileUtils::write(writer.writer(), png, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
        Effect *effect = project->createEffect();
        URI resolved;
        REQUIRE(project->loadEffectFromSource(source, effect, resolved, progress, error));
        const auto resources = effect->allImageResources();
        CHECK(project->effectErrors().empty());
        CHECK(resources.size() == 1);
        if (!resources.empty()) {
            CHECK(resources.front().m_filename == String(original));
            CHECK(resources.front().m_fileURI.lastPathComponent() == String(name));
        }
        project->destroyEffect(effect);
    }
    scope.deleteFile(Project::resolveArchiveURI(source, original).absolutePathConstString());
    scope.deleteFile(Project::resolveArchiveURI(source, extracted).absolutePathConstString());
    scope.deleteFile(source.absolutePathConstString());
}
#endif

TEST_CASE("effect_is_loadable", "[emapp][effect]")
{
    CHECK(Effect::isLoadableExtension("fx"));
    CHECK(Effect::isLoadableExtension("fX"));
    CHECK(Effect::isLoadableExtension("FX"));
    CHECK(Effect::isLoadableExtension("fxsub"));
    CHECK(Effect::isLoadableExtension("FxSub"));
    CHECK(Effect::isLoadableExtension("FXSUB"));
}

TEST_CASE("effect_loads_main_and_offscreen_sources_when_the_cache_is_unavailable", "[emapp][effect]")
{
    test::TestScope scope;
    // Use an existing file as the cache directory so reads and writes both fail on every platform.
    json_object_dotset_string(json_object(scope.application()->applicationConfiguration()), "plugin.effect.cache.path",
        NANOEM_TEST_FIXTURE_PATH "/test.x");
    auto context = scope.createProject();
    Project *project = context->m_project;
    project->setEffectPluginEnabled(true);
    project->setCompiledEffectCacheEnabled(true);
    Accessory *accessory = context->createAccessory();
    accessory->setFileURI(URI::createFromFilePath(NANOEM_TEST_FIXTURE_PATH "/effects/offscreen.x"));
    project->addAccessory(accessory);
    Progress progress(project, 0);
    Error error;
    const bool loaded = project->loadAttachedDrawableEffect(accessory, progress, error);
    INFO(error.reasonConstString());
    REQUIRE_FALSE(error.hasReason());
    REQUIRE(loaded);
    REQUIRE(project->upcastEffect(accessory->activeEffect()));
    CHECK(project->upcastEffect(accessory->activeEffect())->fileURI().lastPathComponent() == String("offscreen.fx"));
    auto model = context->createModel();
    project->addModel(model);
    const Effect *passive =
        project->upcastEffect(model->findOffscreenPassiveRenderTargetEffect("s_normalMapRenderTarget"));
    REQUIRE(passive);
    CHECK(passive->fileURI().lastPathComponent() == String("main.fx"));
}

#if BX_PLATFORM_OS_DESKTOP
TEST_CASE("effect_cache_stores_a_compact_typed_header_and_checks_included_sources", "[emapp][effect]")
{
    test::TestScope scope;
    String directory;
    StringUtils::format(
        directory, NANOEM_TEST_OUTPUT_PATH "/effect-cache-%lld", static_cast<long long>(bx::getHPCounter()));
    REQUIRE(bx::make(directory.c_str()));
    json_object_dotset_string(
        json_object(scope.application()->applicationConfiguration()), "plugin.effect.cache.path", directory.c_str());
    auto context = scope.createProject();
    Project *project = context->m_project;
    project->setEffectPluginEnabled(true);
    project->setCompiledEffectCacheEnabled(true);
    Progress progress(project, 0);
    Error error;
    String sourcePath(directory);
    sourcePath.append(".fx");
    const URI source = URI::createFromFilePath(sourcePath);
    const URI include = Effect::resolveURI(source, "fxsub");
    auto writeFile = [&](const URI &uri, const String &contents) {
        FileWriterScope writer;
        REQUIRE(writer.open(uri, error));
        FileUtils::write(writer.writer(), contents, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
    };
    String program;
    StringUtils::format(program,
        "#include \"%s\"\n"
        "float4 vs(float4 p : POSITION) : POSITION { return p; }\n"
        "float4 ps() : COLOR0 { return kColor; }\n"
        "technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }\n",
        include.lastPathComponent().c_str());
    writeFile(source, program);
    writeFile(include, String("#define kColor float4(0.8, 0.4, 0.1, 1)\n"));
    URI resolved;
    Effect *effect = project->createEffect();
    REQUIRE(project->loadEffectFromSource(source, effect, resolved, progress, error));
    REQUIRE_FALSE(error.hasReason());
    project->destroyEffect(effect);
    bx::FilePath path(directory.c_str());
    {
        bx::DirectoryReader reader;
        REQUIRE(bx::open(&reader, path));
        bx::FileInfo entry;
        do {
            REQUIRE(bx::read(&reader, &entry, sizeof(entry)) == sizeof(entry));
        } while (entry.type != bx::FileType::File);
        path.join(entry.filePath);
    }
    {
        FileReaderScope reader(project->translator());
        REQUIRE(reader.open(URI::createFromFilePath(path.getCPtr()), error));
        nanoem_u32_t header[4] = {};
        REQUIRE(FileUtils::readTyped(reader.reader(), header, error) == sizeof(header));
        CHECK(header[0] == nanoem_fourcc('n', 'm', 'C', 'I'));
        CHECK(header[1] > 0);
        CHECK(header[2] > 0);
        CHECK(header[3] == sizeof(nanoem_u64_t) + include.lastPathComponent().size() + 1);
        CHECK(reader.reader()->size() == sizeof(header) + 32 + header[2] + header[3]);
    }
    // The entry file is unchanged. A stale program must not mask a missing include.
    REQUIRE(FileUtils::deleteFile(include));
    Effect *retry = project->createEffect();
    CHECK_FALSE(project->loadEffectFromSource(source, retry, resolved, progress, error));
    CHECK(error.hasReason());
    project->destroyEffect(retry);
    scope.deleteFile(source.absolutePathConstString());
    scope.deleteFile(path.getCPtr());
    CHECK(bx::remove(directory.c_str()));
}
#endif

TEST_CASE("effect_attached_source_takes_precedence_over_binary", "[emapp][effect]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    project->setEffectPluginEnabled(true);
    Progress progress(project, 0);
    Error error;
    const URI source = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/attached-precedence.fx");
    const URI binary = Effect::resolveURI(source, Effect::kBinaryFileExtension);
    const URI drawable = Effect::resolveURI(source, "x");
    {
        FileWriterScope writer;
        REQUIRE(writer.open(source, error));
        FileUtils::write(writer.writer(), String(
            "float4 vs(float4 p : POSITION) : POSITION { return p; }\n"
            "float4 ps() : COLOR0 { return 1; }\n"
            "technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }\n"),
            error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
    }
    ByteArray product;
    REQUIRE(Effect::compileFromSource(source, project->fileManager(), false, product, progress, error));
    {
        FileWriterScope writer;
        REQUIRE(writer.open(binary, error));
        FileUtils::write(writer.writer(), product, error);
        writer.commit(error);
        REQUIRE_FALSE(error.hasReason());
    }
    auto attach = [&]() {
        Accessory *accessory = context->createAccessory();
        accessory->setFileURI(drawable);
        project->addAccessory(accessory);
        REQUIRE(project->loadAttachedDrawableEffect(accessory, progress, error));
        REQUIRE_FALSE(error.hasReason());
        Effect *effect = project->upcastEffect(accessory->activeEffect());
        REQUIRE(effect);
        return effect;
    };
    Effect *first = attach();
    CHECK(first->fileURI().equalsTo(source));
    CHECK(attach() == first);
    scope.deleteFile(source.absolutePathConstString());
    CHECK(attach()->fileURI().equalsTo(binary));
    scope.deleteFile(binary.absolutePathConstString());
}
