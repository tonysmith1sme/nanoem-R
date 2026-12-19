/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Accessory.h"
#include "emapp/Effect.h"
#include "emapp/FileUtils.h"
#include "emapp/internal/project/PMM.h"

using namespace nanoem;
using namespace test;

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
