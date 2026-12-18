/*
   This file is licensed under MIT license. See LICENSE.txt for details.
 */

#include "fx9next/LegacyShader.h"

#if defined(FX9NEXT_USE_FXC)
#include <windows.h>
#include <d3dcompiler.h>
#endif
#include <vkd3d_shader.h>

#include <cstring>
#include <memory>
#include <utility>

namespace fx9next {
namespace {

/* SM2/3 D3DSIO_COMMENT payloads are DWORD aligned. CTAB offsets are
 * relative to the header following the FourCC, not to the bytecode. */
bool
readTable(const uint32_t *words, size_t length, const EffectModuleIR &effect, EffectModuleIR &layout, std::string &error)
{
    if (length < 7 || words[0] != 28 || words[4] % 4 != 0 || words[4] / 4 > length ||
        words[3] > (length - words[4] / 4) / 5) {
        error = "invalid DX9 constant table header";
        return false;
    }
    const char *bytes = reinterpret_cast<const char *>(words);
    for (uint32_t i = 0; i < words[3]; ++i) {
        const uint32_t *item = words + words[4] / 4 + i * 5;
        if (item[0] >= length * 4 || !std::memchr(bytes + item[0], 0, length * 4 - item[0])) {
            error = "invalid DX9 constant name";
            return false;
        }
        const std::string name(bytes + item[0]);
        const unsigned int set = item[1] & 0xffffu, index = item[1] >> 16, count = item[2] & 0xffffu;
        const bool sampler = set == 3;
        if ((!sampler && set != 2) || !count || (sampler ? count != 1 || index >= 16 : index + count > 256)) {
            error = "unsupported DX9 register range for " + name + " (set=" + std::to_string(set) +
                ", index=" + std::to_string(index) + ", count=" + std::to_string(count) + ")";
            return false;
        }
        const EffectRegisterSetIR kind = sampler ? kEffectRegisterSampler : kEffectRegisterFloat4;
        const EffectBindingIR *found = nullptr;
        for (const EffectBindingIR &binding : effect.bindings) {
            if (binding.name == name && binding.registerSet == kind) {
                found = &binding;
                break;
            }
        }
        if (!found) {
            error = "DX9 constant has no matching effect parameter: " + name;
            return false;
        }
        EffectBindingIR binding(*found);
        binding.registerIndex = static_cast<int>(index);
        binding.registerCount = static_cast<int>(count);
        for (const EffectBindingIR &other : layout.bindings) {
            if (other.registerSet == kind && binding.registerIndex < other.registerIndex + other.registerCount &&
                other.registerIndex < binding.registerIndex + binding.registerCount) {
                error = "overlapping DX9 constants: " + other.name + " and " + name;
                return false;
            }
        }
        layout.bindings.push_back(binding);
    }
    return true;
}

struct ShaderCode {
    vkd3d_shader_code code = {};
    ~ShaderCode()
    {
        if (code.code) {
            vkd3d_shader_free_shader_code(&code);
        }
    }
};

struct Stage {
    std::vector<uint32_t> bytecode;
    vkd3d_shader_scan_signature_info signature = {};
    bool scanned = false;
    ~Stage()
    {
        if (scanned) {
            vkd3d_shader_free_scan_signature_info(&signature);
        }
    }
};

const vkd3d_shader_compile_option kOptions[] = {
    { VKD3D_SHADER_COMPILE_OPTION_API_VERSION, VKD3D_SHADER_API_VERSION_1_9 },
    { VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_ORDER, VKD3D_SHADER_COMPILE_OPTION_PACK_MATRIX_ROW_MAJOR }
};

vkd3d_shader_compile_info
makeInfo(const void *data, size_t size, vkd3d_shader_source_type source, vkd3d_shader_target_type target, const void *next)
{
    vkd3d_shader_compile_info info = {};
    info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    info.next = next;
    info.source.code = data;
    info.source.size = size;
    info.source_type = source;
    info.target_type = target;
    info.options = kOptions;
    info.option_count = sizeof(kOptions) / sizeof(kOptions[0]);
    info.log_level = VKD3D_SHADER_LOG_ERROR;
    return info;
}

bool
checkResult(int result, char *messages, std::string &error)
{
    if (result < 0) {
        error = messages && *messages ? messages : "vkd3d-shader failed (" + std::to_string(result) + ")";
    }
    if (messages) {
        vkd3d_shader_free_messages(messages);
    }
    return result >= 0;
}

bool
compile(const vkd3d_shader_compile_info &info, std::vector<uint32_t> &words, std::string &error)
{
    ShaderCode result;
    char *messages = nullptr;
    const int status = vkd3d_shader_compile(&info, &result.code, &messages);
    if (!checkResult(status, messages, error)) {
        return false;
    }
    if (!result.code.code || !result.code.size || result.code.size % sizeof(uint32_t)) {
        error = "vkd3d-shader returned an empty or unaligned binary";
        return false;
    }
    words.resize(result.code.size / sizeof(uint32_t));
    std::memcpy(words.data(), result.code.code, result.code.size);
    return true;
}

bool
compileSource(const std::string &source, const std::string &entry, const std::string &profile,
    std::vector<uint32_t> &words, std::string &error)
{
#if defined(FX9NEXT_USE_FXC)
    ID3DBlob *output = nullptr, *diagnostics = nullptr;
    const HRESULT result = D3DCompile(source.data(), source.size(), "mme.fx", nullptr, nullptr, entry.c_str(),
        profile.c_str(), D3DCOMPILE_PACK_MATRIX_ROW_MAJOR, 0, &output, &diagnostics);
    auto release = [](ID3DBlob *blob) { blob->Release(); };
    std::unique_ptr<ID3DBlob, decltype(release)> code(output, release), messages(diagnostics, release);
    if (FAILED(result) || !code || !code->GetBufferSize() || code->GetBufferSize() % sizeof(uint32_t)) {
        error = messages ? static_cast<const char *>(messages->GetBufferPointer()) : "D3DCompile failed";
        return false;
    }
    words.resize(code->GetBufferSize() / sizeof(uint32_t));
    std::memcpy(words.data(), code->GetBufferPointer(), code->GetBufferSize());
    return true;
#else
    vkd3d_shader_hlsl_source_info hlsl = {};
    hlsl.type = VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO;
    hlsl.entry_point = entry.c_str();
    hlsl.profile = profile.c_str();
    return compile(makeInfo(source.data(), source.size(), VKD3D_SHADER_SOURCE_HLSL,
                       VKD3D_SHADER_TARGET_D3D_BYTECODE, &hlsl), words, error);
#endif
}

// A D3D9 effect's compile expression supplies only its uniform parameters.
// The DX9 compiler sees a normal shader entry whose other arguments keep the
// original input/output semantics. Distinct passes can specialize one function.
bool
makeEntryWrapper(const TranslationUnit &unit, const PassState &state, bool vertex, std::string &entry,
    std::string &source, std::string &error)
{
    const Function *function = nullptr;
    for (const Function &fn : unit.functions) {
        if (fn.name == state.compileEntry && fn.isDefinition) {
            size_t count = 0;
            for (const Parameter &param : fn.params) {
                count += param.isUniform ? 1 : 0;
            }
            if (count == state.compileArguments.size()) {
                if (function) {
                    error = "ambiguous uniform arguments for " + state.compileEntry;
                    return false;
                }
                function = &fn;
            }
        }
    }
    if (!function) {
        error = "no matching uniform parameters for " + state.compileEntry;
        return false;
    }
    entry = vertex ? "nanoem_mme_vs_main" : "nanoem_mme_ps_main";
    while (unit.shaderSource.find(entry) != std::string::npos) {
        entry += "_";
    }
    std::string parameters, arguments;
    size_t uniform = 0;
    for (const Parameter &param : function->params) {
        if (!arguments.empty()) {
            arguments += ", ";
        }
        if (param.isUniform) {
            if (param.isOut) {
                error = "uniform output parameter in " + state.compileEntry;
                return false;
            }
            arguments += "(" + state.compileArguments[uniform++] + ")";
        }
        else {
            if (param.name.empty()) {
                error = "unnamed shader input in " + state.compileEntry;
                return false;
            }
            if (!parameters.empty()) {
                parameters += ", ";
            }
            parameters += param.declaration;
            arguments += param.name;
        }
    }
    source = unit.shaderSource + "\n" + function->returnType.toString() + " " + entry + "(" + parameters + ")";
    if (!function->returnSemantic.empty()) {
        source += " : " + function->returnSemantic;
    }
    source += function->returnType.isVoid() ? "\n{\n    " : "\n{\n    return ";
    source += state.compileEntry + "(" + arguments + ");\n}\n";
    return true;
}

bool
compileStage(const TranslationUnit &unit, const EffectModuleIR &effect, const Pass &pass, bool vertex,
    Stage &stage, LegacyStage &out, std::string &error)
{
    const std::string &entry = vertex ? pass.vsEntry : pass.psEntry;
    std::string profile;
    const PassState *selected = nullptr;
    for (const PassState &state : pass.states) {
        if (state.compileEntry == entry && state.compileProfile.compare(0, 3, vertex ? "vs_" : "ps_") == 0) {
            profile = state.compileProfile;
            selected = &state;
        }
    }
    if (profile.size() < 6 || (profile[3] != '2' && profile[3] != '3')) {
        error = "expected a Shader Model 2/3 profile for " + entry;
        return false;
    }
    std::string specialized, shaderEntry(entry);
    if (selected && !selected->compileArguments.empty() &&
        !makeEntryWrapper(unit, *selected, vertex, shaderEntry, specialized, error)) {
        return false;
    }
    const std::string &source = specialized.empty() ? unit.shaderSource : specialized;
    if (!compileSource(source, shaderEntry, profile, stage.bytecode, error) ||
        !reflectLegacyConstants(stage.bytecode, effect, out.layout, error)) {
        error = profile + " " + entry + ": " + error;
        return false;
    }
    stage.signature.type = VKD3D_SHADER_STRUCTURE_TYPE_SCAN_SIGNATURE_INFO;
    const vkd3d_shader_compile_info info = makeInfo(stage.bytecode.data(), stage.bytecode.size() * sizeof(uint32_t),
        VKD3D_SHADER_SOURCE_D3D_BYTECODE, VKD3D_SHADER_TARGET_NONE, &stage.signature);
    char *messages = nullptr;
    const int result = vkd3d_shader_scan(&info, &messages);
    if (!checkResult(result, messages, error)) {
        error = "signature scan for " + entry + ": " + error;
        return false;
    }
    stage.scanned = true;
    if (vertex) {
        for (unsigned int i = 0; i < stage.signature.input.element_count; ++i) {
            const vkd3d_shader_signature_element &in = stage.signature.input.elements[i];
            const std::string name(in.semantic_name);
            LegacyStage::Attribute attr = {};
            attr.location = in.register_index;
            if (name == "POSITION" && !in.semantic_index) {
                attr.slot = 0;
                attr.semantic = "SV_POSITION";
            }
            else if (name == "NORMAL" && !in.semantic_index) {
                attr.slot = 1;
                attr.semantic = "NORMAL";
            }
            else if (name == "TEXCOORD" && in.semantic_index < 5) {
                attr.slot = 2 + in.semantic_index;
                attr.semantic = "TEXCOORD" + std::to_string(in.semantic_index);
            }
            else if (name == "COLOR" && !in.semantic_index) {
                attr.slot = 7;
                attr.semantic = "COLOR0";
            }
            else {
                error = "unsupported vertex input " + name + std::to_string(in.semantic_index);
                return false;
            }
            out.attributes.push_back(attr);
        }
    }
    return true;
}

bool
emit(const Stage &stage, const vkd3d_shader_varying_map_info *varyings, LegacyStage &out, std::string &error)
{
    vkd3d_shader_resource_binding constants = {};
    constants.type = VKD3D_SHADER_DESCRIPTOR_TYPE_CBV;
    constants.register_index = VKD3D_SHADER_D3DBC_FLOAT_CONSTANT_REGISTER;
    constants.shader_visibility = VKD3D_SHADER_VISIBILITY_ALL;
    constants.flags = VKD3D_SHADER_BINDING_FLAG_BUFFER;
    constants.binding.count = 1;
    std::vector<vkd3d_shader_combined_resource_sampler> images;
    for (const EffectBindingIR &binding : out.layout.bindings) {
        if (binding.registerSet == kEffectRegisterSampler) {
            vkd3d_shader_combined_resource_sampler image = {};
            image.resource_index = image.sampler_index = static_cast<unsigned int>(binding.registerIndex);
            image.shader_visibility = VKD3D_SHADER_VISIBILITY_ALL;
            image.flags = VKD3D_SHADER_BINDING_FLAG_IMAGE;
            image.binding.set = 1; /* keep b0 separate from s0 in SPIR-V */
            image.binding.binding = image.sampler_index;
            image.binding.count = 1;
            images.push_back(image);
        }
    }
    vkd3d_shader_interface_info layout = {};
    layout.type = VKD3D_SHADER_STRUCTURE_TYPE_INTERFACE_INFO;
    layout.next = varyings;
    layout.bindings = &constants;
    layout.binding_count = 1;
    layout.combined_samplers = images.data();
    layout.combined_sampler_count = static_cast<unsigned int>(images.size());
    const vkd3d_shader_compile_info info = makeInfo(stage.bytecode.data(), stage.bytecode.size() * sizeof(uint32_t),
        VKD3D_SHADER_SOURCE_D3D_BYTECODE, VKD3D_SHADER_TARGET_SPIRV_BINARY, &layout);
    if (!compile(info, out.spirv, error)) {
        return false;
    }
    if (out.spirv.size() < 5 || out.spirv[0] != 0x07230203u) {
        error = "invalid SPIR-V header from vkd3d-shader";
        return false;
    }
    return true;
}

} /* namespace anonymous */

bool
reflectLegacyConstants(const std::vector<uint32_t> &bytecode, const EffectModuleIR &effect,
    EffectModuleIR &layout, std::string &error)
{
    layout.bindings.clear();
    EffectModuleIR reflected;
    if (bytecode.size() < 2 || (bytecode[0] >> 16) < 0xfffeu ||
        ((bytecode[0] >> 8) & 0xff) < 2 || ((bytecode[0] >> 8) & 0xff) > 3) {
        error = "expected legacy SM2/3 bytecode";
        return false;
    }
    for (size_t i = 1; i < bytecode.size();) {
        const uint32_t token = bytecode[i++];
        const unsigned int opcode = token & 0xffffu;
        if (opcode == 0xffffu) {
            layout.bindings.swap(reflected.bindings);
            return true; /* a constant-free shader may omit CTAB */
        }
        const size_t count = opcode == 0xfffeu ? (token >> 16) & 0x7fffu : (token >> 24) & 0xfu;
        if (count > bytecode.size() - i) {
            break;
        }
        if (opcode == 0xfffeu && count && bytecode[i] == 0x42415443u &&
            !readTable(bytecode.data() + i + 1, count - 1, effect, reflected, error)) {
            return false;
        }
        i += count;
    }
    error = "truncated legacy bytecode";
    return false;
}

bool
compileLegacyPass(const TranslationUnit &unit, const EffectModuleIR &effect, const Pass &pass,
    LegacyStage &vertex, LegacyStage &fragment, std::string &error)
{
    Stage vs, ps;
    if (!compileStage(unit, effect, pass, true, vs, vertex, error) ||
        !compileStage(unit, effect, pass, false, ps, fragment, error)) {
        return false;
    }
    std::vector<vkd3d_shader_varying_map> map(ps.signature.input.element_count + 1);
    vkd3d_shader_varying_map_info link = {};
    link.type = VKD3D_SHADER_STRUCTURE_TYPE_VARYING_MAP_INFO;
    link.varying_map = map.data();
    vkd3d_shader_build_varying_map(&vs.signature.output, &ps.signature.input, &link.varying_count, map.data());
    for (unsigned int i = 0; i < link.varying_count; ++i) {
        if (map[i].output_signature_index >= vs.signature.output.element_count) {
            error = "no vertex output for pixel input register " + std::to_string(map[i].input_register_index);
            return false;
        }
    }
    if (!emit(vs, &link, vertex, error)) {
        error = pass.vsEntry + " to SPIR-V: " + error;
        return false;
    }
    if (!emit(ps, nullptr, fragment, error)) {
        error = pass.psEntry + " to SPIR-V: " + error;
        return false;
    }
    return true;
}

} /* namespace fx9next */
