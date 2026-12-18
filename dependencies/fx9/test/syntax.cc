/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is licensed under MIT license. for more details, see LICENSE.txt.
 */

#define CATCH_CONFIG_FAST_COMPILE
#include <catch2/catch.hpp>

#include "fx9_test_common.h"
#include "fx9/EffectSourcePipeline.h"

#include <string>
#include <vector>

using namespace fx9;

TEST_CASE("ray-mmd keeps sphere highlights separate from deferred albedo", "[fx9][ray-mmd]")
{
    const std::string source = "return float4(GetSpecularHighlight(normal, coord), 0);\n";
    const std::string result = translation::prepareEffectSource("ray-mmd-1.5.2/Main/main.fxsub", source);
    CHECK(result.find("GetSpecularHighlight(normal, coord)") != std::string::npos);
    CHECK(result.find("MaterialDiffuse") == std::string::npos);
}

TEST_CASE("ray-mmd preserves both packed lighting layers and their decoder", "[fx9][ray-mmd]")
{
    const std::string base = "ray-mmd-1.5.2/";
    const std::string opaque = "oColor0 = EncodeYcbcr(screenPosition, diffuse, specular);";
    const std::string transparent = "oColor1 = EncodeYcbcr(screenPosition, diffuse2, specular2);";
    const std::string clear = "oColor0 = EncodeYcbcr(screenPosition, 0, 0);";
    for (const char *path : { "Skybox/Sky Hemisphere/Sky with lighting.fx",
             "shader/skylighting.fxsub", "shader/skylighting_fast.fxsub" }) {
        CAPTURE(path);
        const std::string shader = translation::prepareEffectSource(base + path,
            opaque + "\n" + transparent + "\n" + clear + "\n");
        CHECK(shader.find(opaque) != std::string::npos);
        CHECK(shader.find(transparent) != std::string::npos);
        CHECK(shader.find(clear) != std::string::npos);
    }
    const std::string decode = "DecodeYcbcr(source, coord, screenPosition, ViewportOffset2, diffuse, specular);";
    const std::string output = "oColor0 = float4(diffuse * material.albedo + specular, material.linearDepth);";
    const std::string result =
        translation::prepareEffectSource(base + "shader/ShadingMaterials.fxsub", decode + "\n" + output + "\n");
    CHECK(result.find(decode) != std::string::npos);
    CHECK(result.find("diffuse += material.albedo") == std::string::npos);
    CHECK(result.find(output) != std::string::npos);
}

TEST_CASE("syntax")
{
    static const std::vector<std::string> kEffectNames = {
        "add",
        "and",
        "div",
        "for",
        "function",
        "ge",
        "global_variables",
        "gt",
        "if",
        "le",
        "lt",
        "minus",
        "mul",
        "or",
        "stray_backslash",
        "struct",
    };
    const std::string name = GENERATE(from_range(kEffectNames));
    compileAllPassesEffect(std::string(FX9_TEST_EFFECT_FIXTURES_PATH) + "/syntax/" + name + ".fx");
}
