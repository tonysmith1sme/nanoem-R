/*
   This file is licensed under MIT license. for more details, see LICENSE.txt.
 */

#include "fx9/EffectPipeline.h"
#include "fx9/GraphicsAPITranslator.h"

#include "effect.pb-c.h"
#include "effect_dx9ms.pb-c.h"
#include "glslang/Public/ShaderLang.h"
#include "glslang/SPIRV/GlslangToSpv.h"

#include <algorithm>
#include <map>
#include <regex>
#include <sstream>

namespace fx9 {
namespace pipeline {
namespace {

using LegacyPass = Fx9__Effect__Dx9ms__Pass;
using LegacyShader = Fx9__Effect__Dx9ms__Shader;

int
attributeLocation(const LegacyShader &shader, const std::string &name)
{
    for (size_t i = 0; i < shader.n_attributes; ++i) {
        const auto &attr = *shader.attributes[i];
        if (name == attr.name) {
            // The vertex descriptor is shared with the regular FX9 path.
            switch (attr.usage) {
            case FX9__EFFECT__DX9MS__ATTRIBUTE_USAGE__AU_POSITION:
                return attr.index == 0 ? 0 : -1;
            case FX9__EFFECT__DX9MS__ATTRIBUTE_USAGE__AU_NORMAL:
                return attr.index == 0 ? 1 : -1;
            case FX9__EFFECT__DX9MS__ATTRIBUTE_USAGE__AU_TEXCOORD:
                return attr.index < 5 ? 2 + int(attr.index) : -1;
            case FX9__EFFECT__DX9MS__ATTRIBUTE_USAGE__AU_COLOR:
                return attr.index == 0 ? 7 : -1;
            default:
                return -1;
            }
        }
    }
    return -1;
}

void
appendPixelOutputStates(const LegacyPass &pass, std::ostream &out)
{
    uint32_t function = 8, reference = 0;
    bool alphaTest = false, srgb = false;
    for (size_t i = 0; i < pass.n_render_states; ++i) {
        const auto &state = *pass.render_states[i];
        switch (state.key) {
        case 15:
            alphaTest = state.value != 0;
            break; // D3DRS_ALPHATESTENABLE
        case 24:
            reference = state.value & 255;
            break;
        case 25:
            function = state.value;
            break;
        case 194:
            srgb = state.value != 0;
            break;
        }
    }
    // D3D9 alpha testing uses COLOR0 only, including when the shader writes MRTs.
    static const char *const comparisons[] = { "", "", "<", "==", "<=", ">", "!=", ">=" };
    if (alphaTest && function == 1) {
        out << "discard;\n";
    }
    else if (alphaTest && function >= 2 && function < 8) {
        out << "if (!(dx9_target0.a " << comparisons[function] << " (" << reference << ".0 / 255.0))) discard;\n";
    }
    if (srgb) {
        out << "vec3 c = clamp(dx9_target0.rgb, 0.0, 1.0);\n"
               "dx9_target0.rgb = mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, "
               "greaterThan(c, vec3(0.0031308)));\n";
    }
}

// The old effect_ms plugin serialized MojoShader's glsl120 output, not DX9
// bytecode. Adapt its declarations and aliases, leaving the shader math intact.
bool
normalizeStage(
    const LegacyPass &pass, bool vertex, std::map<std::string, int> &varyings, std::string &source, std::string &error)
{
    const LegacyShader &shader = vertex ? *pass.vertex_shader : *pass.pixel_shader;
    const auto expected =
        vertex ? FX9__EFFECT__DX9MS__SHADER_TYPE__ST_VERTEX : FX9__EFFECT__DX9MS__SHADER_TYPE__ST_PIXEL;
    if (shader.type != expected || !shader.code || !*shader.code) {
        error = "Missing or mismatched DX9MS shader stage";
        return false;
    }
    const uint32_t limit = vertex ? 256 : 224;
    uint32_t count = 0;
    for (size_t i = 0; i < shader.n_uniforms; ++i) {
        const auto &uniform = *shader.uniforms[i];
        const uint32_t size = std::max(1u, uniform.num_elements);
        if (uniform.type != FX9__EFFECT__DX9MS__UNIFORM_TYPE__UT_FLOAT || uniform.index >= limit ||
            size > limit - uniform.index) {
            error = "Unsupported DX9MS uniform register: " + std::string(uniform.name);
            return false;
        }
        count = std::max(count, uniform.index + size);
    }
    static const std::regex constants(R"(uniform\s+vec4\s+(\w+)\s*\[(\d{1,4})\]\s*;)");
    static const std::regex alias(R"(#define\s+((?:vs|ps)_c(\d{1,4}))\s+(\w+)\[\d+\])");
    static const std::regex arrayBase(R"(#define\s+(ARRAYBASE_(\d{1,4}))\s+\d+)");
    static const std::regex sampler(R"(uniform\s+(sampler2D|samplerCube|sampler3D)\s+(\w+)\s*;)");
    static const std::regex attribute(R"((attribute|varying)\s+vec4\s+(\w+)\s*;)");
    static const std::regex builtin(
        R"(\b(gl_TexCoord|_?gl_FragData)\s*\[\s*(\d{1,3})\s*\]|\b(gl_FragColor|gl_(?:Front)?(?:Secondary)?Color|gl_FogFragCoord)\b)");
    std::string line, block;
    std::istringstream input(shader.code);
    std::ostringstream declarations, body;
    std::map<int, std::string> locations;
    bool target0 = false;
    while (std::getline(input, line)) {
        const auto comment = line.find("//");
        if (comment != std::string::npos) {
            line.resize(comment);
        }
        line.erase(0, line.find_first_not_of(" \t\r"));
        if (line.empty() || line.compare(0, 8, "#version") == 0 || line.compare(0, 10, "#extension") == 0) {
            continue;
        }
        line.erase(line.find_last_not_of(" \t\r") + 1);
        std::smatch match;
        if (std::regex_match(line, match, constants)) {
            block = match[1];
            count = std::max(count, uint32_t(std::stoi(match[2])));
            continue;
        }
        if (std::regex_match(line, match, alias) || std::regex_match(line, match, arrayBase)) {
            // MojoShader packs only referenced registers. The host updates
            // float4 slots by their original DX9 register numbers, even for arrays.
            const uint32_t index = std::stoi(match[2]);
            count = std::max(count, index + 1);
            body << "#define " << match[1] << " ";
            if (match[3].matched) {
                body << match[3] << "[" << index << "]\n";
            }
            else {
                body << index << "\n";
            }
            continue;
        }
        if (std::regex_match(line, match, sampler)) {
            const std::string name = match[2];
            uint32_t index = 16;
            for (size_t i = 0; i < shader.n_samplers; ++i) {
                if (name == shader.samplers[i]->name) {
                    index = shader.samplers[i]->index;
                    break;
                }
            }
            if (index >= 16) {
                error = "Missing or out-of-range DX9MS sampler: " + name;
                return false;
            }
            declarations << "layout(set=1, binding=" << index << ") " << line << "\n";
            continue;
        }
        if (std::regex_match(line, match, attribute)) {
            const bool isInput = match[1] == "attribute";
            const std::string name = match[2];
            const int location = isInput ? attributeLocation(shader, name)
                                         : varyings.emplace(name, int(varyings.size()) + 13).first->second;
            if (location < 0 || (isInput && !vertex)) {
                error = "Unsupported DX9MS vertex input: " + name;
                return false;
            }
            declarations << "layout(location=" << location << ") " << (isInput || !vertex ? "in" : "out") << " vec4 "
                         << name << ";\n";
            continue;
        }
        size_t pos = 0;
        for (std::sregex_iterator it(line.begin(), line.end(), builtin), end; it != end; ++it) {
            const std::smatch &token = *it;
            const int index = token[2].matched ? std::stoi(token[2]) : 0;
            const bool texcoord = token[1] == "gl_TexCoord";
            const bool target = (token[1].matched && !texcoord) || token[3] == "gl_FragColor";
            if ((target && (vertex || index >= 4)) || (texcoord && index >= 10)) {
                error = "Unsupported DX9MS output or texcoord: " + token.str();
                return false;
            }
            const bool fog = token[3] == "gl_FogFragCoord";
            const int location = target || texcoord                  ? index
                : fog                                                ? 12
                : token.str().find("Secondary") != std::string::npos ? 11
                                                                     : 10;
            const std::string name = (target ? "dx9_target" : "dx9_varying") + std::to_string(location);
            if (locations.emplace(target ? -1 - location : location, name).second) {
                declarations << "layout(location=" << location << ") " << (vertex || target ? "out" : "in")
                             << (fog ? " float " : " vec4 ") << name << ";\n";
            }
            target0 |= target && index == 0;
            body << line.substr(pos, token.position() - pos) << name;
            pos = token.position() + token.length();
        }
        body << line.substr(pos) << '\n';
    }
    if (!block.empty()) {
        if (!count || count > limit) {
            error = "Invalid DX9MS float4 register range";
            return false;
        }
        declarations << "layout(std140, set=0, binding=0) uniform " << (vertex ? "Vertex" : "Pixel")
                     << "Registers { vec4 " << block << "[" << count << "]; };\n";
    }
    std::ostringstream out;
    out << "#version 450\n";
    for (const char *kind : { "2D", "3D", "Cube" }) {
        for (const char *op : { "", "Proj", "Lod", "ProjLod", "Grad" }) {
            out << "#define texture" << kind << op << " texture" << op << "\n";
        }
        out << "#define texture" << kind << "GradARB textureGrad\n";
    }
    out << declarations.str() << "#define main dx9_body\n" << body.str() << "#undef main\nvoid main() {\ndx9_body();\n";
    if (target0) {
        appendPixelOutputStates(pass, out);
    }
    out << "}\n";
    source = out.str();
    return true;
}

bool
parseStage(glslang::TShader &shader, EShLanguage stage, const std::string &source, const TBuiltInResource &resources,
    EShMessages messages, std::string &error)
{
    const char *code = source.c_str();
    shader.setStrings(&code, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    if (!shader.parse(&resources, 450, false, messages)) {
        error = stage == EShLangVertex ? "DX9MS vertex shader: " : "DX9MS pixel shader: ";
        error += shader.getInfoLog();
        return false;
    }
    return true;
}

void
packShaders(graphics::TranslateResult &result, std::vector<uint8_t> &output)
{
    Fx9__Effect__Shader vs = FX9__EFFECT__SHADER__INIT, ps = FX9__EFFECT__SHADER__INIT;
    vs.type = FX9__EFFECT__SHADER__TYPE__ST_VERTEX;
    ps.type = FX9__EFFECT__SHADER__TYPE__ST_PIXEL;
    vs.body_case = ps.body_case = FX9__EFFECT__SHADER__BODY_MSL;
    vs.msl = &result.vertexSource[0];
    ps.msl = &result.fragmentSource[0];
    Fx9__Effect__Pass pass = FX9__EFFECT__PASS__INIT;
    char name[] = "DX9MS";
    pass.name = name;
    pass.vertex_shader = &vs;
    pass.pixel_shader = &ps;
    output.resize(fx9__effect__pass__get_packed_size(&pass));
    fx9__effect__pass__pack(&pass, output.data());
}

} /* namespace anonymous */

bool
EffectPipeline::translateDX9MSPassToMetal(
    const uint8_t *data, size_t size, std::vector<uint8_t> &output, std::string &error)
{
    error.clear();
    output.clear();
    auto release = [](LegacyPass *pass) { fx9__effect__dx9ms__pass__free_unpacked(pass, nullptr); };
    std::unique_ptr<LegacyPass, decltype(release)> pass(
        data && size ? fx9__effect__dx9ms__pass__unpack(nullptr, size, data) : nullptr, release);
    if (!pass || !pass->vertex_shader || !pass->pixel_shader) {
        error = "Invalid DX9MS pass";
        return false;
    }
    try {
        std::map<std::string, int> varyings;
        std::string vs, ps;
        if (!normalizeStage(*pass, true, varyings, vs, error) || !normalizeStage(*pass, false, varyings, ps, error)) {
            return false;
        }
        TBuiltInResource resources;
        getDefaultResourceLimit(resources);
        const auto messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
        glslang::TShader vertex(EShLangVertex), fragment(EShLangFragment);
        if (!parseStage(vertex, EShLangVertex, vs, resources, messages, error) ||
            !parseStage(fragment, EShLangFragment, ps, resources, messages, error)) {
            return false;
        }
        glslang::TProgram program;
        program.addShader(&vertex);
        program.addShader(&fragment);
        if (!program.link(messages)) {
            error = std::string("DX9MS shader interface: ") + program.getInfoLog();
            return false;
        }
        graphics::SPIRVWords vertexWords, fragmentWords;
        glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex), vertexWords);
        glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), fragmentWords);
        graphics::TranslateRequest request;
        request.vertexSPIRV = &vertexWords;
        request.fragmentSPIRV = &fragmentWords;
        graphics::TranslateResult result;
        graphics::ErrorSink errors;
        if (!graphics::translateMetal(request, graphics::MetalOptions(), graphics::HostServices(), result, errors)) {
            error = errors.empty() ? "DX9MS to Metal translation failed" : *errors.begin();
            return false;
        }
        packShaders(result, output);
        return true;
    } catch (const std::exception &e) {
        error = std::string("DX9MS to Metal: ") + e.what();
        return false;
    }
}

} /* namespace pipeline */
} /* namespace fx9 */
