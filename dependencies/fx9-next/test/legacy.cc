/*
   This file is licensed under MIT license. See LICENSE.txt for details.
 */

#define CATCH_CONFIG_FAST_COMPILE
#include <catch2/catch.hpp>

#include "fx9next/Compiler.h"
#include "fx9next/LegacyShader.h"
#include "fx9next/Parser.h"
#include "fx9next/Preprocessor.h"
#include "fx9next/RenderState.h"
#include "effect.pb-c.h"

#include <algorithm>
#include <cstring>
#include <memory>

using namespace fx9next;

namespace {

const char kEffect[] =
    "texture2D Work : RENDERCOLORTARGET < float2 ViewPortRatio = { 1.0/2, 0.5 }; >;\n"
    "sampler2D WorkSampler : register(s3) = sampler_state {\n"
    "    Texture = <Work>; MinFilter = Linear; AddressU = Clamp; MipMapLodBias = -0.5; };\n"
    "float Gain : register(c4) = 1.0;\n"
    "struct Varyings { float4 position : POSITION; float2 uv : TEXCOORD0; };\n"
    "Varyings VS(float4 p : POSITION, uniform float2 scale) {\n"
    "    Varyings v; v.position = p; v.uv = p.xy * scale; return v; }\n"
    "float4 PS(Varyings v, uniform sampler2D smp) : COLOR0 {\n"
    "    if (v.uv.x < 0) return 0; return tex2D(smp, v.uv) * Gain; }\n"
    "technique T < string Script = \"Pass=P;\"; > { pass P {\n"
    "    AlphaTestEnable = true; AlphaRef = 16; AlphaFunc = Greater; SRGBWriteEnable = true;\n"
    "    VertexShader = compile vs_3_0 VS(float2(0.5, 1));\n"
    "    PixelShader = compile ps_3_0 PS(WorkSampler); } }\n";

struct FreeEffect {
    void operator()(Fx9__Effect__Effect *effect) const
    {
        fx9__effect__effect__free_unpacked(effect, nullptr);
    }
};
typedef std::unique_ptr<Fx9__Effect__Effect, FreeEffect> EffectPtr;

EffectPtr
unpack(const Compiler::EffectProduct &product)
{
    return EffectPtr(fx9__effect__effect__unpack(nullptr, product.message.size(), product.message.data()));
}

} /* namespace anonymous */

TEST_CASE("fx9next legacy mode preserves shader code and extracts effect metadata")
{
    Parser parser;
    TranslationUnit unit;
    std::string error;
    const std::string original(kEffect);
    const bool parsed = parser.parse(original, "legacy.fx", unit, error, true);
    INFO(error);
    REQUIRE(parsed);
    CHECK(unit.shaderSource.size() == original.size());
    CHECK(std::count(unit.shaderSource.begin(), unit.shaderSource.end(), '\n') ==
        std::count(original.begin(), original.end(), '\n'));
    CHECK(unit.shaderSource.find("if (v.uv.x < 0) return 0;") != std::string::npos);
    CHECK(unit.shaderSource.find("register(s3)") != std::string::npos);
    CHECK(unit.shaderSource.find("register(c4)") != std::string::npos);
    CHECK(unit.shaderSource.find("technique") == std::string::npos);
    CHECK(unit.shaderSource.find("RENDERCOLORTARGET") == std::string::npos);
    CHECK(unit.shaderSource.find("sampler_state") == std::string::npos);
    REQUIRE(unit.variables.size() >= 2);
    REQUIRE(unit.variables[0].annotations.size() == 1);
    const Annotation &ratio = unit.variables[0].annotations[0];
    CHECK(ratio.kind == Annotation::kAnnFloat4);
    CHECK(ratio.components[0] == 0.5);
    CHECK(ratio.components[1] == 0.5);
    CHECK(unit.variables[1].textureName == "Work");
    REQUIRE(unit.functions.size() == 2);
    CHECK(unit.functions[0].body.get() == nullptr);
    REQUIRE(unit.functions[0].params.size() == 2);
    CHECK(unit.functions[0].params[1].isUniform);
    REQUIRE(unit.techniques.size() == 1);
    REQUIRE(unit.techniques[0].passes.size() == 1);
    const Pass &pass = unit.techniques[0].passes[0];
    REQUIRE(pass.states.size() == 6);
    REQUIRE(pass.states[4].compileArguments.size() == 1);
    REQUIRE(pass.states[5].compileArguments.size() == 1);
    CHECK(pass.states[4].compileArguments[0] == "float2(0.5, 1)");
    CHECK(pass.states[5].compileArguments[0] == "WorkSampler");
}

TEST_CASE("fx9next retains the host's macros across effect files only")
{
    Preprocessor pp;
    pp.setMacro("HOST", "1");
    pp.addIncludeSource("guard.fxsub", "#ifndef ONCE\n#define ONCE\nint value = HOST;\n#endif\n");
    std::string result, error;
    REQUIRE(pp.process("#include \"guard.fxsub\"\n#undef HOST\n", "one.fx", result, error));
    CHECK(result.find("int value = 1;") != std::string::npos);
    CHECK_FALSE(pp.containsMacro("ONCE"));
    CHECK(pp.containsMacro("HOST"));
    REQUIRE_FALSE(pp.process("#define TEMP\n#include \"missing-mme-file.fxsub\"\n", "broken.fx", result, error));
    CHECK_FALSE(pp.containsMacro("TEMP"));
    REQUIRE(pp.process("#include \"guard.fxsub\"\n", "two.fx", result, error));
    CHECK(result.find("int value = 1;") != std::string::npos);
    CHECK(error.empty());
}

TEST_CASE("fx9next preprocessor resolves adjacent includes without expanding quoted script text")
{
    Preprocessor pp;
    pp.setMacro("Pass", "wrong");
    pp.addIncludeSource("effects/a/shared.fxsub", "float localA;\n");
    pp.addIncludeSource("effects/b/shared.fxsub", "float localB;\n");
    const std::string source =
        "/* ignore this directive\n#include \"missing.fxsub\"\n*/\n"
        "#include \"./shared.fxsub\"\n"
        "string Script = \"Pass=P;//literal\"; // comment\n";
    std::string result, error;
    REQUIRE(pp.process(source, "effects\\b\\main.fx", result, error));
    CHECK(result.find("float localB;") != std::string::npos);
    CHECK(result.find("localA") == std::string::npos);
    CHECK(result.find("\"Pass=P;//literal\"") != std::string::npos);
    CHECK(result.find("comment") == std::string::npos);
    CHECK_FALSE(pp.process(source, "other/main.fx", result, error));
    CHECK(error.find("ambiguous include") != std::string::npos);
}

TEST_CASE("fx9next recognizes all signed integer vector widths")
{
    Type type;
    for (int width = 1; width <= 4; ++width) {
        REQUIRE(Type::parseBuiltin("int" + std::to_string(width), type));
        REQUIRE(type.isVector());
        CHECK(type.scalar == kTypeInt);
        CHECK(type.componentCount() == width);
    }
    CHECK_FALSE(Type::parseBuiltin("int0", type));
    CHECK_FALSE(Type::parseBuiltin("int5", type));
}

TEST_CASE("fx9next serializes numeric annotations, initializers and D3D9 states")
{
    const std::string source =
        "int Counter = -3;\n"
        "float4 Clear = float4(1, 0, -0.25, 1);\n"
        "texture2D Target : RENDERCOLORTARGET < int2 Dimensions = { 256, 128 }; >;\n"
        "technique T { pass P { CullMode = None; StencilFail = Zero; ColorWriteEnable[1] = 1; } }\n";
    Compiler compiler;
    Compiler::EffectProduct product;
    REQUIRE(compiler.compile(source, "defaults.fx", product));
    const EffectPtr effect = unpack(product);
    REQUIRE(effect != nullptr);
    REQUIRE(effect->n_parameters == 3);
    int32_t counter = 0;
    float color[4] = {};
    REQUIRE(effect->parameters[0]->value.len == sizeof(counter));
    REQUIRE(effect->parameters[1]->value.len == sizeof(color));
    std::memcpy(&counter, effect->parameters[0]->value.data, sizeof(counter));
    std::memcpy(color, effect->parameters[1]->value.data, sizeof(color));
    CHECK(counter == -3);
    CHECK(color[2] == -0.25f);
    REQUIRE(effect->parameters[2]->n_annotations == 1);
    const Fx9__Effect__Annotation &size = *effect->parameters[2]->annotations[0];
    REQUIRE(size.value_case == FX9__EFFECT__ANNOTATION__VALUE_IVAL4);
    CHECK(size.ival4->x == 256);
    CHECK(size.ival4->y == 128);
    const Fx9__Effect__Pass &pass = *effect->techniques[0]->passes[0];
    REQUIRE(pass.n_render_states == 3);
    CHECK(pass.render_states[0]->value == 1);
    CHECK(pass.render_states[1]->value == 2);
    CHECK(pass.render_states[2]->key == 190);
    uint32_t key = 0, value = 0;
    REQUIRE(lookupSamplerState("MipMapLodBias", "-0.5", key, value));
    CHECK(key == 8);
    CHECK(value == 0xbf000000u);
}

#if defined(FX9NEXT_HAS_VKD3D)
TEST_CASE("fx9next reads a stage-local CTAB and rejects malformed bytecode without partial bindings")
{
    EffectModuleIR effect, layout;
    EffectBindingIR x = {};
    x.name = "x";
    x.registerSet = kEffectRegisterFloat4;
    effect.bindings.push_back(x);
    std::string error;
    std::vector<uint32_t> words = { 0xffff0300u, (14u << 16) | 0xfffeu, 0x42415443u,
        28, 0, 0xffff0300u, 1, 28, 0, 0, 48, (4u << 16) | 2u, 1, 0, 0, 0x78u, 0xffffu };
    REQUIRE(reflectLegacyConstants(words, effect, layout, error));
    REQUIRE(layout.bindings.size() == 1);
    CHECK(layout.bindings[0].registerIndex == 4);
    CHECK(layout.bindings[0].registerCount == 1);
    words.pop_back();
    CHECK_FALSE(reflectLegacyConstants(words, effect, layout, error));
    CHECK(layout.bindings.empty());
    words.push_back(0xffffu);
    words[10] = 4096;
    CHECK_FALSE(reflectLegacyConstants(words, effect, layout, error));
    words[10] = 48;
    words[11] = 1; // i0 has no matching runtime register bank.
    CHECK_FALSE(reflectLegacyConstants(words, effect, layout, error));
    words[1] = (255u << 16) | 0xfffeu;
    CHECK_FALSE(reflectLegacyConstants(words, effect, layout, error));
}

TEST_CASE("fx9next DX9 pass specializes uniforms and preserves sparse registers for both hosts")
{
    Compiler compiler;
    const LanguageType language = GENERATE(kLanguageTypeHLSL, kLanguageTypeMSL);
    compiler.setTargetLanguage(language);
    compiler.setLegacyBytecodeEnabled(true);
    Compiler::EffectProduct product;
    const bool compiled = compiler.compile(std::string(kEffect), "legacy.fx", product);
    INFO(product.sink.info);
    INFO(product.sink.builder);
    const std::string translation = product.sink.translator.empty() ? std::string() : *product.sink.translator.begin();
    INFO(translation);
    REQUIRE(compiled);
    REQUIRE(product.numCompiledPasses == 1);
    const EffectPtr effect = unpack(product);
    REQUIRE(effect != nullptr);
    REQUIRE(effect->n_techniques == 1);
    REQUIRE(effect->techniques[0]->n_passes == 1);
    const Fx9__Effect__Pass &pass = *effect->techniques[0]->passes[0];
    REQUIRE(pass.vertex_shader->n_inputs == 1);
    CHECK(pass.vertex_shader->n_samplers == 0);
    CHECK(pass.vertex_shader->n_symbols == 0);
    REQUIRE(pass.pixel_shader->n_symbols == 1);
    CHECK(pass.pixel_shader->symbols[0]->register_index == 4);
    REQUIRE(pass.pixel_shader->n_samplers == 1);
    const Fx9__Effect__Sampler &sampler = *pass.pixel_shader->samplers[0];
    CHECK(sampler.index == 3);
    CHECK(std::string(sampler.texture_name) == "Work");
    CHECK(sampler.n_sampler_states == 3);
    if (language == kLanguageTypeHLSL) {
        REQUIRE(pass.pixel_shader->body_case == FX9__EFFECT__SHADER__BODY_HLSL);
        const std::string shader(pass.pixel_shader->hlsl);
        CHECK(shader.find("register(t3)") != std::string::npos);
        CHECK(shader.find("discard;") != std::string::npos);
        CHECK(shader.find("0.0031308f") != std::string::npos);
    }
    else {
        REQUIRE(pass.pixel_shader->body_case == FX9__EFFECT__SHADER__BODY_MSL);
        const std::string shader(pass.pixel_shader->msl);
        CHECK(shader.find("texture(3)") != std::string::npos);
        CHECK(shader.find("sampler(3)") != std::string::npos);
        CHECK(shader.find("discard_fragment();") != std::string::npos);
        CHECK(shader.find("0.0031308f") != std::string::npos);
    }
}
#else
TEST_CASE("fx9next reports unavailable bytecode support instead of using the native emitter")
{
    Compiler compiler;
    compiler.setTargetLanguage(kLanguageTypeHLSL);
    compiler.setLegacyBytecodeEnabled(true);
    Compiler::EffectProduct product;
    CHECK_FALSE(compiler.compile(std::string(kEffect), "legacy.fx", product));
    CHECK(product.message.empty());
    CHECK(product.sink.info.find("vkd3d-shader") != std::string::npos);
}
#endif
