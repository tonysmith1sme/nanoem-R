/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is licensed under MIT license. for more details, see LICENSE.txt.
 */

#include "fx9next/Translator.h"
#include "fx9next/LegacyShader.h"

#include "spirv_cross/spirv_glsl.hpp"
#include "spirv_cross/spirv_hlsl.hpp"
#include "spirv_cross/spirv_msl.hpp"

#include <exception>

namespace fx9next {
namespace {

// Use the same return hook that SPIRV-Cross uses for stage I/O fixups.
// The generated variable expression can differ across HLSL and MSL, and an
// entry can have more than one return. Only COLOR0 carries the alpha test.
template <typename Base>
class OutputCompiler : public Base {
public:
    explicit OutputCompiler(const std::vector<uint32_t> &words)
        : Base(words)
    {
    }

    bool setupPixelOutput(const TranslateOptions &options, std::string &error)
    {
        if (options.alphaTestCondition.empty() && !options.srgbWrite) {
            return true;
        }
        const auto resources = this->get_shader_resources();
        for (const auto &output : resources.stage_outputs) {
            const uint32_t id = output.id;
            if (!this->has_decoration(id, spv::DecorationLocation) ||
                this->get_decoration(id, spv::DecorationLocation) != 0) {
                continue;
            }
            const auto &type = this->get_type(output.type_id);
            if (type.basetype != spirv_cross::SPIRType::Float || type.vecsize != 4 ||
                type.columns != 1 || !type.array.empty()) {
                break;
            }
            auto &entry = this->template get<spirv_cross::SPIRFunction>(this->ir.default_entry_point);
            const bool metal = options.language == kLanguageTypeMSL, srgb = options.srgbWrite;
            const bool glsl = options.language == kLanguageTypeGLSL || options.language == kLanguageTypeESSL;
            const std::string condition = options.alphaTestCondition;
            entry.fixup_hooks_out.push_back([this, id, condition, srgb, metal, glsl]() {
                const std::string target = this->to_expression(id);
                this->begin_scope();
                this->statement(glsl ? "vec4" : "float4", " nanoem_output_color = ", target, ";");
                if (!condition.empty()) {
                    this->statement("if (!(", condition, ")) { ", metal ? "discard_fragment();" : "discard;", " }");
                }
                if (srgb) {
                    this->statement(glsl
                            ? "vec3 nanoem_output_linear = clamp(nanoem_output_color.rgb, 0.0, 1.0);"
                            : "float3 nanoem_output_linear = saturate(nanoem_output_color.rgb);");
                    for (char component : std::string("xyz")) {
                        const std::string c(1, component);
                        this->statement("nanoem_output_color.", c, " = nanoem_output_linear.", c,
                            " <= 0.0031308f ? nanoem_output_linear.", c, " * 12.92f : 1.055f * pow(nanoem_output_linear.",
                            c, ", 1.0f / 2.4f) - 0.055f;");
                    }
                    this->statement(target, " = nanoem_output_color;");
                }
                this->end_scope();
            });
            return true;
        }
        error = "alpha test or sRGB write requires a float4 COLOR0";
        return false;
    }
};

/* Check the interface against the CTAB before handing source to the host.
 * Both graphics backends use b0 plus independent slots for each stage. */
bool
bindLegacyResources(spirv_cross::Compiler &compiler, const LegacyStage &stage, bool fragment, std::string &error)
{
    const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
    if (resources.uniform_buffers.size() > 1 || !resources.separate_images.empty() ||
        !resources.separate_samplers.empty() || !resources.push_constant_buffers.empty() ||
        !resources.storage_buffers.empty() || !resources.storage_images.empty()) {
        error = "DX9 shader requires resources outside the MME register layout";
        return false;
    }
    if (!resources.uniform_buffers.empty()) {
        const auto &buffer = resources.uniform_buffers.front();
        bool found = false;
        for (const EffectBindingIR &binding : stage.layout.bindings) {
            found |= binding.registerSet == kEffectRegisterFloat4;
        }
        if (!found || compiler.get_decoration(buffer.id, spv::DecorationBinding) != 0) {
            error = "missing or inconsistent float register table for b0";
            return false;
        }
        compiler.set_name(buffer.base_type_id, fragment ? "ps_uniforms_vec4" : "vs_uniforms_vec4");
    }
    for (const auto &image : resources.sampled_images) {
        const unsigned int slot = compiler.get_decoration(image.id, spv::DecorationBinding);
        bool found = false;
        for (const EffectBindingIR &binding : stage.layout.bindings) {
            if (binding.registerSet == kEffectRegisterSampler && static_cast<unsigned int>(binding.registerIndex) == slot) {
                compiler.set_name(image.id, binding.name);
                found = true;
                break;
            }
        }
        if (!found) {
            error = "missing CTAB sampler for s" + std::to_string(slot);
            return false;
        }
    }
    return true;
}

bool
crossCompile(const std::vector<uint32_t> &words, const TranslateOptions &options, bool fragment, std::string &source,
    std::string &error)
{
    if (words.empty()) {
        source.clear();
        return true;
    }
    try {
        const LegacyStage *layout = fragment ? options.pixelLayout : options.vertexLayout;
        if (options.language == kLanguageTypeHLSL) {
            OutputCompiler<spirv_cross::CompilerHLSL> compiler(words);
            if (fragment && !compiler.setupPixelOutput(options, error)) {
                return false;
            }
            spirv_cross::CompilerHLSL::Options hlsl;
            hlsl.shader_model = 41;
            compiler.set_hlsl_options(hlsl);
            if (layout) {
                if (!bindLegacyResources(compiler, *layout, fragment, error)) {
                    return false;
                }
                for (const auto &attr : layout->attributes) {
                    compiler.add_vertex_attribute_remap(spirv_cross::HLSLVertexAttributeRemap { attr.location, attr.semantic });
                }
            }
            source = compiler.compile();
            return true;
        }
        if (options.language == kLanguageTypeMSL) {
            OutputCompiler<spirv_cross::CompilerMSL> compiler(words);
            if (fragment && !compiler.setupPixelOutput(options, error)) {
                return false;
            }
            spirv_cross::CompilerMSL::Options msl;
            msl.msl_version = spirv_cross::CompilerMSL::Options::make_msl_version(2, 0);
            if (layout) {
                if (!bindLegacyResources(compiler, *layout, fragment, error)) {
                    return false;
                }
                msl.enable_decoration_binding = true;
                const auto resources = compiler.get_shader_resources();
                for (const auto &image : resources.sampled_images) {
                    spirv_cross::MSLResourceBinding binding = {};
                    binding.stage = fragment ? spv::ExecutionModelFragment : spv::ExecutionModelVertex;
                    binding.desc_set = compiler.get_decoration(image.id, spv::DecorationDescriptorSet);
                    binding.binding = compiler.get_decoration(image.id, spv::DecorationBinding);
                    binding.msl_sampler = binding.msl_texture = binding.binding;
                    compiler.add_msl_resource_binding(binding);
                }
                if (!fragment) {
                    for (const auto &input : resources.stage_inputs) {
                        const uint32_t location = compiler.get_decoration(input.id, spv::DecorationLocation);
                        bool found = false;
                        for (const auto &attr : layout->attributes) {
                            if (attr.location == location) {
                                compiler.set_decoration(input.id, spv::DecorationLocation, attr.slot);
                                found = true;
                                break;
                            }
                        }
                        if (!found) {
                            error = "unmapped Metal vertex location " + std::to_string(location);
                            return false;
                        }
                    }
                }
            }
            compiler.set_msl_options(msl);
            if (!options.metalEntry.empty()) {
                compiler.rename_entry_point("main", options.metalEntry,
                    fragment ? spv::ExecutionModelFragment : spv::ExecutionModelVertex);
            }
            source = compiler.compile();
            return true;
        }
        if (options.language == kLanguageTypeSPIRV) {
            source.clear();
            return true;
        }
        OutputCompiler<spirv_cross::CompilerGLSL> compiler(words);
        if (fragment && !compiler.setupPixelOutput(options, error)) {
            return false;
        }
        spirv_cross::CompilerGLSL::Options glsl;
        glsl.es = options.language == kLanguageTypeESSL;
        glsl.version = options.version > 0 ? static_cast<uint32_t>(options.version) : (glsl.es ? 300u : 330u);
        compiler.set_common_options(glsl);
        source = compiler.compile();
        return true;
    }
    catch (const std::exception &ex) {
        error = ex.what();
        return false;
    }
    catch (...) {
        error = "unknown SPIRV-Cross error";
        return false;
    }
}

} /* namespace anonymous */

bool
translateSPIRV(const std::vector<uint32_t> &vertex, const std::vector<uint32_t> &fragment,
    const TranslateOptions &options, std::string &vertexSource, std::string &fragmentSource,
    std::vector<uint32_t> &vertexOut, std::vector<uint32_t> &fragmentOut, std::string &error)
{
    vertexOut = vertex;
    fragmentOut = fragment;
    if (options.language == kLanguageTypeSPIRV) {
        vertexSource.clear();
        fragmentSource.clear();
        return true;
    }
    if (!crossCompile(vertex, options, false, vertexSource, error)) {
        return false;
    }
    if (!crossCompile(fragment, options, true, fragmentSource, error)) {
        return false;
    }
    return true;
}

} /* namespace fx9next */
