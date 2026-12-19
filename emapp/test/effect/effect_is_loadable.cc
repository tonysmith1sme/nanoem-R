/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/Accessory.h"
#include "emapp/Effect.h"
#include "emapp/FileUtils.h"
#include "emapp/Progress.h"
#include "emapp/Project.h"

using namespace nanoem;

TEST_CASE("effect_is_loadable", "[emapp][effect]")
{
    CHECK(Effect::isLoadableExtension("fx"));
    CHECK(Effect::isLoadableExtension("fX"));
    CHECK(Effect::isLoadableExtension("FX"));
    CHECK(Effect::isLoadableExtension("fxsub"));
    CHECK(Effect::isLoadableExtension("FxSub"));
    CHECK(Effect::isLoadableExtension("FXSUB"));
}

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
