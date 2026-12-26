/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is licensed under MIT license. for more details, see LICENSE.txt.
 */

#define CATCH_CONFIG_FAST_COMPILE
#include <catch2/catch.hpp>

#include "fx9_test_common.h"
#include "fx9/EffectSourcePipeline.h"
#include "effect.pb-c.h"

#include <string>
#include <vector>

using namespace fx9;

TEST_CASE("ray-mmd keeps normal and lighting math finite for a cleared opaque layer", "[fx9][ray-mmd]")
{
    const std::string source =
        "float3 DecodeNormal(float3 enc) { float2 xy = enc.xy * 4 - 2; float f = dot(xy, xy);"
        "float g = sqrt(1 - f / 4); return normalize(float3(xy * g, f / 2 - 1)); }\n"
        "float3 EncodeYcbcr(float3 col) { col = sqrt(col); return col; }\n"
        "void DecodeGbuffer(float3 enc, out float3 n) { n = DecodeNormal(enc); }\n";
    const std::string path = GENERATE("ray-mmd-1.5.2/Shader/gbuffer.fxsub", "Shader/GBuffer.fxsub");
    const std::string result = translation::prepareEffectSource(path, source);
    CHECK(result.find("sqrt(saturate(1 - f / 4))") != std::string::npos);
    CHECK(result.find("sqrt(max(col, 0.0f))") != std::string::npos);
    CHECK(translation::prepareEffectSource(path, result) == result);
    CHECK(translation::prepareEffectSource("other.fxsub", source) == source);
    const std::string unrelated("float g = sqrt(1 - f / 4);");
    CHECK(translation::prepareEffectSource(path, unrelated) == unrelated);
}

TEST_CASE("SJ rim light preserves the scene outside the depth mask", "[fx9][rim-light]")
{
    const std::string source =
        "float4 PS_RimLightBuffer(float4 DepthColor : TEXCOORD) : COLOR {"
        "float2 normal = normalize(float3(DepthColor.r * 2.0f - 1.0f, DepthColor.g * 2.0f - 1.0f, 0));"
        "return float4(normal, 0, 1); }";
    const std::string path("RimLight/SJ_RimLight.fx");
    const std::string result = translation::prepareEffectSource(path, source);
    CHECK(result.find("normalize(") == std::string::npos);
    CHECK(result.find("normal *= rsqrt(max(dot(normal, normal), 1e-12f))") != std::string::npos);
    CHECK(translation::prepareEffectSource(path, result) == result);
    CHECK(translation::prepareEffectSource("other.fx", source) == source);
}

TEST_CASE("modern ray supplies the final SSGI view ray exactly once", "[fx9][ray-mmd]")
{
    const std::string path = GENERATE("ray-mmd-alpha/Shader/PostProcessSSGI.fxsub", "PostProcessSSGI.fxsub");
    const std::string source =
        "float4x4 matProjectInverse;\r\n"
        "float4 SSGIUpSampleVS(in float4 Position : POSITION,\r\n"
        "    in float2 Texcoord : TEXCOORD, out float4 oTexcoord : TEXCOORD0,\r\n"
        "    uniform float2 dstOffset, uniform float2 srcOffset) : POSITION\r\n"
        "{ oTexcoord = float4(Texcoord + dstOffset, Texcoord + srcOffset); return Position; }\r\n"
        "float4 SSGIFinalCombinePS(in float4 uv : TEXCOORD0, in float3 viewdir : TEXCOORD1) : COLOR\r\n"
        "{ return float4(normalize(viewdir), uv.x); }\r\n";
    const std::string fixed = translation::prepareEffectSource(path, source);
    CHECK(fixed.find("oTexcoord : TEXCOORD0, out float3 nanoemViewRay : TEXCOORD1,") != std::string::npos);
    CHECK(fixed.find("{ nanoemViewRay = -mul(Position, matProjectInverse).xyz;") != std::string::npos);
    CHECK(translation::prepareEffectSource(path, fixed) == fixed);
    CHECK(translation::prepareEffectSource("Other.fxsub", source) == source);
    std::string authored(source);
    authored.insert(authored.find("uniform float2 dstOffset"), "out float3 viewRay : TEXCOORD1, ");
    CHECK(translation::prepareEffectSource(path, authored) == authored);
}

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

TEST_CASE("fx9 keeps fractional channels in a float4 annotation starting with zero", "[fx9][ray-mmd]")
{
    const char *source = R"(
#define MIDPOINT_8_BIT (127.0f / 255.0f)
texture EnvLightMap : OFFSCREENRENDERTARGET <
    float4 ClearColor = { 0, MIDPOINT_8_BIT, 0, MIDPOINT_8_BIT };
>;
float4 vs(float4 pos : POSITION) : POSITION { return pos; }
float4 ps() : COLOR0 { return 1; }
technique Main {
    pass P {
        VertexShader = compile vs_3_0 vs();
        PixelShader = compile ps_3_0 ps();
    }
}
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiled = compiler.compile(source, "clear.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_parameters == 1);
    const auto *parameter = effect->parameters[0];
    REQUIRE(parameter->n_annotations == 1);
    const auto *color = parameter->annotations[0];
    REQUIRE(color->value_case == FX9__EFFECT__ANNOTATION__VALUE_FVAL4);
    CHECK(color->fval4->x == 0.0f);
    CHECK(color->fval4->y == Approx(127.0f / 255.0f));
    CHECK(color->fval4->z == 0.0f);
    CHECK(color->fval4->w == Approx(127.0f / 255.0f));
}

TEST_CASE("ray-mmd retains the authored shadow filter and depth falloff", "[fx9][ray-mmd]")
{
    const std::string source =
        "#define SHADOW_BLUR_COUNT 6\n"
        "float radius = 2.0 / SHADOW_MAP_SIZE;\n"
        "float shadow = exp(-20 * (receiverDepth - depth));\n"
        "float2 offset1 = coord + offset;\n"
        "float2 offset2 = coord - offset;\n"
        "float weight = BilateralWeight(r, depth1, center_d, SHADOW_BLUR_COUNT, 10);\n";
    CHECK(translation::prepareEffectSource("ray-mmd-1.5.2/shader/ShadowMap.fxsub", source) == source);
}

TEST_CASE("ray-mmd HLSL preserves configured occlusion and caps only large shadow maps", "[fx9][ray-mmd]")
{
    const std::string source = translation::prepareEffectSource("ray-mmd-1.5.2/ray.fx", "#include \"ray.conf\"\n");
    const auto start = source.find("#if NANOEM_OUTPUT_SHADER_LANGUAGE_HLSL");
    REQUIRE(start != std::string::npos);
    const auto hlsl = source.substr(start);
    CHECK(hlsl.find("#undef SSDO_QUALITY") == std::string::npos);
    CHECK(hlsl.find("#undef MULTI_LIGHT_ENABLE") == std::string::npos);
    CHECK(hlsl.find("#undef IBL_QUALITY") == std::string::npos);
    CHECK(hlsl.find("#undef SSR_QUALITY") == std::string::npos);
    CHECK(hlsl.find("#undef SSSS_QUALITY") == std::string::npos);
    CHECK(hlsl.find("#undef HDR_BLOOM_MODE") == std::string::npos);
    CHECK(hlsl.find("#if SUN_SHADOW_QUALITY > 3\n#undef SUN_SHADOW_QUALITY") != std::string::npos);
}

TEST_CASE("ray-mmd blends emission with decoded transparency", "[fx9][ray-mmd]")
{
    const std::string source = "DecodeGbuffer(MRT5, MRT6, MRT7, MRT8, material);\n"
                               "lighting += lerp(emissive0, emissive1, MRT8.a);";
    const std::string path = "ray-mmd-1.5.2/Shader/ShadingMaterials.fxsub";
    const std::string output = translation::prepareEffectSource(path, source);
    CHECK(output.find("lerp(emissive0, emissive1, saturate(material.alpha))") != std::string::npos);
    CHECK(translation::prepareEffectSource(path, output) == output);
    CHECK(translation::prepareEffectSource("other/ShadingMaterials.fxsub", source) == source);
}

TEST_CASE("ray-mmd shadow casters and receivers share the backend profile", "[fx9][ray-mmd]")
{
    using Language = Compiler::LanguageType;
    const auto language = GENERATE(Language::kLanguageTypeHLSL, Language::kLanguageTypeMSL);
    const bool caster = GENERATE(false, true);
    const int quality = GENERATE(0, 2, 5);
    const std::string config = "#define SUN_SHADOW_QUALITY " + std::to_string(quality) + R"(
#define SSDO_QUALITY 5
#define IBL_QUALITY 2
#define OUTLINE_QUALITY 3
#define MULTI_LIGHT_ENABLE 1
#define SSR_QUALITY 2
#define SSSS_QUALITY 1
#define HDR_BLOOM_MODE 4
)";
    const char *source = R"(
#include "ray.conf"
#if SUN_SHADOW_QUALITY != EXPECTED_SHADOW || SSDO_QUALITY != 5 || OUTLINE_QUALITY != 3
#error unexpected shadow or outline settings
#endif
#if IBL_QUALITY != 2 || MULTI_LIGHT_ENABLE != 1 || SSR_QUALITY != 2 || SSSS_QUALITY != 1 || HDR_BLOOM_MODE != 4
#error unexpected lighting settings
#endif
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps() : COLOR0 { return 1; }
technique Main {
    pass SSDO {
        VertexShader = compile vs_3_0 vs();
        PixelShader = compile ps_3_0 ps();
    }
}
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(language);
        compiler.setDefineMacro("EXPECTED_SHADOW", std::to_string(quality > 3 ? 3 : quality));
        std::string program(source);
        if (caster) {
            compiler.addIncludeSource("../ray.conf", config);
            program.insert(program.find("ray.conf"), "../");
            compiled = compiler.compile(program, "ray-mmd-1.5.2/Shader/PSSM1.fx", product);
        }
        else {
            compiler.addIncludeSource("ray-mmd-1.5.2/ray.conf", config);
            compiled = compiler.compile(program, "ray-mmd-1.5.2/ray.fx", product);
        }
    }
    Compiler::terminate();
    INFO(product.sink.info);
    INFO(product.sink.builder);
    REQUIRE(compiled);
    REQUIRE(product.hasAllPassCompiled());
    REQUIRE_FALSE(product.message.empty());
}

TEST_CASE("fx9 applies alpha test once to COLOR0 only when enabled", "[fx9][output]")
{
    // Catch2 binds its arguments by reference. Use enum values directly so a
    // C++11 test does not require storage for the facade's constexpr members.
    using Language = Compiler::LanguageType;
    const auto language = GENERATE(Language::kLanguageTypeHLSL, Language::kLanguageTypeMSL, Language::kLanguageTypeGLSL);
    const char *source = R"(
float4 tint;
float4 vs(float4 pos : POSITION) : POSITION { return pos; }
float4 ps() : COLOR0 { return tint; }
float2 dataPS() : COLOR0 { return tint.xy; }
struct Outputs { float4 a : COLOR0; float4 b : COLOR1; };
Outputs mrt() { Outputs r; r.a = tint; r.b = 1 - tint; return r; }
technique Main {
    pass Disabled {
        AlphaTestEnable = false; AlphaFunc = GREATER; AlphaRef = 128;
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps();
    }
    pass Enabled {
        AlphaTestEnable = true; AlphaFunc = GREATER; AlphaRef = 128; SRGBWriteEnable = true;
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps();
    }
    pass Multiple {
        AlphaTestEnable = true; AlphaFunc = GREATER; AlphaRef = 128;
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 mrt();
    }
    pass Always {
        AlphaTestEnable = true; AlphaFunc = ALWAYS; AlphaRef = 128;
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps();
    }
    pass Inherited {
        AlphaBlendEnable = false;
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps();
    }
    pass TestOnly {
        AlphaTestEnable = true;
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 mrt();
    }
    pass ReferenceOnly {
        AlphaRef = 128;
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps();
    }
    pass Data {
        VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 dataPS();
    }
}
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(language);
        compiled = compiler.compile(source, "alpha.fx", product);
    }
    Compiler::terminate();
    CAPTURE(language);
    INFO(product.sink.info);
    REQUIRE(compiled);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    bool hasOutputState = false;
    for (size_t i = 0; i < effect->n_metadata; ++i) {
        const auto *item = effect->metadata[i];
        if (std::string(item->name) == "pixelShaderOutputState") {
            hasOutputState = std::string(item->value) == "1";
        }
    }
    CHECK(hasOutputState);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 8);
    for (size_t i = 0; i < effect->techniques[0]->n_passes; ++i) {
        CAPTURE(effect->techniques[0]->passes[i]->name);
        const auto *shader = effect->techniques[0]->passes[i]->pixel_shader;
        REQUIRE(shader);
        const std::string code = language == Compiler::kLanguageTypeHLSL ? shader->hlsl :
            language == Compiler::kLanguageTypeMSL ? shader->msl : shader->glsl;
        INFO(code);
        const auto first = code.find("discard");
        if (i == 1 || i == 2 || i == 4 || i == 5 || i == 6) {
            REQUIRE(first != std::string::npos);
            CHECK(code.find("discard", first + 1) == std::string::npos);
            CHECK(code.find(i == 4 || i == 5 ? "0.003921" : "0.50196") != std::string::npos);
            if (i >= 4) {
                CHECK(code.find(" < ") != std::string::npos);
            }
        }
        else {
            CHECK(first == std::string::npos);
        }
        CHECK((code.find("pow(") != std::string::npos) == (i == 1));
    }
}

TEST_CASE("fx9 initializes unwritten lanes of depth outputs", "[fx9][entrypoint]")
{
    const char *source = R"(
void vs(float4 p : POSITION, out float4 depth : TEXCOORD1, out float4 pos : POSITION) {
    depth.z = p.z;
    pos = p;
}
float4 ps(float4 depth : TEXCOORD1) : COLOR0 {return depth.z;}
technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "depth-output.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 1);
    const auto *pass = effect->techniques[0]->passes[0];
    REQUIRE(pass->vertex_shader);
    REQUIRE(pass->vertex_shader->hlsl);
    const std::string code(pass->vertex_shader->hlsl);
    INFO(code);
    const auto write = code.find("depth.z =");
    REQUIRE(write != std::string::npos);
    CHECK(code.find("depth = 0.0f") < write);
}

TEST_CASE("fx9 keeps a local sampler alias bound to the original texture and sampler", "[fx9][entrypoint]")
{
    const char *source = R"(
texture2D normalTexture;
sampler normalMap = sampler_state {Texture = <normalTexture>;};
float4 vs(float4 p : POSITION) : POSITION {return p;}
float4 sampleNormal(sampler s, float2 uv) {return tex2Dlod(s, float4(uv,0,0));}
float4 ps() : COLOR0 {
    sampler local = normalMap;
    return sampleNormal(local, float2(0,1)) + tex2D(local, float2(1,0));
}
technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "sampler-alias.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 1);
    const auto *pass = effect->techniques[0]->passes[0];
    REQUIRE(pass->pixel_shader);
    REQUIRE(pass->pixel_shader->hlsl);
    const std::string code(pass->pixel_shader->hlsl);
    INFO(code);
    CHECK(code.find("normalMap.Sample(") != std::string::npos);
    CHECK(code.find("sampleNormal(normalMap, _normalMap_sampler") != std::string::npos);
    CHECK(code.find("= normalMap;") == std::string::npos);
}

TEST_CASE("fx9 binds pass constants before following shader outputs", "[fx9][entrypoint]")
{
    const char *source = R"(
void vs(in float4 p : POSITION, uniform int layer, out float2 uv : TEXCOORD0, out float4 pos : POSITION) {
    uv = p.xy;
    pos = p + float4(layer, 0, 0, 0);
}
void ps(in float2 uv : TEXCOORD0, uniform float weight, out float4 color : COLOR0) {
    color = float4(uv * weight, 0, 1);
}
technique T {
    pass A { VertexShader = compile vs_3_0 vs(0); PixelShader = compile ps_3_0 ps(0.5); }
    pass B { VertexShader = compile vs_3_0 vs(3); PixelShader = compile ps_3_0 ps(1.5); }
}
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "cascade.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    CHECK(product.numCompiledPasses == 2);
}

TEST_CASE("fx9 resolves scalar and vector reciprocal intrinsics in lighting passes", "[fx9][intrinsic]")
{
    const char *source = R"(
float3 delta;
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps() : COLOR0 {
    float weight = rcp(1.0 + dot(delta, delta));
    return float4(rcp(abs(delta) + 1.0), weight);
}
technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "attenuation.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    CHECK(product.numCompiledPasses == 1);
}

TEST_CASE("fx9 selects scalar branches per channel for vector conditions", "[fx9][constructor]")
{
    const char *source = R"(
float3 rgb;
float threshold;
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps(uniform bool horizontal) : COLOR0 {
    float3 mask = (rgb < threshold) ? 0 : 1;
    return float4(mask, horizontal ? 0.25 : 0.75);
}
technique T {
    pass X { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(true); }
    pass Y { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(false); }
}
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "vector-select.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    REQUIRE(product.numCompiledPasses == 2);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 2);
    for (size_t i = 0; i < 2; ++i) {
        const auto *shader = effect->techniques[0]->passes[i]->pixel_shader;
        REQUIRE(shader);
        REQUIRE(shader->hlsl);
        const std::string code(shader->hlsl);
        INFO(code);
        CHECK(code.find("all(") == std::string::npos);
        CHECK(code.find("bool3") != std::string::npos);
    }
}

TEST_CASE("fx9 preserves both lanes of directional blur masks", "[fx9][constructor]")
{
    const char *source = R"(
float2 uv;
int tap;
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps(uniform bool horizontal) : COLOR0 {
    float2 offset = uv * tap * bool2(horizontal, !horizontal);
    return float4(uv - offset, bool2(!horizontal, horizontal) * tap);
}
technique T {
    pass X { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(true); }
    pass Y { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(false); }
}
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "directional-blur.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    REQUIRE(product.numCompiledPasses == 2);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 2);
    for (size_t i = 0; i < 2; ++i) {
        const auto *shader = effect->techniques[0]->passes[i]->pixel_shader;
        REQUIRE(shader);
        REQUIRE(shader->hlsl);
        const std::string code(shader->hlsl);
        INFO(code);
        CHECK(code.find("bool2(") != std::string::npos);
        CHECK(code.find(i == 0 ? "= true;" : "= false;") != std::string::npos);
    }
}

TEST_CASE("fx9 scalar constructors preserve fractional texture coordinates", "[fx9][constructor]")
{
    const char *source = R"(
int tap;
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps() : COLOR0 {
    return float4(tap / float(8), float(tap) / 8, tap / (float)8, tap / 8);
}
technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "weight.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 1);
    const auto *shader = effect->techniques[0]->passes[0]->pixel_shader;
    REQUIRE(shader);
    REQUIRE(shader->hlsl);
    const std::string code(shader->hlsl);
    INFO(code);
    CHECK(code.find("float(u_tap) / 8.0f") != std::string::npos);
    const auto integerDivision = code.find("u_tap / 8");
    REQUIRE(integerDivision != std::string::npos);
    CHECK(code.find("u_tap / 8", integerDivision + 1) == std::string::npos);
}

TEST_CASE("fx9 links unindexed COLOR across shader stages", "[fx9][varying]")
{
    using Language = Compiler::LanguageType;
    const auto language = GENERATE(Language::kLanguageTypeHLSL, Language::kLanguageTypeMSL);
    const char *source = R"(
struct V { float4 pos : POSITION; float2 uv : TEXCOORD1; float4 tint : COLOR; };
V vs(float4 p : POSITION) { V o; o.pos = p; o.uv = p.xy; o.tint = p.zyxw; return o; }
float4 ps(V i, uniform bool useTint) : COLOR { return useTint ? i.tint : i.uv.xyxy; }
technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(true); } }
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(language);
        compiled = compiler.compile(source, "color-varying.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    REQUIRE(product.hasAllPassCompiled());
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 1);
    const auto *pass = effect->techniques[0]->passes[0];
    REQUIRE(pass->vertex_shader);
    REQUIRE(pass->pixel_shader);
    const bool hlsl = language == Compiler::kLanguageTypeHLSL;
    const std::string vs(hlsl ? pass->vertex_shader->hlsl : pass->vertex_shader->msl);
    const std::string ps(hlsl ? pass->pixel_shader->hlsl : pass->pixel_shader->msl);
    INFO(vs);
    CHECK(vs.find("gl_Position = vs_output_t.pos") != std::string::npos);
    CHECK(vs.find("gl_Position = vs_output_t.tint") == std::string::npos);
    CHECK(vs.find("v_color0 = vs_output_t.tint") != std::string::npos);
    CHECK(ps.find("v_color0") != std::string::npos);
}

TEST_CASE("fx9 pads integer vertex outputs without floating constants", "[fx9][varying]")
{
    using Language = Compiler::LanguageType;
    const auto language = GENERATE(Language::kLanguageTypeHLSL, Language::kLanguageTypeMSL);
    const char *source = R"(
struct VSOut { float4 position : POSITION; int2 index : TEXCOORD0; };
VSOut vs(float4 p : POSITION) {
    VSOut o; o.position = p; o.index = int2(p.xy); return o;
}
float4 ps(int2 index : TEXCOORD0) : COLOR0 { return float4(index, 0, 1); }
technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(language);
        compiled = compiler.compile(source, "integer-varying.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    REQUIRE(product.hasAllPassCompiled());
    REQUIRE_FALSE(product.message.empty());
}

TEST_CASE("fx9 float modulo preserves interpolated texture indices", "[fx9][constructor]")
{
    const char *source = R"(
float tap;
float4 vs(float4 p : POSITION) : POSITION { return p; }
float4 ps() : COLOR0 {
    return float4((tap % 256 + 0.5) / 256, 0, 0, 1);
}
technique T { pass P { VertexShader = compile vs_3_0 vs(); PixelShader = compile ps_3_0 ps(); } }
)";
    Compiler::initialize();
    Compiler::EffectProduct product;
    bool compiled = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(Compiler::kLanguageTypeHLSL);
        compiled = compiler.compile(source, "remainder.fx", product);
    }
    Compiler::terminate();
    INFO(product.sink.info);
    REQUIRE(compiled);
    auto release = [](Fx9__Effect__Effect *effect) { fx9__effect__effect__free_unpacked(effect, nullptr); };
    std::unique_ptr<Fx9__Effect__Effect, decltype(release)> effect(
        fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()), release);
    REQUIRE(effect);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 1);
    const auto *shader = effect->techniques[0]->passes[0]->pixel_shader;
    REQUIRE(shader);
    REQUIRE(shader->hlsl);
    const std::string code(shader->hlsl);
    INFO(code);
    CHECK(code.find("trunc(") == std::string::npos);
}

TEST_CASE("fx9 reports short vector constructors before the SPIR-V builder", "[fx9][constructor]")
{
    using Language = Compiler::LanguageType;
    const auto language = GENERATE(Language::kLanguageTypeHLSL, Language::kLanguageTypeMSL);
    const auto expression = GENERATE("float4(uv)", "float4(uv, w)", "(float4)uv", "float4(float3(uv), w)");
    auto source = [](const char *value) {
        return std::string("float2 uv; float w;\n"
                           "float4 vs(float4 p : POSITION) : POSITION { return p; }\n"
                           "float4 ps() : COLOR0 { return ") +
            value + "; }\ntechnique T { pass P { VertexShader = compile vs_3_0 vs(); "
                    "PixelShader = compile ps_3_0 ps(); } }";
    };
    Compiler::initialize();
    Compiler::EffectProduct invalid, valid;
    bool acceptedInvalid = false, acceptedValid = false;
    {
        Compiler compiler(ECoreProfile, EShMsgDefault);
        compiler.setTargetLanguage(language);
        acceptedInvalid = compiler.compile(source(expression), "short.fx", invalid);
        // A bad attachment must not poison the next one in the same PMM.
        acceptedValid = compiler.compile(source("float4(uv, (float2)w)"), "next.fx", valid);
    }
    Compiler::terminate();
    CAPTURE(language, expression);
    INFO(invalid.sink.info);
    CHECK_FALSE(acceptedInvalid);
    CHECK(invalid.sink.info.find("not enough components") != std::string::npos);
    INFO(valid.sink.info);
    CHECK(acceptedValid);
    CHECK(valid.numCompiledPasses == 1);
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
