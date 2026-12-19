/*
   This file is licensed under MIT license. for more details, see LICENSE.txt.
 */

#define CATCH_CONFIG_FAST_COMPILE
#include <catch2/catch.hpp>

#include "effect.pb-c.h"
#include "effect_dx9ms.pb-c.h"
#include "fx9_test_common.h"

using namespace fx9;

TEST_CASE("fx9 translates a legacy MojoShader pass to Metal", "[fx9][dx9ms][metal]")
{
    // These are glsl120 aliases from the old plugin, with non-contiguous
    // registers and two outputs to expose accidental re-packing by either compiler.
    char vs[] = "#version 120\r\n"
                "uniform vec4 vs_uniforms_vec4[1];\r\n"
                "#define vs_c5 vs_uniforms_vec4[0]\r\n"
                "attribute vec4 vs_v0;\r\n"
                "attribute vec4 vs_v1;\r\n"
                "#define vs_o0 gl_Position\r\n"
                "#define vs_o1 gl_TexCoord[0]\r\n"
                "void main() { vs_o0 = vs_c5 + vs_v0; vs_o1 = vs_v1; }\r\n";
    char ps[] = "#version 120\n"
                "uniform vec4 ps_uniforms_vec4[2];\n"
                "vec4 ps_r0;\n"
                "#define ARRAYBASE_6 0\n"
                "uniform sampler2D ps_s3;\n"
                "#define ps_v0 gl_TexCoord[0]\n"
                "#define ps_oC0 gl_FragData[0]\n"
                "#define ps_oC1 gl_FragData[1]\n"
                "void main() {\n"
                "  ps_r0 = texture2D(ps_s3, ps_v0.xy);\n"
                "  ps_oC0 = ps_r0 * ps_uniforms_vec4[ARRAYBASE_6+1];\n"
                "  ps_oC1 = vec4(ps_v0.xy, 1.0, 0.0);\n"
                "}\n";
    Fx9__Effect__Dx9ms__Pass pass = FX9__EFFECT__DX9MS__PASS__INIT;
    Fx9__Effect__Dx9ms__Shader vertex = FX9__EFFECT__DX9MS__SHADER__INIT, pixel = FX9__EFFECT__DX9MS__SHADER__INIT;
    pass.vertex_shader = &vertex;
    pass.pixel_shader = &pixel;
    vertex.type = FX9__EFFECT__DX9MS__SHADER_TYPE__ST_VERTEX;
    vertex.code = vs;
    pixel.type = FX9__EFFECT__DX9MS__SHADER_TYPE__ST_PIXEL;
    pixel.code = ps;
    char v0[] = "vs_v0", v1[] = "vs_v1", s3[] = "ps_s3", c6[] = "ps_c6";
    Fx9__Effect__Dx9ms__Attribute pos = FX9__EFFECT__DX9MS__ATTRIBUTE__INIT, uv = FX9__EFFECT__DX9MS__ATTRIBUTE__INIT;
    pos.name = v0;
    uv.name = v1;
    uv.usage = FX9__EFFECT__DX9MS__ATTRIBUTE_USAGE__AU_TEXCOORD;
    Fx9__Effect__Dx9ms__Attribute *attributes[] = { &pos, &uv };
    vertex.n_attributes = 2;
    vertex.attributes = attributes;
    Fx9__Effect__Dx9ms__Sampler sampler = FX9__EFFECT__DX9MS__SAMPLER__INIT;
    sampler.name = s3;
    sampler.index = 3;
    Fx9__Effect__Dx9ms__Sampler *samplers[] = { &sampler };
    pixel.n_samplers = 1;
    pixel.samplers = samplers;
    Fx9__Effect__Dx9ms__Uniform uniform = FX9__EFFECT__DX9MS__UNIFORM__INIT;
    uniform.name = c6;
    uniform.index = 6;
    uniform.num_elements = 2;
    Fx9__Effect__Dx9ms__Uniform *uniforms[] = { &uniform };
    pixel.n_uniforms = 1;
    pixel.uniforms = uniforms;
    Fx9__Effect__Dx9ms__RenderState enable = FX9__EFFECT__DX9MS__RENDER_STATE__INIT;
    Fx9__Effect__Dx9ms__RenderState func = FX9__EFFECT__DX9MS__RENDER_STATE__INIT;
    enable.key = 15;
    enable.value = 1;
    func.key = 25;
    func.value = 5;
    Fx9__Effect__Dx9ms__RenderState *states[] = { &enable, &func };
    pass.n_render_states = 2;
    pass.render_states = states;
    std::vector<uint8_t> output;
    std::string error;
    auto translate = [&]() {
        std::vector<uint8_t> data(fx9__effect__dx9ms__pass__get_packed_size(&pass));
        fx9__effect__dx9ms__pass__pack(&pass, data.data());
        Compiler::initialize();
        const bool ok = pipeline::EffectPipeline::translateDX9MSPassToMetal(data.data(), data.size(), output, error);
        Compiler::terminate();
        return ok;
    };
    SECTION("stage interfaces and resource slots survive SPIR-V and MSL")
    {
        const bool ok = translate();
        INFO(error);
        REQUIRE(ok);
        auto release = [](Fx9__Effect__Pass *p) { fx9__effect__pass__free_unpacked(p, nullptr); };
        std::unique_ptr<Fx9__Effect__Pass, decltype(release)> result(
            fx9__effect__pass__unpack(nullptr, output.size(), output.data()), release);
        REQUIRE(result);
        REQUIRE(result->vertex_shader);
        REQUIRE(result->pixel_shader);
        REQUIRE(result->vertex_shader->body_case == FX9__EFFECT__SHADER__BODY_MSL);
        REQUIRE(result->pixel_shader->body_case == FX9__EFFECT__SHADER__BODY_MSL);
        const std::string vert(result->vertex_shader->msl), frag(result->pixel_shader->msl);
        for (const char *part : { "fx9_metal_main", "[[buffer(0)]]", "[[user(locn0)]]" }) {
            CAPTURE(part);
            CHECK(vert.find(part) != std::string::npos);
            CHECK(frag.find(part) != std::string::npos);
        }
        for (const char *part : { "[[attribute(0)]]", "[[attribute(2)]]", "vs_uniforms_vec4[5]" }) {
            CAPTURE(part);
            CHECK(vert.find(part) != std::string::npos);
        }
        for (const char *part : { "[[texture(3)]]", "[[sampler(3)]]", "[[color(0)]]", "[[color(1)]]",
                 "ps_uniforms_vec4[7]", "discard_fragment()" }) {
            CAPTURE(part);
            CHECK(frag.find(part) != std::string::npos);
        }
    }
    SECTION("unsupported inputs fail without leaving a stale binary")
    {
        output.push_back(1);
        sampler.index = 16;
        CHECK_FALSE(translate());
        CHECK(error.find(s3) != std::string::npos);
        CHECK(output.empty());
        sampler.index = 3;
        uv.index = 6;
        CHECK_FALSE(translate());
        CHECK(error.find(v1) != std::string::npos);
        uv.index = 0;
        char invalid[] = "void main() { gl_FragColor = ; }";
        pixel.code = invalid;
        CHECK_FALSE(translate());
        CHECK(error.find("pixel shader") != std::string::npos);
        CHECK(output.empty());
        CHECK_FALSE(pipeline::EffectPipeline::translateDX9MSPassToMetal(nullptr, 0, output, error));
        CHECK_FALSE(error.empty());
    }
}
