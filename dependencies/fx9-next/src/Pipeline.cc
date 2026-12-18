/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is licensed under MIT license. for more details, see LICENSE.txt.
 */

#include "fx9next/Pipeline.h"

#include "fx9next/Encoding.h"
#include "fx9next/Lowering.h"
#include "fx9next/Parser.h"
#include "fx9next/ProductWriter.h"

namespace fx9next {

Pipeline::Pipeline()
    : m_metalEntry("fx9_metal_main")
    , m_metalUbo("nanoem_uniforms")
    , m_language(kLanguageTypeGLSL)
    , m_version(330)
    , m_optimize(false)
    , m_validate(false)
{
}

Pipeline::~Pipeline()
{
}

bool
Pipeline::compile(const char *path, EffectProduct &effectProduct)
{
    std::string source;
    if (!path || !readTextSource(path, source)) {
        effectProduct = EffectProduct();
        effectProduct.sink.info = std::string("cannot open ") + (path ? path : "");
        return false;
    }
    return compile(source, path ? path : "", effectProduct);
}

bool
Pipeline::compile(const std::string &source, const char *filename, EffectProduct &effectProduct)
{
    effectProduct = EffectProduct();
    const char *name = filename ? filename : "";
    if (m_legacyBytecode) {
#ifndef FX9NEXT_HAS_VKD3D
        effectProduct.sink.info = "DX9 bytecode backend was not built with vkd3d-shader";
        return false;
#else
        if (m_language != kLanguageTypeHLSL && m_language != kLanguageTypeMSL) {
            effectProduct.sink.info = "DX9 bytecode backend supports D3D11/HLSL and Metal/MSL output";
            return false;
        }
#endif
    }
    std::string prepared, error;
    if (!m_pp.process(decodeTextSource(source.data(), source.size()), name, prepared, error)) {
        effectProduct.sink.info = error;
        return false;
    }
    TranslationUnit unit;
    unit.includes = m_pp.includedPaths();
    Parser parser;
    if (!parser.parse(prepared, name, unit, error, m_legacyBytecode)) {
        effectProduct.sink.info = error;
        effectProduct.sink.debug = prepared;
        return false;
    }
    if (m_legacyBytecode && unit.techniques.empty()) {
        effectProduct.sink.info = "No MME technique in the preprocessed source";
        return false;
    }
    std::vector<ShaderModuleIR> shaders;
    EffectModuleIR effect;
    DiagnosticSink diagnostics;
    Lowering lowering;
    if (!lowering.lower(unit, shaders, effect, diagnostics)) {
        effectProduct.sink.info = diagnostics.format();
        effectProduct.sink.debug = prepared;
        return false;
    }
    const bool ok = writeEffectProduct(
        unit, effect, shaders, m_language, m_metalEntry, m_metalUbo, m_version, m_validate, effectProduct);
    if (!ok && effectProduct.sink.info.empty()) {
        effectProduct.sink.info = "passes=" + std::to_string(effectProduct.numPasses) +
            " compiled=" + std::to_string(effectProduct.numCompiledPasses) +
            " functions=" + std::to_string(unit.functions.size()) +
            " techniques=" + std::to_string(unit.techniques.size());
        if (!effectProduct.sink.builder.empty()) {
            effectProduct.sink.info += " builder=" + effectProduct.sink.builder;
        }
        if (!effectProduct.sink.translator.empty()) {
            effectProduct.sink.info += " xlate=" + *effectProduct.sink.translator.begin();
        }
    }
    return ok;
}

void
Pipeline::addIncludeSource(const std::string &filePath, const std::string &sourceData)
{
    m_pp.addIncludeSource(filePath, sourceData);
}

void
Pipeline::setDefineMacro(const std::string &key, const std::string &value)
{
    m_pp.setMacro(key, value);
}

bool
Pipeline::containsDefineMacro(const std::string &key) const
{
    return m_pp.containsMacro(key);
}

void
Pipeline::removeDefineMacro(const std::string &key)
{
    m_pp.removeMacro(key);
}

BuiltInLocationMap
Pipeline::vertexShaderInputLocations() const
{
    return m_vsInputLocations;
}

void
Pipeline::setVertexShaderInputLocations(const BuiltInLocationMap &value)
{
    m_vsInputLocations = value;
}

BuiltInVariableMap
Pipeline::vertexShaderInputVariables() const
{
    return m_vsInputVariables;
}

void
Pipeline::setVertexShaderInputVariables(const BuiltInVariableMap &value)
{
    m_vsInputVariables = value;
}

BuiltInVariableMap
Pipeline::pixelShaderInputVariables() const
{
    return m_psInputVariables;
}

void
Pipeline::setPixelShaderInputVariables(const BuiltInVariableMap &value)
{
    m_psInputVariables = value;
}

std::string
Pipeline::metalShaderEntryPoint() const
{
    return m_metalEntry;
}

void
Pipeline::setMetalShaderEntryPoint(const std::string &value)
{
    m_metalEntry = value;
}

std::string
Pipeline::metalShaderUniformBufferName() const
{
    return m_metalUbo;
}

void
Pipeline::setMetalShaderUniformBufferName(const std::string &value)
{
    m_metalUbo = value;
}

LanguageType
Pipeline::targetLanguage() const
{
    return m_language;
}

void
Pipeline::setTargetLanguage(LanguageType value)
{
    m_language = value;
}

int
Pipeline::version() const
{
    return m_version;
}

void
Pipeline::setVersion(int value)
{
    m_version = value;
}

bool
Pipeline::isOptimizeEnabled() const
{
    return m_optimize;
}

void
Pipeline::setOptimizeEnabled(bool value)
{
    m_optimize = value;
}

bool
Pipeline::isValidationEnabled() const
{
    return m_validate;
}

void
Pipeline::setValidationEnabled(bool value)
{
    m_validate = value;
}

} /* namespace fx9next */
