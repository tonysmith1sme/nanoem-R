/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/Effect.h"

#if BX_PLATFORM_WINDOWS
#include "bx/readerwriter.h"
#include <d3d11shader.h>
#include <d3dcommon.h>
#include <d3dcompiler.h>
#if defined(__MINGW32__)
#define D3DCOMPILE_FLAGS2_FORCE_ROOT_SIGNATURE_LATEST 0
#endif
namespace {
typedef HRESULT(WINAPI *pfn_D3DCompile)(LPCVOID pSrcData, SIZE_T SrcDataSize, LPCSTR pSourceName,
    CONST D3D_SHADER_MACRO *pDefines, LPD3DINCLUDE pInclude, LPCSTR pEntrypoint, LPCSTR pTarget, UINT Flags1,
    UINT Flags2, LPD3DBLOB *ppCode, LPD3DBLOB *ppErrorMsgs);
void *g_D3DCompilerDll = nullptr;
pfn_D3DCompile g_D3DCompile = nullptr;
} /* namespace anonymous */
#endif /* BX_PLATFORM_WINDOWS */

#include "emapp/Accessory.h"
#include "emapp/AccessoryProgramBundle.h"
#include "emapp/Archiver.h"
#include "emapp/Constants.h"
#include "emapp/FileUtils.h"
#include "emapp/ICamera.h"
#include "emapp/IEventPublisher.h"
#include "emapp/IFileManager.h"
#include "emapp/ILight.h"
#include "emapp/ImageLoader.h"
#include "emapp/ListUtils.h"
#include "emapp/Model.h"
#include "emapp/ModelProgramBundle.h"
#include "emapp/PixelFormat.h"
#include "emapp/PluginFactory.h"
#include "emapp/Progress.h"
#include "emapp/Project.h"
#include "emapp/ShadowCamera.h"
#include "emapp/StringUtils.h"
#include "dx9rt/PixelFormat.h"

#include "emapp/effect/AnimatedImageContainer.h"
#include "emapp/effect/RenderTargetMipmapGenerator.h"
#include "emapp/effect/RenderTargetNormalizer.h"
#include "emapp/effect/TextureUtils.h"
#include "emapp/model/Morph.h"
#include "emapp/private/CommonInclude.h"

#include "./effect/EffectCommon.inl"
#include "./protoc/effect.pb-c.h"

#include "bx/hash.h"

#include <stdlib.h>

namespace nanoem {
namespace effect {
namespace {

static const char *const kObjectKeyLiteral = "Object";
static const char *const kObjectGeometryValueLiteral = "Geometry";
static const char *const kObjectLightValueLiteral = "Light";
static const char *const kObjectCameraValueLiteral = "Camera";
static const char *const kSyncInEditModeKeyLiteral = "SyncInEditMode";
static const char *const kNameKeyLiteral = "name";
static const char *const kItemKeyLiteral = "item";
static const char *const kResourceTypeKeyLiteral = "ResourceType";
static const char *const kResourceType1DValueLiteral = "1D";
static const char *const kResourceType2DValueLiteral = "2D";
static const char *const kResourceType3DValueLiteral = "3D";
static const char *const kResourceTypeCubeValueLiteral = "CUBE";
static const char *const kResourceNameKeyLiteral = "ResourceName";
static const char *const kTextureNameKeyLiteral = "TextureName";
static const char *const kWidthKeyLiteral = "Width";
static const char *const kHeightKeyLiteral = "Height";
static const char *const kDepthKeyLiteral = "Depth";
static const char *const kDimensionsKeyLiteral = "Dimensions";
static const char *const kViewportRatioKeyLiteral = "ViewportRatio";
static const char *const kFormatKeyLiteral = "Format";
static const char *const kMiplevelsKeyLiteral = "Miplevels";
static const char *const kLevelsKeyLiteral = "Levels";
static const char *const kOffsetKeyLiteral = "Offset";
static const char *const kSpeedKeyLiteral = "Speed";
static const char *const kSeekVariableKeyLiteral = "SeekVariable";
static const char *const kClearColorKeyLiteral = "ClearColor";
static const char *const kClearDepthKeyLiteral = "ClearDepth";
static const char *const kAntiAliasKeyLiteral = "AntiAlias";
static const char *const kDescriptionKeyLiteral = "Description";
static const char *const kDefaultEffectKeyLiteral = "DefaultEffect";
static const char *const kScriptOutputKeyLiteral = "ScriptOutput";
static const char *const kScriptOutputColorValueLiteral = "color";
static const char *const kScriptClassKeyLiteral = "ScriptClass";
static const char *const kScriptClassObjectValueLiteral = "object";
static const char *const kScriptClassSceneValueLiteral = "scene";
static const char *const kScriptClassSceneObjectValueLiteral = "sceneorobject";
static const char *const kScriptOrderKeyLiteral = "ScriptOrder";
static const char *const kScriptOrderStandardValueLiteral = "standard";
static const char *const kScriptOrderPreProcessValueLiteral = "preprocess";
static const char *const kScriptOrderPostProcessValueLiteral = "postprocess";
static const char *const kScriptRenderColorTargetValueLiteral = "RenderColorTarget";
static const char *const kScriptRenderColorTarget0ValueLiteral = "RenderColorTarget0";
static const char *const kScriptRenderColorTarget1ValueLiteral = "RenderColorTarget1";
static const char *const kScriptRenderColorTarget2ValueLiteral = "RenderColorTarget2";
static const char *const kScriptRenderColorTarget3ValueLiteral = "RenderColorTarget3";
static const char *const kScriptRenderDepthStencilValueLiteral = "RenderDepthStencilTarget";
static const char *const kScriptClearSetColorValueLiteral = "ClearSetColor";
static const char *const kScriptClearSetDepthValueLiteral = "ClearSetDepth";
static const char *const kScriptClearValueLiteral = "Clear";
static const char *const kScriptScriptExternalValueLiteral = "ScriptExternal";
static const char *const kScriptPassValueLiteral = "Pass";
static const char *const kScriptLoopByCountValueLiteral = "LoopByCount";
static const char *const kScriptLoopGetIndexValueLiteral = "LoopGetIndex";
static const char *const kScriptLoopEndValueLiteral = "LoopEnd";
static const char *const kScriptDrawValueLiteral = "Draw";

static bool
isMetalEffectResourceConstrained() NANOEM_DECL_NOEXCEPT
{
    const char *value = getenv("NANOEM_DISABLE_METAL_EFFECT_MEMORY_OPTIMIZATION");
    return sg::is_backend_metal(sg::query_backend()) && value && StringUtils::equals(value, "0");
}

static int
metalEffectMaxRenderTargetSize() NANOEM_DECL_NOEXCEPT
{
    if (!sg::is_backend_metal(sg::query_backend())) {
        return 0;
    }
    const char *value = getenv("NANOEM_EFFECT_METAL_MAX_RENDER_TARGET_SIZE");
    const int limit = sg::query_limits().max_image_size_2d;
    const int size = value ? atoi(value) : (isMetalEffectResourceConstrained() ? 4096 : limit);
    return glm::clamp(size, 1, glm::max(limit, 1));
}

static int
metalEffectMaxRenderTargetMipmaps() NANOEM_DECL_NOEXCEPT
{
    const char *value = getenv("NANOEM_EFFECT_METAL_MAX_RENDER_TARGET_MIPMAPS");
    const int numMipmaps = value ? atoi(value) : (isMetalEffectResourceConstrained() ? 1 : int(SG_MAX_MIPMAPS));
    return glm::clamp(numMipmaps, 1, int(SG_MAX_MIPMAPS));
}

static int
metalEffectMaxTextureMipmaps() NANOEM_DECL_NOEXCEPT
{
    const char *value = getenv("NANOEM_EFFECT_METAL_MAX_TEXTURE_MIPMAPS");
    const int numMipmaps = value ? atoi(value) : (isMetalEffectResourceConstrained() ? 1 : int(SG_MAX_MIPMAPS));
    return glm::clamp(numMipmaps, 1, int(SG_MAX_MIPMAPS));
}

static Vector4
constrainMetalEffectRenderTargetSize(const Vector4 &value) NANOEM_DECL_NOEXCEPT
{
    Vector4 result(value);
    const nanoem_f32_t maxSize = nanoem_f32_t(metalEffectMaxRenderTargetSize());
    if (maxSize > 0) {
        const nanoem_f32_t currentMaxSize = glm::max(result.x, result.y);
        if (currentMaxSize > maxSize) {
            const nanoem_f32_t ratio = maxSize / currentMaxSize;
            result.x = glm::max(glm::floor(result.x * ratio), 1.0f);
            result.y = glm::max(glm::floor(result.y * ratio), 1.0f);
        }
    }
    return result;
}

static int
constrainMetalEffectRenderTargetMipLevels(int value, sg_pixel_format format) NANOEM_DECL_NOEXCEPT
{
    if (sg::is_backend_metal(sg::query_backend())) {
        const sg_pixelformat_info info = sg::query_pixelformat(format);
        return info.filter && info.render && !info.depth ? glm::min(value, metalEffectMaxRenderTargetMipmaps()) : 1;
    }
    return value;
}

static int
resolveMMEEffectRenderTargetSampleCount(const Project *project, bool enableAA) NANOEM_DECL_NOEXCEPT
{
    if (!enableAA) {
        return 1;
    }
    const int requested = project ? project->sampleCount() : 1;
    if (isMetalEffectResourceConstrained()) {
        return 1;
    }
    return glm::max(requested, 1);
}

static void
constrainMetalEffectTextureMipLevels(sg_image_desc &desc) NANOEM_DECL_NOEXCEPT
{
    if (sg::is_backend_metal(sg::query_backend()) && desc.num_mipmaps > 1) {
        const int numMipmaps = glm::min(desc.num_mipmaps, metalEffectMaxTextureMipmaps());
        for (int face = 0; face < SG_CUBEFACE_NUM; ++face) {
            for (int i = numMipmaps; i < desc.num_mipmaps; i++) {
                desc.data.subimage[face][i] = sg_range {};
            }
        }
        desc.num_mipmaps = numMipmaps;
    }
}

static sg_pixel_format
resolveTexturePixelFormat(sg_pixel_format sourceFormat, sg_pixel_format requestedFormat) NANOEM_DECL_NOEXCEPT
{
    if (requestedFormat == SG_PIXELFORMAT_SRGB8A8 && sourceFormat == SG_PIXELFORMAT_RGBA8) {
        return requestedFormat;
    }
    else if (requestedFormat == SG_PIXELFORMAT_RGBA8 && sourceFormat == SG_PIXELFORMAT_SRGB8A8) {
        return requestedFormat;
    }
    return sourceFormat;
}

static URI
resolveEffectImageURI(const URI &effectURI, const String &filename)
{
    const URI original = Project::resolveArchiveURI(effectURI, filename);
#if BX_PLATFORM_WINDOWS
    if (!Project::isArchiveURI(effectURI) && !FileUtils::exists(original) && !filename.empty()) {
        // Japanese MME archives are sometimes extracted with a Chinese code
        // page (or vice versa). Only try lossless reinterpretations of the
        // relative resource name. Keep the original name for archive export.
        MutableWideString wide;
        StringUtils::getWideCharString(filename.c_str(), wide);
        const UINT codePages[] = { 932, 936 };
        for (int i = 0; i < 2; ++i) {
            BOOL substituted = FALSE;
            MutableString raw;
            raw.resize(wide.size() * 2);
            const int length = WideCharToMultiByte(codePages[i], WC_NO_BEST_FIT_CHARS, wide.data(), -1, raw.data(),
                Inline::saturateInt32(raw.size()), nullptr, &substituted);
            if (substituted || length < 2) {
                continue;
            }
            MutableWideString unpacked;
            unpacked.resize(length);
            if (MultiByteToWideChar(codePages[1 - i], MB_ERR_INVALID_CHARS, raw.data(), length, unpacked.data(),
                    length) <= 0) {
                continue;
            }
            MutableString utf8;
            StringUtils::getMultiBytesString(unpacked.data(), utf8);
            if (!StringUtils::equals(filename.c_str(), utf8.data()) && !strchr(utf8.data(), '\\')) {
                const URI candidate = Project::resolveArchiveURI(effectURI, utf8.data());
                if (FileUtils::exists(candidate)) {
                    return candidate;
                }
            }
        }
    }
#endif
    return original;
}

struct AttributeUsage {
    const char *m_name;
    int m_variant;
};

class PrivateEffectUtils NANOEM_DECL_SEALED : private NonCopyable {
public:
    static void parseAnnotations(Fx9__Effect__Annotation *const *annotationsPtr, size_t numAnnotations,
        nanoem_unicode_string_factory_t *factory, AnnotationMap &annotations);
    static nanoem_u32_t offsetParameterType(const Fx9__Effect__Parameter *parameter) NANOEM_DECL_NOEXCEPT;
    static ParameterType determineParameterType(const Fx9__Effect__Parameter *parameter) NANOEM_DECL_NOEXCEPT;
    static String concatPrefix(const char *const name, const char *const prefix);
    static void fillFallbackImage(
        sg_image *images, const nanoem_u8_t imageCount, const sg_image &fallbackImage) NANOEM_DECL_NOEXCEPT;
    static int sortRenderStateAscent(const void *left, const void *right) NANOEM_DECL_NOEXCEPT;

    template <typename TShader, typename TSymbol, typename TUniform, typename TAttribute>
    static void appendShaderVariablesHeaderComment(
        const TShader *shaderPtr, const Preshader &preshader, String &newShaderCode);
    static void appendShaderVariablesHeaderComment(const Fx9__Effect__Shader *shaderPtr, String &newShaderCode);
    static void setRegisterIndex(const Fx9__Effect__Symbol *symbolPtr, RegisterIndexMap &registerIndices);
    static bool attachShaderSource(const Fx9__Effect__Shader *shaderPtr, const char *techniqueName,
        const char *passName, sg_shader_stage_desc &desc, String &newShaderCode, Error &error,
        const PipelineDescriptor *pipeline = nullptr);
    static void retrieveShaderSymbols(const Fx9__Effect__Shader *shaderPtr, RegisterIndexMap &registerIndices,
        UniformBufferOffsetMap &uniformBufferOffsetMap);
    static void setImageTypesFromSampler(
        const Fx9__Effect__Shader *shaderPtr, sg_shader_image_desc *shaderSamplers) NANOEM_DECL_NOEXCEPT;
    static void retrieveShaderSamplers(const Fx9__Effect__Shader *shader, sg_shader_stage stage,
        sg_shader_image_desc *images, ImageDescriptionMap &textures, SamplerRegisterIndexMap &registers,
        PassSamplerDescriptions &samplers);
    static void fillShaderImageDescriptions(const char *prefix, sg_shader_image_desc *desc, StringList &names);
    static void parseSubsetString(char *ptr, int numMaterials, Effect::MaterialIndexSet &output);
    static bool hasShaderSource(const sg_shader_desc &desc) NANOEM_DECL_NOEXCEPT;
    static bool isUnusedEmptyPass(const Fx9__Effect__Pass *pass, const AnnotationMap &annotations);
    static Vector3 angle(const Accessory *accessory);

    static inline void
    countRegisterSet(const Fx9__Effect__Dx9ms__Shader *shaderPtr, GlobalUniform::Buffer &buffer)
    {
        effect::countRegisterSet(shaderPtr->symbols, shaderPtr->n_symbols, buffer);
    }
    static inline void
    countRegisterSet(const Fx9__Effect__Shader *shaderPtr, GlobalUniform::Buffer &buffer)
    {
        effect::countRegisterSet(shaderPtr->symbols, shaderPtr->n_symbols, buffer);
    }
};

static void
compileHLSLShaderSource(Fx9__Effect__Shader__Type shaderType, const char *techniqueName, const char *passName,
    sg_shader_stage_desc &desc, String &newShaderCode, Error &error)
{
#if BX_PLATFORM_WINDOWS
    bx::MemoryBlock block(g_emapp_allocator);
    bx::MemoryWriter writer(&block);
    String newFilename(techniqueName);
    newFilename.append("_");
    newFilename.append(passName);
    const char *shaderProfile = nullptr;
    switch (shaderType) {
    case FX9__EFFECT__SHADER__TYPE__ST_PIXEL: {
        newFilename.append("_PS.hlsl");
        shaderProfile = "ps_4_1";
        break;
    }
    case FX9__EFFECT__SHADER__TYPE__ST_VERTEX: {
        newFilename.append("_VS.hlsl");
        shaderProfile = "vs_4_1";
        break;
    }
    default:
        nanoem_assert(false, "must NOT reach here");
        break;
    }
    const UINT flags = 0
#if defined(NANOEM_ENABLE_DEBUG_LABEL)
        | D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION | D3DCOMPILE_DEBUG_NAME_FOR_SOURCE
#else
        | D3DCOMPILE_OPTIMIZATION_LEVEL1
#endif
        ;
    if (g_D3DCompile) {
        const UINT flags2 = D3DCOMPILE_FLAGS2_FORCE_ROOT_SIGNATURE_LATEST;
        ID3DBlob *assemblyBlob = nullptr, *errorBlob = nullptr;
        HRESULT result = g_D3DCompile(newShaderCode.c_str(), newShaderCode.size(), newFilename.c_str(), nullptr,
            nullptr, "main", shaderProfile, flags, flags2, &assemblyBlob, &errorBlob);
        if (SUCCEEDED(result) && assemblyBlob) {
            const char *ptr = static_cast<const char *>(assemblyBlob->GetBufferPointer());
            newShaderCode = String(ptr, assemblyBlob->GetBufferSize());
            desc.bytecode.ptr = reinterpret_cast<const nanoem_u8_t *>(newShaderCode.c_str());
            desc.bytecode.size = newShaderCode.size();
        }
        else {
            const String reason = errorBlob
                ? String(static_cast<const char *>(errorBlob->GetBufferPointer()), errorBlob->GetBufferSize())
                : String("D3DCompile failed without a diagnostic");
            error = Error(reason.c_str(), result, Error::kDomainTypeOS);
        }
        if (assemblyBlob) {
            assemblyBlob->Release();
        }
        if (errorBlob) {
            errorBlob->Release();
        }
    }
    else {
        error = Error("Failed to load D3DCompile family dll.", 0, Error::kDomainTypeOS);
    }
#else
    BX_UNUSED_6(shaderType, techniqueName, passName, desc, newShaderCode, error);
#endif
}

static void
compileHLSLShaderSource(const Fx9__Effect__Shader *shaderPtr, const char *techniqueName, const char *passName,
    sg_shader_stage_desc &desc, String &newShaderCode, Error &error)
{
    compileHLSLShaderSource(shaderPtr->type, techniqueName, passName, desc, newShaderCode, error);
}

static bool
buildAlphaTestCondition(const PipelineDescriptor &pd, const char *alphaExpr, String &condition)
{
    const nanoem_f32_t reference = nanoem_f32_t(pd.m_alphaTestReference) / 255.0f;
    char referenceBuffer[32];
    StringUtils::format(referenceBuffer, sizeof(referenceBuffer), "%.8ff", reference);
    switch (pd.m_alphaTestCompareFunc) {
    case SG_COMPAREFUNC_NEVER:
        condition = "false";
        return true;
    case SG_COMPAREFUNC_LESS:
        StringUtils::format(referenceBuffer, sizeof(referenceBuffer), "(%s < %.8ff)", alphaExpr, reference);
        condition = referenceBuffer;
        return true;
    case SG_COMPAREFUNC_EQUAL:
        StringUtils::format(referenceBuffer, sizeof(referenceBuffer), "(%s == %.8ff)", alphaExpr, reference);
        condition = referenceBuffer;
        return true;
    case SG_COMPAREFUNC_LESS_EQUAL:
        StringUtils::format(referenceBuffer, sizeof(referenceBuffer), "(%s <= %.8ff)", alphaExpr, reference);
        condition = referenceBuffer;
        return true;
    case SG_COMPAREFUNC_GREATER:
        StringUtils::format(referenceBuffer, sizeof(referenceBuffer), "(%s > %.8ff)", alphaExpr, reference);
        condition = referenceBuffer;
        return true;
    case SG_COMPAREFUNC_NOT_EQUAL:
        StringUtils::format(referenceBuffer, sizeof(referenceBuffer), "(%s != %.8ff)", alphaExpr, reference);
        condition = referenceBuffer;
        return true;
    case SG_COMPAREFUNC_GREATER_EQUAL:
        StringUtils::format(referenceBuffer, sizeof(referenceBuffer), "(%s >= %.8ff)", alphaExpr, reference);
        condition = referenceBuffer;
        return true;
    case SG_COMPAREFUNC_ALWAYS:
    case _SG_COMPAREFUNC_DEFAULT:
    default:
        condition = "true";
        return true;
    }
}

static bool
injectPixelShaderOutputStateAssignmentBlock(
    Fx9__Effect__Shader__BodyCase bodyCase, const PipelineDescriptor &pd, String &newShaderCode)
{
    static const char *kTargetLiteral = "_RESERVED_IDENTIFIER_FIXUP_gl_FragData[0] = ";
    const char *begin = newShaderCode.c_str();
    const char *target = strstr(begin, kTargetLiteral);
    if (!target) {
        return false;
    }
    const char *expression = target + StringUtils::length(kTargetLiteral);
    const char *expressionEnd = StringUtils::indexOf(expression, ';');
    if (!expressionEnd) {
        return false;
    }
    const String originalExpression(expression, expressionEnd - expression);
    String replacement;
    const bool hasAlphaTest = pd.m_hasAlphaTestEnabled && pd.m_alphaTestEnabled;
    const bool hasSRGBWrite = pd.m_hasSRGBWriteEnabled && pd.m_srgbWriteEnabled;
    String condition;
    if (hasAlphaTest && !buildAlphaTestCondition(pd, "nanoem_output_color.a", condition)) {
        return false;
    }
    if (bodyCase == FX9__EFFECT__SHADER__BODY_HLSL) {
        replacement.append("float4 nanoem_output_color = ");
        replacement.append(originalExpression.c_str());
        replacement.append(";\n");
        if (hasAlphaTest) {
            replacement.append("    if (!(");
            replacement.append(condition.c_str());
            replacement.append(")) {\n        discard;\n    }\n");
        }
        if (hasSRGBWrite) {
            replacement.append("    float3 nanoem_output_linear = saturate(nanoem_output_color.rgb);\n"
                               "    nanoem_output_color.rgb = float3(\n"
                               "        nanoem_output_linear.x <= 0.0031308f ? nanoem_output_linear.x * 12.92f : "
                               "1.055f * pow(nanoem_output_linear.x, 1.0f / 2.4f) - 0.055f,\n"
                               "        nanoem_output_linear.y <= 0.0031308f ? nanoem_output_linear.y * 12.92f : "
                               "1.055f * pow(nanoem_output_linear.y, 1.0f / 2.4f) - 0.055f,\n"
                               "        nanoem_output_linear.z <= 0.0031308f ? nanoem_output_linear.z * 12.92f : "
                               "1.055f * pow(nanoem_output_linear.z, 1.0f / 2.4f) - 0.055f);\n");
        }
        replacement.append("    ");
        replacement.append(kTargetLiteral);
        replacement.append("nanoem_output_color");
    }
    else if (bodyCase == FX9__EFFECT__SHADER__BODY_GLSL) {
        replacement.append("vec4 nanoem_output_color = ");
        replacement.append(originalExpression.c_str());
        replacement.append(";\n");
        if (hasAlphaTest) {
            replacement.append("    if (!(");
            replacement.append(condition.c_str());
            replacement.append(")) {\n        discard;\n    }\n");
        }
        if (hasSRGBWrite) {
            replacement.append("    vec3 nanoem_output_linear = clamp(nanoem_output_color.rgb, 0.0, 1.0);\n"
                               "    nanoem_output_color.rgb = vec3(\n"
                               "        nanoem_output_linear.x <= 0.0031308 ? nanoem_output_linear.x * 12.92 : "
                               "1.055 * pow(nanoem_output_linear.x, 1.0 / 2.4) - 0.055,\n"
                               "        nanoem_output_linear.y <= 0.0031308 ? nanoem_output_linear.y * 12.92 : "
                               "1.055 * pow(nanoem_output_linear.y, 1.0 / 2.4) - 0.055,\n"
                               "        nanoem_output_linear.z <= 0.0031308 ? nanoem_output_linear.z * 12.92 : "
                               "1.055 * pow(nanoem_output_linear.z, 1.0 / 2.4) - 0.055);\n");
        }
        replacement.append("    ");
        replacement.append(kTargetLiteral);
        replacement.append("nanoem_output_color");
    }
    else {
        return false;
    }
    String rebuilt;
    rebuilt.reserve(newShaderCode.size() + replacement.size());
    rebuilt.append(begin, target);
    rebuilt.append(replacement.c_str());
    rebuilt.append(expressionEnd, begin + newShaderCode.size());
    newShaderCode = rebuilt;
    return true;
}

void
PrivateEffectUtils::parseAnnotations(Fx9__Effect__Annotation *const *annotationsPtr, size_t numAnnotations,
    nanoem_unicode_string_factory_t *factory, AnnotationMap &annotations)
{
    annotations.clear();
    for (size_t i = 0; i < numAnnotations; i++) {
        const Fx9__Effect__Annotation *annotation = annotationsPtr[i];
        const String name(StringUtils::toLowerCase(annotation->name));
        AnnotationValue value;
        switch (annotation->value_case) {
        case FX9__EFFECT__ANNOTATION__VALUE_BVAL: {
            value.m_bool = annotation->bval != 0;
            annotations.insert(tinystl::make_pair(name, value));
            break;
        }
        case FX9__EFFECT__ANNOTATION__VALUE_FVAL: {
            value.m_float = annotation->fval;
            annotations.insert(tinystl::make_pair(name, value));
            break;
        }
        case FX9__EFFECT__ANNOTATION__VALUE_FVAL4: {
            value.m_vector = glm::make_vec4(&annotation->fval4->x);
            annotations.insert(tinystl::make_pair(name, value));
            break;
        }
        case FX9__EFFECT__ANNOTATION__VALUE_IVAL: {
            value.m_int = annotation->ival;
            annotations.insert(tinystl::make_pair(name, value));
            break;
        }
        case FX9__EFFECT__ANNOTATION__VALUE_IVAL4: {
            value.m_vector = glm::make_vec4(&annotation->ival4->x);
            annotations.insert(tinystl::make_pair(name, value));
            break;
        }
        case FX9__EFFECT__ANNOTATION__VALUE_SVAL: {
            const char *sval = annotation->sval;
            StringUtils::getUtf8String(
                sval, StringUtils::length(sval), NANOEM_CODEC_TYPE_SJIS, factory, value.m_string);
            annotations.insert(tinystl::make_pair(name, value));
            break;
        }
        case FX9__EFFECT__ANNOTATION__VALUE_SVAL_UTF8: {
            value.m_string = annotation->sval_utf8;
            annotations.insert(tinystl::make_pair(name, value));
            break;
        }
        case FX9__EFFECT__ANNOTATION__VALUE__NOT_SET:
        default:
            break;
        }
    }
}

nanoem_u32_t
PrivateEffectUtils::offsetParameterType(const Fx9__Effect__Parameter *parameter) NANOEM_DECL_NOEXCEPT
{
    nanoem_u32_t offset = 0;
    switch (parameter->type_common) {
    case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_BOOL: {
        offset = kParameterTypeBool;
        break;
    }
    case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_INT: {
        offset = kParameterTypeInt;
        break;
    }
    case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_FLOAT: {
        offset = kParameterTypeFloat;
        break;
    }
    default:
        switch (parameter->type_dx9ms) {
        case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_BOOL: {
            offset = kParameterTypeBool;
            break;
        }
        case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_INT: {
            offset = kParameterTypeInt;
            break;
        }
        case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_FLOAT: {
            offset = kParameterTypeFloat;
            break;
        }
        default:
            break;
        }
        break;
    }
    return offset;
}

ParameterType
PrivateEffectUtils::determineParameterType(const Fx9__Effect__Parameter *parameter) NANOEM_DECL_NOEXCEPT
{
    ParameterType type = kParameterTypeUnknown;
    if (parameter->has_class_common && parameter->has_type_common) {
        Fx9__Effect__Parameter__TypeCommon typeCommon = parameter->type_common;
        switch (parameter->class_common) {
        case FX9__EFFECT__PARAMETER__CLASS_COMMON__PC_SCALAR: {
            switch (typeCommon) {
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_BOOL: {
                type = kParameterTypeBool;
                break;
            }
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_INT: {
                type = kParameterTypeInt;
                break;
            }
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_FLOAT: {
                type = kParameterTypeFloat;
                break;
            }
            default:
                return type;
            }
            break;
        }
        case FX9__EFFECT__PARAMETER__CLASS_COMMON__PC_VECTOR: {
            nanoem_u32_t offset = offsetParameterType(parameter);
            type = static_cast<ParameterType>(offset + 3);
            break;
        }
        case FX9__EFFECT__PARAMETER__CLASS_COMMON__PC_MATRIX_COLUMNS:
        case FX9__EFFECT__PARAMETER__CLASS_COMMON__PC_MATRIX_ROWS: {
            nanoem_u32_t offset = offsetParameterType(parameter);
            type = static_cast<ParameterType>(offset +
                glm::clamp(parameter->num_rows * parameter->num_columns, nanoem_u32_t(1), nanoem_u32_t(16)) - 1);
            break;
        }
        case FX9__EFFECT__PARAMETER__CLASS_COMMON__PC_OBJECT: {
            switch (typeCommon) {
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_STRING: {
                type = kParameterTypeString;
                break;
            }
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_SAMPLER:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_SAMPLER1D:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_SAMPLER2D:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_SAMPLER3D:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_SAMPLERCUBE: {
                type = static_cast<ParameterType>(
                    typeCommon - FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_SAMPLER + kParameterTypeSampler);
                break;
            }
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_TEXTURE:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_TEXTURE1D:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_TEXTURE2D:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_TEXTURE3D:
            case FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_TEXTURECUBE: {
                type = static_cast<ParameterType>(
                    typeCommon - FX9__EFFECT__PARAMETER__TYPE_COMMON__PT_TEXTURE + kParameterTypeTexture);
                break;
            }
            default:
                return type;
            }
            break;
        }
        default:
            break;
        }
    }
    else {
        Fx9__Effect__Dx9ms__ParameterType typeDX9MS = parameter->type_dx9ms;
        switch (parameter->class_dx9ms) {
        case FX9__EFFECT__DX9MS__PARAMETER_CLASS__PC_SCALAR: {
            switch (typeDX9MS) {
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_BOOL: {
                type = kParameterTypeBool;
                break;
            }
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_INT: {
                type = kParameterTypeInt;
                break;
            }
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_FLOAT: {
                type = kParameterTypeFloat;
                break;
            }
            default:
                return type;
            }
            break;
        }
        case FX9__EFFECT__DX9MS__PARAMETER_CLASS__PC_VECTOR: {
            nanoem_u32_t offset = offsetParameterType(parameter);
            type = static_cast<ParameterType>(offset + 3);
            break;
        }
        case FX9__EFFECT__DX9MS__PARAMETER_CLASS__PC_MATRIX_COLUMNS:
        case FX9__EFFECT__DX9MS__PARAMETER_CLASS__PC_MATRIX_ROWS: {
            nanoem_u32_t offset = offsetParameterType(parameter);
            type = static_cast<ParameterType>(offset +
                glm::clamp(parameter->num_rows * parameter->num_columns, nanoem_u32_t(1), nanoem_u32_t(16)) - 1);
            break;
        }
        case FX9__EFFECT__DX9MS__PARAMETER_CLASS__PC_OBJECT: {
            switch (parameter->type_dx9ms) {
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_STRING: {
                type = kParameterTypeString;
                break;
            }
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_SAMPLER:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_SAMPLER1D:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_SAMPLER2D:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_SAMPLER3D:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_SAMPLERCUBE: {
                type = static_cast<ParameterType>(
                    typeDX9MS - FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_SAMPLER + kParameterTypeSampler);
                break;
            }
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_TEXTURE:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_TEXTURE1D:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_TEXTURE2D:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_TEXTURE3D:
            case FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_TEXTURECUBE: {
                type = static_cast<ParameterType>(
                    typeDX9MS - FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_TEXTURE + kParameterTypeTexture);
                break;
            }
            default:
                return type;
            }
            break;
        }
        default:
            break;
        }
    }
    return type;
}

String
PrivateEffectUtils::concatPrefix(const char *const name, const char *const prefix)
{
    String result;
    result.reserve(StringUtils::length(name) + StringUtils::length(prefix));
    result.append(prefix);
    result.append(name);
    return result;
}

void
PrivateEffectUtils::fillFallbackImage(
    sg_image *images, const nanoem_u8_t imageCount, const sg_image &fallbackImage) NANOEM_DECL_NOEXCEPT
{
    for (nanoem_u8_t i = 0; i < imageCount; i++) {
        sg_image &sd = images[i];
        if (!sg::is_valid(sd)) {
            sd = fallbackImage;
        }
    }
}

int
PrivateEffectUtils::sortRenderStateAscent(const void *left, const void *right) NANOEM_DECL_NOEXCEPT
{
    const Fx9__Effect__RenderState *lvalue = *static_cast<Fx9__Effect__RenderState *const *>(left);
    const Fx9__Effect__RenderState *rvalue = *static_cast<Fx9__Effect__RenderState *const *>(right);
    int result = 0;
    if (lvalue->key > rvalue->key) {
        result = 1;
    }
    else if (lvalue->key < rvalue->key) {
        result = -1;
    }
    return result;
}

template <typename TShader, typename TSymbol, typename TUniform, typename TAttribute>
void
PrivateEffectUtils::appendShaderVariablesHeaderComment(
    const TShader *shaderPtr, const Preshader &preshader, String &newShaderCode)
{
    char buffer[128];
    const size_t numShaderSymbols = shaderPtr->n_symbols;
    struct SymbolSorter {
        static int
        sort(const void *left, const void *right)
        {
            const TSymbol *lvalue = *static_cast<TSymbol *const *>(left);
            const TSymbol *rvalue = *static_cast<TSymbol *const *>(right);
            return StringUtils::compare(lvalue->name, rvalue->name);
        }
    };
    tinystl::vector<TSymbol *, TinySTLAllocator> symbols(shaderPtr->symbols, shaderPtr->symbols + numShaderSymbols);
    qsort(symbols.data(), symbols.size(), sizeof(symbols[0]), SymbolSorter::sort);
    for (size_t i = 0; i < numShaderSymbols; i++) {
        const TSymbol *symbolPtr = symbols[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:symbols:%s]\n", symbolPtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", symbolPtr->register_index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " count = %d\n", symbolPtr->register_count);
        newShaderCode.append(buffer);
        switch (static_cast<Fx9__Effect__Dx9ms__RegisterSet>(symbolPtr->register_set)) {
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_BOOL:
            newShaderCode.append(" type = bool\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_FLOAT4:
            newShaderCode.append(" type = float4\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_INT4:
            newShaderCode.append(" type = int4\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_SAMPLER:
            newShaderCode.append(" type = sampler\n");
            break;
        default:
            break;
        }
    }
    const size_t numPreshaderSymbols = preshader.m_symbols.size();
    for (size_t i = 0; i < numPreshaderSymbols; i++) {
        const Preshader::Symbol &symbol = preshader.m_symbols[i];
        StringUtils::format(buffer, sizeof(buffer), " [preshader:symbols:%s]\n", symbol.m_name.c_str());
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", symbol.m_index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " count = %d\n", symbol.m_count);
        newShaderCode.append(buffer);
        switch (static_cast<Fx9__Effect__Dx9ms__RegisterSet>(symbol.m_set)) {
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_BOOL:
            newShaderCode.append(" type = bool\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_FLOAT4:
            newShaderCode.append(" type = float4\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_INT4:
            newShaderCode.append(" type = int4\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_SAMPLER:
            newShaderCode.append(" type = sampler\n");
            break;
        default:
            break;
        }
    }
    const size_t numUniforms = shaderPtr->n_uniforms;
    struct UniformSorter {
        static int
        sort(const void *left, const void *right)
        {
            const TUniform *lvalue = *static_cast<TUniform *const *>(left);
            const TUniform *rvalue = *static_cast<TUniform *const *>(right);
            return StringUtils::compare(lvalue->name, rvalue->name);
        }
    };
    tinystl::vector<TUniform *, TinySTLAllocator> uniforms(shaderPtr->uniforms, shaderPtr->uniforms + numUniforms);
    qsort(uniforms.data(), uniforms.size(), sizeof(uniforms[0]), UniformSorter::sort);
    for (size_t i = 0; i < numUniforms; i++) {
        const TUniform *uniformPtr = uniforms[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:uniform:%s]\n", uniformPtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", uniformPtr->index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " constant = %d\n", uniformPtr->constant_index);
        newShaderCode.append(buffer);
    }
    const size_t numAttributes = shaderPtr->n_attributes;
    struct AttributeSorter {
        static int
        sort(const void *left, const void *right)
        {
            const TAttribute *lvalue = *static_cast<TAttribute *const *>(left);
            const TAttribute *rvalue = *static_cast<TAttribute *const *>(right);
            return StringUtils::compare(lvalue->name, rvalue->name);
        }
    };
    tinystl::vector<TAttribute *, TinySTLAllocator> inputs(
        shaderPtr->attributes, shaderPtr->attributes + numAttributes);
    qsort(inputs.data(), inputs.size(), sizeof(inputs[0]), AttributeSorter::sort);
    for (size_t i = 0; i < numAttributes; i++) {
        const TAttribute *attributePtr = inputs[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:input:%s]\n", attributePtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", attributePtr->index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " usage = %d\n", attributePtr->usage);
        newShaderCode.append(buffer);
    }
    const size_t numOutputs = shaderPtr->n_outputs;
    tinystl::vector<TAttribute *, TinySTLAllocator> outputs(shaderPtr->outputs, shaderPtr->outputs + numOutputs);
    qsort(outputs.data(), outputs.size(), sizeof(outputs[0]), AttributeSorter::sort);
    for (size_t i = 0; i < numOutputs; i++) {
        const TAttribute *outputPtr = outputs[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:output:%s]\n", outputPtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", outputPtr->index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " usage = %d\n", outputPtr->usage);
        newShaderCode.append(buffer);
    }
    newShaderCode.append("*/\n");
}

void
PrivateEffectUtils::appendShaderVariablesHeaderComment(const Fx9__Effect__Shader *shaderPtr, String &newShaderCode)
{
    char buffer[128];
    const size_t numShaderSymbols = shaderPtr->n_symbols;
    struct SymbolSorter {
        static int
        sort(const void *left, const void *right)
        {
            const Fx9__Effect__Symbol *lvalue = *static_cast<Fx9__Effect__Symbol *const *>(left);
            const Fx9__Effect__Symbol *rvalue = *static_cast<Fx9__Effect__Symbol *const *>(right);
            return StringUtils::compare(lvalue->name, rvalue->name);
        }
    };
    tinystl::vector<Fx9__Effect__Symbol *, TinySTLAllocator> symbols(
        shaderPtr->symbols, shaderPtr->symbols + numShaderSymbols);
    qsort(symbols.data(), symbols.size(), sizeof(symbols[0]), SymbolSorter::sort);
    for (size_t i = 0; i < numShaderSymbols; i++) {
        const Fx9__Effect__Symbol *symbolPtr = symbols[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:symbols:%s]\n", symbolPtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", symbolPtr->register_index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " count = %d\n", symbolPtr->register_count);
        newShaderCode.append(buffer);
        switch (static_cast<Fx9__Effect__Dx9ms__RegisterSet>(symbolPtr->register_set)) {
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_BOOL:
            newShaderCode.append(" type = bool\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_FLOAT4:
            newShaderCode.append(" type = float4\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_INT4:
            newShaderCode.append(" type = int4\n");
            break;
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_SAMPLER:
            newShaderCode.append(" type = sampler\n");
            break;
        default:
            break;
        }
    }
    const size_t numUniforms = shaderPtr->n_uniforms;
    struct UniformSorter {
        static int
        sort(const void *left, const void *right)
        {
            const Fx9__Effect__Uniform *lvalue = *static_cast<Fx9__Effect__Uniform *const *>(left);
            const Fx9__Effect__Uniform *rvalue = *static_cast<Fx9__Effect__Uniform *const *>(right);
            return StringUtils::compare(lvalue->name, rvalue->name);
        }
    };
    tinystl::vector<Fx9__Effect__Uniform *, TinySTLAllocator> uniforms(
        shaderPtr->uniforms, shaderPtr->uniforms + numUniforms);
    qsort(uniforms.data(), uniforms.size(), sizeof(uniforms[0]), UniformSorter::sort);
    for (size_t i = 0; i < numUniforms; i++) {
        const Fx9__Effect__Uniform *uniformPtr = uniforms[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:uniform:%s]\n", uniformPtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", uniformPtr->index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " constant = %d\n", uniformPtr->constant_index);
        newShaderCode.append(buffer);
    }
    struct AttributeSorter {
        static int
        sort(const void *left, const void *right)
        {
            const Fx9__Effect__Attribute *lvalue = *static_cast<Fx9__Effect__Attribute *const *>(left);
            const Fx9__Effect__Attribute *rvalue = *static_cast<Fx9__Effect__Attribute *const *>(right);
            return StringUtils::compare(lvalue->name, rvalue->name);
        }
    };
    const size_t numAttributes = shaderPtr->n_inputs;
    tinystl::vector<Fx9__Effect__Attribute *, TinySTLAllocator> inputs(
        shaderPtr->inputs, shaderPtr->inputs + numAttributes);
    qsort(inputs.data(), inputs.size(), sizeof(inputs[0]), AttributeSorter::sort);
    for (size_t i = 0; i < numAttributes; i++) {
        const Fx9__Effect__Attribute *attributePtr = inputs[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:input:%s]\n", attributePtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", attributePtr->index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " usage = %d\n", attributePtr->usage);
        newShaderCode.append(buffer);
    }
    const size_t numOutputs = shaderPtr->n_outputs;
    tinystl::vector<Fx9__Effect__Attribute *, TinySTLAllocator> outputs(
        shaderPtr->outputs, shaderPtr->outputs + numOutputs);
    qsort(outputs.data(), outputs.size(), sizeof(outputs[0]), AttributeSorter::sort);
    for (size_t i = 0; i < numOutputs; i++) {
        const Fx9__Effect__Attribute *outputPtr = outputs[i];
        StringUtils::format(buffer, sizeof(buffer), " [shader:output:%s]\n", outputPtr->name);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " index = %d\n", outputPtr->index);
        newShaderCode.append(buffer);
        StringUtils::format(buffer, sizeof(buffer), " usage = %d\n", outputPtr->usage);
        newShaderCode.append(buffer);
    }
    newShaderCode.append("*/\n");
}

void
PrivateEffectUtils::setRegisterIndex(const Fx9__Effect__Symbol *symbolPtr, RegisterIndexMap &registerIndices)
{
    const String name(symbolPtr->name);
    RegisterIndexMap::iterator it = registerIndices.find(name);
    if (it != registerIndices.end()) {
        RegisterIndex &index = it->second;
        if (index.m_type == nanoem_u32_t(-1)) {
            index.m_index = symbolPtr->register_index;
            index.m_count = symbolPtr->register_count;
            index.m_type = glm::clamp(nanoem_u32_t(symbolPtr->register_set),
                nanoem_u32_t(FX9__EFFECT__SYMBOL__REGISTER_SET__RS_BOOL),
                nanoem_u32_t(FX9__EFFECT__SYMBOL__REGISTER_SET__RS_FLOAT4));
        }
    }
    else {
        const RegisterIndex &registerIndex = createSymbolRegisterIndex(
            symbolPtr, FX9__EFFECT__SYMBOL__REGISTER_SET__RS_BOOL, FX9__EFFECT__SYMBOL__REGISTER_SET__RS_FLOAT4);
        registerIndices.insert(tinystl::make_pair(name, registerIndex));
    }
}

bool
PrivateEffectUtils::attachShaderSource(const Fx9__Effect__Shader *shaderPtr, const char *techniqueName,
    const char *passName, sg_shader_stage_desc &desc, String &newShaderCode, Error &error,
    const PipelineDescriptor *pipeline)
{
    const Fx9__Effect__Shader__BodyCase body = shaderPtr->body_case;
    const bool needsOutputState = pipeline && shaderPtr->type == FX9__EFFECT__SHADER__TYPE__ST_PIXEL &&
        ((pipeline->m_hasAlphaTestEnabled && pipeline->m_alphaTestEnabled) ||
            (pipeline->m_hasSRGBWriteEnabled && pipeline->m_srgbWriteEnabled));
    const char *source = nullptr;
    switch (body) {
    case FX9__EFFECT__SHADER__BODY_HLSL:
        source = shaderPtr->hlsl;
        break;
    case FX9__EFFECT__SHADER__BODY_GLSL:
        source = shaderPtr->glsl;
        break;
    case FX9__EFFECT__SHADER__BODY_MSL:
        source = shaderPtr->msl;
        desc.entry = "fx9_metal_main";
        break;
    case FX9__EFFECT__SHADER__BODY_SPIRV:
        desc.bytecode.ptr = shaderPtr->spirv.data;
        desc.bytecode.size = shaderPtr->spirv.len;
        return !needsOutputState;
    default:
        return false;
    }
    if (!source || !*source) {
        return false;
    }
    appendShaderVariablesHeaderComment(shaderPtr, newShaderCode);
    newShaderCode.append(source);
    // Older effect products need a final output transform. Apply it while the
    // storage still contains text. D3DCompile replaces it with owned bytecode.
    bool outputStateReady = !needsOutputState || strstr(source, "nanoem_output_color") ||
        strstr(source, "0.0031308");
    if (!outputStateReady && body != FX9__EFFECT__SHADER__BODY_MSL) {
        outputStateReady = injectPixelShaderOutputStateAssignmentBlock(body, *pipeline, newShaderCode);
    }
    if (body == FX9__EFFECT__SHADER__BODY_HLSL) {
        compileHLSLShaderSource(shaderPtr, techniqueName, passName, desc, newShaderCode, error);
    }
    else {
        desc.source = newShaderCode.c_str();
    }
    return outputStateReady && !error.hasReason();
}

void
PrivateEffectUtils::retrieveShaderSymbols(const Fx9__Effect__Shader *shaderPtr, RegisterIndexMap &registerIndices,
    UniformBufferOffsetMap &uniformBufferOffsetMap)
{
    const size_t numUniforms = shaderPtr->n_uniforms;
    for (size_t i = 0; i < numUniforms; i++) {
        const Fx9__Effect__Uniform *uniformPtr = shaderPtr->uniforms[i];
        uniformBufferOffsetMap.insert(tinystl::make_pair(uniformPtr->index, uniformPtr->index));
    }
    const size_t numSymbols = shaderPtr->n_symbols;
    for (size_t i = 0; i < numSymbols; i++) {
        const Fx9__Effect__Symbol *symbolPtr = shaderPtr->symbols[i];
        setRegisterIndex(symbolPtr, registerIndices);
    }
}

void
PrivateEffectUtils::setImageTypesFromSampler(
    const Fx9__Effect__Shader *shaderPtr, sg_shader_image_desc *shaderSamplers) NANOEM_DECL_NOEXCEPT
{
    const size_t numSamplers = shaderPtr->n_samplers;
    for (size_t i = 0; i < numSamplers; i++) {
        const Fx9__Effect__Sampler *samplerPtr = shaderPtr->samplers[i];
        const nanoem_u32_t samplerIndex = samplerPtr->index;
        if (samplerIndex < SG_MAX_SHADERSTAGE_IMAGES) {
            sg_shader_image_desc &desc = shaderSamplers[samplerIndex];
            desc.name = samplerPtr->sampler_name;
            switch (samplerPtr->type) {
            case FX9__EFFECT__SAMPLER__TYPE__SAMPLER_2D:
            default:
                desc.image_type = SG_IMAGETYPE_2D;
                break;
            case FX9__EFFECT__SAMPLER__TYPE__SAMPLER_VOLUME:
                desc.image_type = SG_IMAGETYPE_3D;
                break;
            case FX9__EFFECT__SAMPLER__TYPE__SAMPLER_CUBE:
                desc.image_type = SG_IMAGETYPE_CUBE;
                break;
            }
        }
    }
}

void
PrivateEffectUtils::retrieveShaderSamplers(const Fx9__Effect__Shader *shader, sg_shader_stage stage,
    sg_shader_image_desc *images, ImageDescriptionMap &textures, SamplerRegisterIndexMap &registers,
    PassSamplerDescriptions &samplers)
{
    setImageTypesFromSampler(shader, images);
    for (size_t i = 0; i < shader->n_samplers; ++i) {
        const Fx9__Effect__Sampler *sampler = shader->samplers[i];
        const nanoem_u32_t slot = sampler->index;
        const String name(sampler->texture_name);
        if (!name.empty() && slot < SG_MAX_SHADERSTAGE_IMAGES) {
            registerImageSampler<Fx9__Effect__Sampler, Fx9__Effect__SamplerState>(
                sampler, stage, slot, images[slot], name, textures, registers, samplers);
        }
    }
}

void
PrivateEffectUtils::fillShaderImageDescriptions(const char *prefix, sg_shader_image_desc *desc, StringList &names)
{
    bool found = false;
    names.reserve(SG_MAX_SHADERSTAGE_IMAGES);
    for (int i = SG_MAX_SHADERSTAGE_IMAGES - 1; i >= 0; i--) {
        sg_shader_image_desc &id = desc[i];
        if (found && id.image_type == _SG_IMAGETYPE_DEFAULT) {
            String name;
            StringUtils::format(name, "%s_%d", prefix, i);
            names.push_back(name);
            id.name = names.back().c_str();
            id.image_type = SG_IMAGETYPE_2D;
        }
        else if (id.image_type != _SG_IMAGETYPE_DEFAULT) {
            found = true;
        }
    }
}

void
PrivateEffectUtils::parseSubsetString(char *ptr, int numMaterials, Effect::MaterialIndexSet &output)
{
    if (char *q = StringUtils::indexOf(ptr, '-')) {
        *q = '\0';
        q += 1;
        char *startPtr, *endPtr;
        int numMaterialsMinusOne = numMaterials - 1, startMaterialIndex = StringUtils::parseInteger(ptr, &startPtr),
            endMaterialIndex = StringUtils::parseInteger(q, &endPtr);
        if (startMaterialIndex < numMaterials && q == endPtr) {
            endMaterialIndex = numMaterialsMinusOne;
        }
        startMaterialIndex = glm::clamp(startMaterialIndex, 0, numMaterialsMinusOne);
        endMaterialIndex = glm::clamp(endMaterialIndex, 0, numMaterialsMinusOne);
        if (endMaterialIndex > 0 && startMaterialIndex > endMaterialIndex) {
            int tmp = endMaterialIndex;
            endMaterialIndex = startMaterialIndex;
            startMaterialIndex = tmp;
        }
        for (int i = startMaterialIndex; i <= endMaterialIndex; i++) {
            output.insert(i);
        }
    }
    else {
        char *p = nullptr;
        int materialIndex = StringUtils::parseInteger(ptr, &p);
        if (p != ptr && materialIndex >= 0 && materialIndex < numMaterials) {
            output.insert(materialIndex);
        }
    }
}

bool
PrivateEffectUtils::hasShaderSource(const sg_shader_desc &desc) NANOEM_DECL_NOEXCEPT
{
    return (desc.vs.source && desc.fs.source) || (desc.vs.bytecode.size > 0 && desc.fs.bytecode.size > 0);
}

bool
PrivateEffectUtils::isUnusedEmptyPass(const Fx9__Effect__Pass *pass, const AnnotationMap &annotations)
{
    // Some MME post-processes declare a geometry placeholder after the scripted buffer passes.
    // An implicit technique executes every pass, so only skip proven unused, stateless placeholders.
    if (pass->implementation_case != FX9__EFFECT__PASS__IMPLEMENTATION__NOT_SET || pass->n_render_states ||
        !pass->vertex_shader || pass->vertex_shader->body_case != FX9__EFFECT__SHADER__BODY__NOT_SET ||
        !pass->pixel_shader || pass->pixel_shader->body_case != FX9__EFFECT__SHADER__BODY__NOT_SET) {
        return false;
    }
    ScriptCommandMap commands;
    Effect::parseScript(annotations.stringAnnotation(kScriptKeyLiteral, String()), commands);
    bool executesAnotherPass = false;
    for (const auto &command : commands) {
        if (command.first == kScriptCommandTypeExecutePass) {
            if (command.second.empty() || StringUtils::equalsIgnoreCase(command.second.c_str(), pass->name)) {
                return false;
            }
            executesAnotherPass = true;
        }
    }
    return executesAnotherPass;
}

Vector3
PrivateEffectUtils::angle(const Accessory *accessory)
{
    if (accessory->project()->resolveBone(accessory->outsideParent())) {
        return glm::eulerAngles(glm::quat_cast(accessory->fullWorldTransform()));
    }
    else {
        return accessory->orientation();
    }
}

} /* namespace anonymous */
namespace dx9ms {

/* DX9MS */
void createShader(const Fx9__Effect__Dx9ms__Shader *shaderPtr, sg_shader_desc &desc, String &newShaderCode,
    StringMap &shaderOutputVariables);
void createHLSLShader(const Fx9__Effect__Dx9ms__Shader *shaderPtr, sg_shader_desc &desc, String &newShaderCode,
    StringMap &shaderOutputVariables);
void retrieveShaderSymbols(const Fx9__Effect__Dx9ms__Shader *shaderPtr, RegisterIndexMap &registerIndices,
    UniformBufferOffsetMap &uniformBufferOffsetMap);
void parsePreshader(const Fx9__Effect__Dx9ms__Shader *shaderPtr, Preshader &preshader, GlobalUniform::Buffer &buffer,
    RegisterIndexMap &registerIndices);

} /* namespace dx9ms */
} /* namespace effect */

using namespace nanoem::effect;

const String Effect::kPassTypeObject = String("object");
const String Effect::kPassTypeObjectSelfShadow = String("object_ss");
const String Effect::kPassTypeShadow = String("shadow");
const String Effect::kPassTypeEdge = String("edge");
const String Effect::kPassTypeZplot = String("zplot");
const String Effect::kOffscreenOwnerNameMain = String("Main");
const char *const Effect::kSourceFileExtension = "fx";
const char *const Effect::kBinaryFileExtension = "fxn";
const ScriptIndex ScriptIndex::kInvalid = ScriptIndex(SIZE_MAX, SIZE_MAX);

void
Effect::initializeD3DCompiler()
{
#if BX_PLATFORM_WINDOWS
    if (!g_D3DCompilerDll) {
        static const char *kD3DCompilerDllCandidates[] = { "D3DCompiler_47.dll", "D3DCompiler_46.dll" };
        for (size_t i = 0; i < BX_COUNTOF(kD3DCompilerDllCandidates); i++) {
            if (void *handle = bx::dlopen(kD3DCompilerDllCandidates[i])) {
                g_D3DCompilerDll = handle;
                g_D3DCompile = reinterpret_cast<pfn_D3DCompile>(bx::dlsym(handle, "D3DCompile"));
                break;
            }
        }
    }
#endif /* BX_PLATFORM_WINDOWS */
}

void
Effect::terminateD3DCompiler()
{
#if BX_PLATFORM_WINDOWS
    if (g_D3DCompilerDll) {
        bx::dlclose(g_D3DCompilerDll);
        g_D3DCompile = nullptr;
        g_D3DCompilerDll = nullptr;
    }
#endif /* BX_PLATFORM_WINDOWS */
}

StringList
Effect::loadableExtensions()
{
    static const String kLoadableEffectExtensions[] = { String("fx"), String("fxsub"), String() };
    return StringList(
        &kLoadableEffectExtensions[0], &kLoadableEffectExtensions[BX_COUNTOF(kLoadableEffectExtensions) - 1]);
}

StringSet
Effect::loadableExtensionsSet()
{
    return ListUtils::toSetFromList<String>(loadableExtensions());
}

bool
Effect::isLoadableExtension(const String &extension)
{
    return FileUtils::isLoadableExtension(extension, loadableExtensionsSet());
}

bool
Effect::isLoadableExtension(const URI &fileURI)
{
    return isLoadableExtension(fileURI.pathExtension());
}

String
Effect::resolveFilePath(const char *filePath, const char *extension)
{
    String s;
    bx::StringView view(bx::strFindBlock(filePath, '[', ']'));
    if (!view.isEmpty()) {
        const char *lastDirectory = strrchr(filePath, '/');
        if (lastDirectory) {
            s.append(filePath, lastDirectory + 1);
        }
        s.append(view.getTerm() + 1, view.getTerm() + view.getLength());
        s.append(".");
        s.append(extension);
    }
    else if (const char *p = strrchr(filePath, '.')) {
        s.append(filePath, p);
        s.append(".");
        s.append(extension);
    }
    return s;
}

URI
Effect::resolveURI(const URI &fileURI, const char *extension)
{
    if (Project::isArchiveURI(fileURI)) {
        return URI::createFromFilePath(
            fileURI.absolutePath(), resolveFilePath(fileURI.fragmentConstString(), extension));
    }
    else {
        return URI::createFromFilePath(resolveFilePath(fileURI.absolutePathConstString(), extension));
    }
}

URI
Effect::resolveSourceURI(IFileManager *fileManager, const URI &baseURI)
{
    URI fileURI;
    if (plugin::EffectPlugin *plugin = fileManager->sharedEffectPlugin()) {
        PluginFactory::EffectPluginProxy proxy(plugin);
        const StringList &extensionsList = proxy.availableExtensions();
        for (StringList::const_iterator it = extensionsList.begin(), end = extensionsList.end(); it != end; ++it) {
            String sourceEffectPath(baseURI.absolutePathByDeletingPathExtension());
            sourceEffectPath.append(".");
            sourceEffectPath.append(it->c_str());
            if (FileUtils::exists(sourceEffectPath.c_str())) {
                fileURI = URI::createFromFilePath(sourceEffectPath);
                break;
            }
        }
    }
    return fileURI;
}

bool
Effect::compileFromSource(
    const URI &fileURI, IFileManager *fileManager, bool mipmap, ByteArray &output, Progress &progress, Error &error)
{
    bool succeeded = false;
    if (plugin::EffectPlugin *plugin = fileManager->sharedEffectPlugin()) {
        PluginFactory::EffectPluginProxy proxy(plugin);
        proxy.setMipmapEnabled(mipmap, error);
        char text[Inline::kLongNameStackBufferSize];
        StringUtils::format(text, sizeof(text), "Compiling Effect %s", fileURI.lastPathComponent().c_str());
        progress.setText(text);
        succeeded = proxy.compile(fileURI, output);
        if (!succeeded) {
            error = proxy.error();
        }
    }
    return succeeded;
}

bool
Effect::isScriptClassObject(ScriptClassType value) NANOEM_DECL_NOEXCEPT
{
    return value == IEffect::kScriptClassTypeObject || value == IEffect::kScriptClassTypeSceneObject;
}

void
Effect::parseScript(const String &script, effect::ScriptCommandMap &output)
{
    int clearColorScriptIndex, clearDepthScriptIndex;
    bool hasScriptExternal;
    parseScript(script, output, clearColorScriptIndex, clearDepthScriptIndex, hasScriptExternal);
}

void
Effect::parseScript(const String &script, ScriptCommandMap &output, int &clearColorScriptIndex,
    int &clearDepthScriptIndex, bool &hasScriptExternal)
{
    hasScriptExternal = false;
    clearColorScriptIndex = clearDepthScriptIndex = -1;
    if (!script.empty()) {
        MutableString newScriptString;
        String terminated(script);
        terminated.append(";");
        StringUtils::copyString(terminated, newScriptString);
        char *ptr = newScriptString.data();
        ViewportClearState pending;
        while (char *p = StringUtils::indexOf(ptr, ';')) {
            *p = '\0';
            if (char *q = StringUtils::indexOf(ptr, '=')) {
                *q = '\0';
                q += 1;
                const String keyString(StringUtils::skipWhiteSpaces(ptr)), value(StringUtils::skipWhiteSpaces(q));
                const char *key = keyString.c_str();
                if (StringUtils::equals(key, kScriptRenderColorTargetValueLiteral) ||
                    StringUtils::equals(key, kScriptRenderColorTarget0ValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeSetRenderColorTarget0, value));
                    pending.selectPrimary(value);
                }
                else if (StringUtils::equals(key, kScriptRenderColorTarget1ValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeSetRenderColorTarget1, value));
                }
                else if (StringUtils::equals(key, kScriptRenderColorTarget2ValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeSetRenderColorTarget2, value));
                }
                else if (StringUtils::equals(key, kScriptRenderColorTarget3ValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeSetRenderColorTarget3, value));
                }
                else if (StringUtils::equals(key, kScriptRenderDepthStencilValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeSetRenderDepthStencilTarget, value));
                }
                else if (StringUtils::equals(key, kScriptClearSetColorValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeClearSetColor, value));
                }
                else if (StringUtils::equals(key, kScriptClearSetDepthValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeClearSetDepth, value));
                }
                else if (StringUtils::equals(key, kScriptClearValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeClear, value));
                    pending.recordClear(value);
                }
                else if (StringUtils::equals(key, kScriptScriptExternalValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeSetScriptExternal, value));
                    hasScriptExternal = true;
                }
                else if (StringUtils::equals(key, kScriptPassValueLiteral)) {
                    if (pending.m_color) {
                        clearColorScriptIndex = Inline::saturateInt32(output.size());
                    }
                    if (pending.m_depth) {
                        clearDepthScriptIndex = Inline::saturateInt32(output.size());
                    }
                    pending = ViewportClearState();
                    output.push_back(tinystl::make_pair(kScriptCommandTypeExecutePass, value));
                }
                else if (StringUtils::equals(key, kScriptLoopByCountValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypePushLoopCounter, value));
                }
                else if (StringUtils::equals(key, kScriptLoopGetIndexValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeGetLoopIndex, value));
                }
                else if (StringUtils::equals(key, kScriptLoopEndValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypePopLoopCounter, String()));
                }
                else if (StringUtils::equals(key, kScriptDrawValueLiteral)) {
                    output.push_back(tinystl::make_pair(kScriptCommandTypeDraw, value));
                }
            }
            ptr = p + 1;
        }
    }
}

void
Effect::parseSubset(const String &script, nanoem_rsize_t numMaterials, MaterialIndexSet &output)
{
    if (!script.empty()) {
        MutableString newScriptString;
        StringUtils::copyString(script, newScriptString);
        char *ptr = newScriptString.data();
        int saturatedNumMaterials = Inline::saturateInt32(numMaterials);
        while (char *p = StringUtils::indexOf(ptr, ',')) {
            *p = '\0';
            PrivateEffectUtils::parseSubsetString(ptr, saturatedNumMaterials, output);
            ptr = p + 1;
        }
        PrivateEffectUtils::parseSubsetString(ptr, saturatedNumMaterials, output);
    }
}

const char *
Effect::toString(ParameterType type) NANOEM_DECL_NOEXCEPT
{
    static const char *const kTypeString[] = { "Unknown", "Void", "String", "Texture", "Texture1D", "Texture2D",
        "Texture3D", "TextureCube", "Sampler", "Sampler1D", "Sampler2D", "Sampler3D", "SamplerCube", "Bool", "Bool2",
        "Bool3", "Bool4", "Bool2x1", "Bool2x2", "Bool2x3", "Bool2x4", "Bool3x1", "Bool3x2", "Bool3x3", "Bool3x4",
        "Bool4x1", "Bool4x2", "Bool4x3", "Bool4x4", "Int", "Int2", "Int3", "Int4", "Int2x1", "Int2x2", "Int2x3",
        "Int2x4", "Int3x1", "Int3x2", "Int3x3", "Int3x4", "Int4x1", "Int4x2", "Int4x3", "Int4x4", "Float", "Float2",
        "Float3", "Float4", "Float2x1", "Float2x2", "Float2x3", "Float2x4", "Float3x1", "Float3x2", "Float3x3",
        "Float3x4", "Float4x1", "Float4x2", "Float4x3", "Float4x4" };
    const char *result = kTypeString[0];
    if (type >= kParameterTypeUnknown && type < kParameterTypeMaxEnum) {
        result = kTypeString[type];
    }
    return result;
}

Effect::Effect(Project *project, GlobalUniform *globalUniformPtr, AccessoryProgramBundle *accessoryProgramBundlePtr,
    ModelProgramBundle *modelProgramBundlePtr)
    : m_project(project)
    , m_globalUniformPtr(globalUniformPtr)
    , m_logger(nullptr)
    , m_fallbackAccessoryProgramBundle(nullptr)
    , m_fallbackModelProgramBundle(nullptr)
    , m_scriptOutput(kScriptOutputColorValueLiteral)
    , m_scriptClass(kScriptClassTypeSceneObject)
    , m_scriptOrder(kScriptOrderTypeStandard)
    , m_userData(nullptr, nullptr)
    , m_implicitDepth(String("@nanoem/EffectDepth"))
    , m_clearColor(Vector4(0xff))
    , m_clearDepth(1.0f)
    , m_enabled(false, false)
    , m_enablePassUniformBufferInspection(false)
    , m_initializeGlobal(false)
    , m_hasScriptExternal(false)
    , m_needsBehaviorCompatibility(false)
{
    nanoem_assert(m_project, "must NOT be nullptr");
    nanoem_assert(m_globalUniformPtr, "must NOT be nullptr");
    Inline::clearZeroMemory(m_currentRenderTargetPassDescription);
    Inline::clearZeroMemory(m_currentNamedPrimaryRenderTargetColorImageDescription.second);
    Inline::clearZeroMemory(m_currentNamedDepthStencilImageDescription.second);
    m_fallbackAccessoryProgramBundle = accessoryProgramBundlePtr;
    m_fallbackModelProgramBundle = modelProgramBundlePtr;
    m_firstImageHandle = project->sharedFallbackImage();
    m_logger = nanoem_new(Logger(this));
    addSemanticParameterHandler("WORLD", &handleWorldMatrixSemantic);
    addSemanticParameterHandler("VIEW", &handleViewMatrixSemantic);
    addSemanticParameterHandler("PROJECTION", &handleProjectMatrixSemantic);
    addSemanticParameterHandler("WORLDVIEW", &handleWorldViewMatrixSemantic);
    addSemanticParameterHandler("VIEWPROJECTION", &handleViewProjectMatrixSemantic);
    addSemanticParameterHandler("WORLDVIEWPROJECTION", &handleWorldViewProjectionMatrixSemantic);
    addSemanticParameterHandler("WORLDINVERSE", &handleWorldMatrixSemanticInverse);
    addSemanticParameterHandler("VIEWINVERSE", &handleViewMatrixSemanticInverse);
    addSemanticParameterHandler("PROJECTIONINVERSE", &handleProjectMatrixSemanticInverse);
    addSemanticParameterHandler("WORLDVIEWINVERSE", &handleWorldViewMatrixSemanticInverse);
    addSemanticParameterHandler("VIEWPROJECTIONINVERSE", &handleViewProjectMatrixSemanticInverse);
    addSemanticParameterHandler("WORLDVIEWPROJECTIONINVERSE", &handleWorldViewProjectionMatrixSemanticInverse);
    addSemanticParameterHandler("WORLDTRANSPOSE", &handleWorldMatrixSemanticTranspose);
    addSemanticParameterHandler("VIEWTRANSPOSE", &handleViewMatrixSemanticTranspose);
    addSemanticParameterHandler("PROJECTIONTRANSPOSE", &handleProjectMatrixSemanticTranspose);
    addSemanticParameterHandler("WORLDVIEWTRANSPOSE", &handleWorldViewMatrixSemanticTranspose);
    addSemanticParameterHandler("VIEWPROJECTIONTRANSPOSE", &handleViewProjectMatrixSemanticTranspose);
    addSemanticParameterHandler("WORLDVIEWPROJECTIONTRANSPOSE", &handleWorldViewProjectionMatrixSemanticTranspose);
    addSemanticParameterHandler("WORLDINVERSETRANSPOSE", &handleWorldMatrixSemanticInverseTranspose);
    addSemanticParameterHandler("VIEWINVERSETRANSPOSE", &handleViewMatrixSemanticInverseTranspose);
    addSemanticParameterHandler("PROJECTIONINVERSETRANSPOSE", &handleProjectMatrixSemanticInverseTranspose);
    addSemanticParameterHandler("WORLDVIEWINVERSETRANSPOSE", &handleWorldViewMatrixSemanticInverseTranspose);
    addSemanticParameterHandler("VIEWPROJECTIONINVERSETRANSPOSE", &handleViewProjectMatrixSemanticInverseTranspose);
    addSemanticParameterHandler(
        "WORLDVIEWPROJECTIONINVERSETRANSPOSE", &handleWorldViewProjectionMatrixSemanticInverseTranspose);
    addSemanticParameterHandler("DIFFUSE", &handleDiffuseSemantic);
    addSemanticParameterHandler("AMBIENT", &handleAmbientSemantic);
    addSemanticParameterHandler("EMISSIVE", &handleEmissiveSemantic);
    addSemanticParameterHandler("SPECULAR", &handleSpecularSemantic);
    addSemanticParameterHandler("SPECULARPOWER", &handleSpecularPowerSemantic);
    addSemanticParameterHandler("TOONCOLOR", &handleToonColorSemantic);
    addSemanticParameterHandler("EDGECOLOR", &handleEdgeColorSemantic);
    addSemanticParameterHandler("GROUNDSHADOWCOLOR", &handleGroundShadowColorSemantic);
    addSemanticParameterHandler("POSITION", &handlePositionSemantic);
    addSemanticParameterHandler("DIRECTION", &handleDirectionSemantic);
    addSemanticParameterHandler("MATERIALTEXTURE", &handleMaterialTextureSemantic);
    addSemanticParameterHandler("MATERIALSPHEREMAP", &handleMaterailSphereMapSemantic);
    addSemanticParameterHandler("MATERIALTOONTEXTURE", &handleMaterialToonTextureSemantic);
    addSemanticParameterHandler("ADDINGTEXTURE", &handleAddingTextureSemantic);
    addSemanticParameterHandler("MULTIPLYINGTEXTURE", &handleMultiplyingTextureSemantic);
    addSemanticParameterHandler("ADDINGSPHERETEXTURE", &handleAddingSphereTextureSemantic);
    addSemanticParameterHandler("MULTIPLYINGSPHERETEXTURE", &handleMultiplyingSphereTextureSemantic);
    addSemanticParameterHandler("VIEWPORTPIXELSIZE", &handleViewportPixelSizeSemantic);
    addSemanticParameterHandler("TIME", &handleTimeSemantic);
    addSemanticParameterHandler("ELAPSEDTIME", &handleElapsedTimeSemantic);
    addSemanticParameterHandler("MOUSEPOSITION", &handleMousePositionSemantic);
    addSemanticParameterHandler("LEFTMOUSEDOWN", &handleLeftMouseDownSemantic);
    addSemanticParameterHandler("MIDDLEMOUSEDOWN", &handleMiddleMouseDownSemantic);
    addSemanticParameterHandler("RIGHTMOUSEDOWN", &handleRightMouseDownSemantic);
    addSemanticParameterHandler("CONTROLOBJECT", &handleControlObjectSemantic);
    addSemanticParameterHandler("RENDERCOLORTARGET", &handleRenderColorTargetSemantic);
    addSemanticParameterHandler("RENDERDEPTHSTENCILTARGET", &handleRenderDepthStencilTargetSemantic);
    addSemanticParameterHandler("ANIMATEDTEXTURE", &handleAnimatedTextureSemantic);
    addSemanticParameterHandler("OFFSCREENRENDERTARGET", &handleOffscreenRenderTargetSemantic);
    addSemanticParameterHandler("TEXTUREVALUE", &handleTextureValueSemantic);
    addSemanticParameterHandler("STANDARDSGLOBAL", &handleStandardsGlobalSemantic);
    addImageFormat("DXT1", SG_PIXELFORMAT_BC1_RGBA);
    addImageFormat("DXT3", SG_PIXELFORMAT_BC2_RGBA);
    addImageFormat("DXT5", SG_PIXELFORMAT_BC3_RGBA);
    addImageFormat("A1", SG_PIXELFORMAT_R8);
    addImageFormat("A8", SG_PIXELFORMAT_R8);
    addImageFormat("L8", SG_PIXELFORMAT_R8);
    addImageFormat("L16", SG_PIXELFORMAT_R16);
    addImageFormat("R16F", SG_PIXELFORMAT_R16F);
    addImageFormat("R32F", SG_PIXELFORMAT_R32F);
    addImageFormat("A8L8", SG_PIXELFORMAT_RG8);
    addImageFormat("G16R16", SG_PIXELFORMAT_RG16);
    addImageFormat("G16R16F", SG_PIXELFORMAT_RG16F);
    addImageFormat("G32R32F", SG_PIXELFORMAT_RG32F);
    addImageFormat("X8R8G8B8", SG_PIXELFORMAT_RGBA8);
    addImageFormat("X8B8G8R8", SG_PIXELFORMAT_RGBA8);
    addImageFormat("A8R8G8B8", SG_PIXELFORMAT_RGBA8);
    addImageFormat("A8B8G8R8", SG_PIXELFORMAT_RGBA8);
    addImageFormat("A16R16G16B16", SG_PIXELFORMAT_RGBA16);
    addImageFormat("A16B16G16R16", SG_PIXELFORMAT_RGBA16);
    addImageFormat("A16R16G16B16F", SG_PIXELFORMAT_RGBA16F);
    addImageFormat("A16B16G16R16F", SG_PIXELFORMAT_RGBA16F);
    addImageFormat("A32R32G32B32F", SG_PIXELFORMAT_RGBA32F);
    addImageFormat("A32B32G32R32F", SG_PIXELFORMAT_RGBA32F);
    addImageFormat("R5G6B5", SG_PIXELFORMAT_RGBA8);
    addImageFormat("A4R4G4B4", SG_PIXELFORMAT_RGBA8);
    addImageFormat("A1R5G5B5", SG_PIXELFORMAT_RGBA8);
    addImageFormat("A2B10G10R10", SG_PIXELFORMAT_RGB10A2);
    addImageFormat("D16", SG_PIXELFORMAT_DEPTH);
    addImageFormat("D24X8", SG_PIXELFORMAT_DEPTH);
    addImageFormat("D24S8", SG_PIXELFORMAT_DEPTH_STENCIL);
    addImageFormat("D32", SG_PIXELFORMAT_DEPTH);
    addImageFormat("DF16", SG_PIXELFORMAT_DEPTH);
    addImageFormat("DF24", SG_PIXELFORMAT_DEPTH);
    addImageFormat("D32F_LOCKABLE", SG_PIXELFORMAT_DEPTH);
    addImageFormat("S8_LOCKABLE", SG_PIXELFORMAT_DEPTH_STENCIL);
}

Effect::~Effect() NANOEM_DECL_NOEXCEPT
{
    PassList passes;
    for (TechniqueList::iterator it = m_allTechniques.begin(), end = m_allTechniques.end(); it != end; ++it) {
        Technique *technique = *it;
        technique->getAllPasses(passes);
        for (PassList::iterator it2 = passes.begin(), end2 = passes.end(); it2 != end2; ++it2) {
            Pass *pass = *it2;
            nanoem_delete(pass);
        }
        nanoem_delete(technique);
    }
    m_techniqueByPassTypes.clear();
    m_allTechniques.clear();
    for (RenderTargetNormalizerList::iterator it = m_normalizers.begin(), end = m_normalizers.end(); it != end; ++it) {
        nanoem_delete(*it);
    }
    m_normalizers.clear();
    nanoem_delete_safe(m_logger);
    m_semanticParameterHandlers.clear();
    m_imageFormats.clear();
    m_fallbackAccessoryProgramBundle = nullptr;
    m_fallbackModelProgramBundle = nullptr;
    m_globalUniformPtr = nullptr;
    m_project = nullptr;
}

ITechnique *
Effect::findTechnique(const String &passType, const nanodxm_material_t *materialPtr, nanoem_rsize_t materialIndex,
    nanoem_rsize_t numMaterials, Accessory *accessory)
{
    nanoem_parameter_assert(materialPtr, "must not be nullptr");
    nanoem_parameter_assert(accessory, "must not be nullptr");
    ITechnique *foundTechnique = nullptr;
    if (isEnabled()) {
        const bool canFindTechnique = !(materialIndex > 0 && hasScriptExternal());
        if (canFindTechnique) {
            const String candidateTypes[] = { passType,
                passType == kPassTypeObjectSelfShadow ? kPassTypeObject : String(), String() };
            for (size_t i = 0; i < BX_COUNTOF(candidateTypes); i++) {
                foundTechnique =
                    internalFindTechnique(candidateTypes[i], numMaterials, materialIndex, materialPtr, accessory);
                if (foundTechnique) {
                    break;
                }
            }
            if (!foundTechnique && passType == kPassTypeShadow) {
                // Projecting the raw mesh of a particle effect casts shadows of its untransformed quads.
                // Check the color technique used with ground shadows enabled, without binding its pipeline.
                const effect::Technique *object = matchAccessoryTechnique(
                    kPassTypeObjectSelfShadow, numMaterials, materialIndex, materialPtr, accessory);
                if (!object) {
                    object =
                        matchAccessoryTechnique(kPassTypeObject, numMaterials, materialIndex, materialPtr, accessory);
                }
                if (object && object->isBlendedWithoutDepthWrite()) {
                    return nullptr;
                }
            }
            if (!foundTechnique) {
                foundTechnique = m_fallbackAccessoryProgramBundle->findTechnique(
                    passType, materialPtr, materialIndex, numMaterials, accessory);
            }
        }
    }
    else {
        foundTechnique = m_fallbackAccessoryProgramBundle->findTechnique(
            passType, materialPtr, materialIndex, numMaterials, accessory);
    }
    return foundTechnique;
}

ITechnique *
Effect::findTechnique(const String &passType, const nanoem_model_material_t *materialPtr, nanoem_rsize_t materialIndex,
    nanoem_rsize_t numMaterials, Model *model)
{
    nanoem_parameter_assert(materialPtr, "must not be nullptr");
    nanoem_parameter_assert(model, "must not be nullptr");
    ITechnique *foundTechnique = nullptr;
    if (isEnabled()) {
        const model::Material *material = model::Material::cast(materialPtr);
        const bool canFindTechnique = material && material->isVisible() && !(materialIndex > 0 && hasScriptExternal());
        if (canFindTechnique) {
            const String candidateTypes[] = { passType,
                passType == kPassTypeObjectSelfShadow ? kPassTypeObject : String(), String() };
            for (size_t i = 0; i < BX_COUNTOF(candidateTypes); i++) {
                foundTechnique = internalFindTechnique(candidateTypes[i], numMaterials, materialPtr);
                if (foundTechnique) {
                    break;
                }
            }
            if (!foundTechnique && !m_project->isOffscreenRenderPassActive()) {
                foundTechnique = m_fallbackModelProgramBundle->findTechnique(
                    passType, materialPtr, materialIndex, numMaterials, model);
            }
        }
    }
    else {
        foundTechnique =
            m_fallbackModelProgramBundle->findTechnique(passType, materialPtr, materialIndex, numMaterials, model);
    }
    return foundTechnique;
}

void
Effect::createImageResource(const void *ptr, size_t size, const ImageResourceParameter &parameter)
{
    Error error;
    bool registered = false;
    if (ImageLoader::validateImageSize(parameter.m_desc, parameter.m_name.c_str(), error)) {
        char label[Inline::kMarkerStringLength];
        sg_image_desc imageDescription(parameter.m_desc);
        imageDescription.max_anisotropy = m_project->maxAnisotropyValue();
        imageDescription.data.subimage[0][0].ptr = ptr;
        imageDescription.data.subimage[0][0].size = size;
        ByteArray mipmaps[SG_MAX_MIPMAPS];
        TextureUtils::generateMipmaps(imageDescription, mipmaps);
        if (imageDescription.num_mipmaps == 1) {
            RenderState::normalizeMinFilter(imageDescription.min_filter);
        }
        if (Inline::isDebugLabelEnabled()) {
            StringUtils::format(label, sizeof(label), "Effects/%s/%s", nameConstString(), parameter.m_filename.c_str());
            imageDescription.label = label;
        }
        sg_image image = sg::make_image(&imageDescription);
        nanoem_assert(sg::query_image_state(image) == SG_RESOURCESTATE_VALID, "image must be valid");
        if (sg::query_image_state(image) == SG_RESOURCESTATE_VALID) {
            ImageResourceParameter resource(parameter);
            resource.m_desc.num_mipmaps = imageDescription.num_mipmaps;
            resource.m_desc.min_filter = imageDescription.min_filter;
            registerImageResource(image, resource);
            registered = true;
        }
        else if (sg::is_valid(image)) {
            sg::destroy_image(image);
        }
    }
    if (!registered) {
        m_logger->log("Image \"%s\" of \"%s\" in \"%s\" cannot be created: %s", parameter.m_name.c_str(),
            parameter.m_fileURI.absolutePathConstString(), nameConstString(), error.reasonConstString());
    }
}

void
Effect::setAllParameterObjects(const nanoem_motion_effect_parameter_t *const *parameters, nanoem_rsize_t numParameters)
{
    nanoem_unicode_string_factory_t *factory = m_project->unicodeStringFactory();
    String name;
    for (nanoem_rsize_t i = 0; i < numParameters; i++) {
        const nanoem_motion_effect_parameter_t *parameter = parameters[i];
        StringUtils::getUtf8String(nanoemMotionEffectParameterGetName(parameter), factory, name);
        switch (nanoemMotionEffectParameterGetType(parameter)) {
        case NANOEM_MOTION_EFFECT_PARAMETER_TYPE_BOOL: {
            int value = *static_cast<const int *>(nanoemMotionEffectParameterGetValue(parameter));
            BoolParameterUniformMap::iterator it = m_boolParameterUniforms.find(name);
            if (it != m_boolParameterUniforms.end()) {
                it->second.m_values[0] = Vector4(value);
            }
            break;
        }
        case NANOEM_MOTION_EFFECT_PARAMETER_TYPE_INT: {
            int value = *static_cast<const int *>(nanoemMotionEffectParameterGetValue(parameter));
            IntParameterUniformMap::iterator it = m_intParameterUniforms.find(name);
            if (it != m_intParameterUniforms.end()) {
                it->second.m_values[0] = Vector4(value);
            }
            break;
        }
        case NANOEM_MOTION_EFFECT_PARAMETER_TYPE_FLOAT: {
            nanoem_f32_t value = *static_cast<const nanoem_f32_t *>(nanoemMotionEffectParameterGetValue(parameter));
            FloatParameterUniformMap::iterator it = m_floatParameterUniforms.find(name);
            if (it != m_floatParameterUniforms.end()) {
                it->second.m_values[0] = Vector4(value);
            }
            break;
        }
        case NANOEM_MOTION_EFFECT_PARAMETER_TYPE_VECTOR4: {
            const Vector4 value(
                glm::make_vec4(static_cast<const nanoem_f32_t *>(nanoemMotionEffectParameterGetValue(parameter))));
            VectorParameterUniformMap::iterator it = m_vectorParameterUniforms.find(name);
            if (it != m_vectorParameterUniforms.end()) {
                it->second.m_values[0] = value;
            }
            break;
        }
        default:
            break;
        }
    }
}

void
Effect::setAllParameterObjects(const nanoem_motion_effect_parameter_t *const *fromParameters,
    nanoem_rsize_t numFromParameters, const nanoem_motion_effect_parameter_t *const *toParameters,
    nanoem_rsize_t numToParameters, nanoem_f32_t coefficient)
{
    /* FIXME: implement this */
    BX_UNUSED_5(fromParameters, numFromParameters, toParameters, numToParameters, coefficient);
}

Effect::ImageResourceList
Effect::allImageResources() const
{
    return m_imageResources;
}

IEffect::ScriptClassType
Effect::scriptClass() const NANOEM_DECL_NOEXCEPT
{
    return m_scriptClass;
}

IEffect::ScriptOrderType
Effect::scriptOrder() const NANOEM_DECL_NOEXCEPT
{
    return m_scriptOrder;
}

bool
Effect::hasScriptExternal() const NANOEM_DECL_NOEXCEPT
{
    return m_hasScriptExternal;
}

bool
Effect::load(const nanoem_u8_t *data, size_t size, Progress &progress, Error &error)
{
    SG_PUSH_GROUPF("Effect::load(name=%s)", nameConstString());
    nanoem_parameter_assert(data, "must not be nullptr");
    bool succeeded = false;
    if (Fx9__Effect__Effect *effect = fx9__effect__effect__unpack(g_protobufc_allocator, size, data)) {
        PassList passes;
        bool compiledOutputState = false;
        for (size_t i = 0; i < effect->n_metadata; ++i) {
            const Fx9__Effect__Metadata *item = effect->metadata[i];
            if (StringUtils::equals(item->name, "pixelShaderOutputState") && StringUtils::equals(item->value, "1")) {
                compiledOutputState = true;
                break;
            }
        }
        const size_t numTechniques = effect->n_techniques;
        initializeD3DCompiler();
        for (size_t i = 0; i < numTechniques; i++) {
            const Fx9__Effect__Technique *techniquePtr = effect->techniques[i];
            const size_t numPasses = techniquePtr->n_passes;
            for (size_t j = 0; j < numPasses; j++) {
                const Fx9__Effect__Pass *passPtr = techniquePtr->passes[j];
                nanoem_rsize_t numVertexShaderImages = 0, numPixelShaderImages = 0;
                switch (passPtr->implementation_case) {
                case FX9__EFFECT__PASS__IMPLEMENTATION_IMPLEMENTATION_DX9MS: {
                    const Fx9__Effect__Dx9ms__Pass *dx9ms = passPtr->implementation_dx9ms;
                    PrivateEffectUtils::countRegisterSet(
                        dx9ms->vertex_shader, m_globalUniformPtr->m_vertexShaderBuffer);
                    PrivateEffectUtils::countRegisterSet(dx9ms->pixel_shader, m_globalUniformPtr->m_pixelShaderBuffer);
                    numVertexShaderImages = dx9ms->vertex_shader->n_samplers;
                    numPixelShaderImages = dx9ms->pixel_shader->n_samplers;
                    break;
                }
                case FX9__EFFECT__PASS__IMPLEMENTATION__NOT_SET:
                default:
                    PrivateEffectUtils::countRegisterSet(
                        passPtr->vertex_shader, m_globalUniformPtr->m_vertexShaderBuffer);
                    PrivateEffectUtils::countRegisterSet(
                        passPtr->pixel_shader, m_globalUniformPtr->m_pixelShaderBuffer);
                    numVertexShaderImages = passPtr->vertex_shader->n_samplers;
                    numPixelShaderImages = passPtr->pixel_shader->n_samplers;
                    break;
                }
                if (numVertexShaderImages > SG_MAX_SHADERSTAGE_IMAGES) {
                    char message[Error::kMaxReasonLength];
                    StringUtils::format(message, sizeof(message),
                        "Cannot compile the vertex shader in the pass \"%s\" due to exceed (%d < %jd) of samplers",
                        passPtr->name, SG_MAX_SHADERSTAGE_IMAGES, numVertexShaderImages);
                    error = Error(message, "Reduce used samplers in the pass", Error::kDomainTypeApplication);
                    i = numTechniques;
                    break;
                }
                else if (numPixelShaderImages > SG_MAX_SHADERSTAGE_IMAGES) {
                    char message[Error::kMaxReasonLength];
                    StringUtils::format(message, sizeof(message),
                        "Cannot compile the pixel shader in the pass \"%s\" due to exceed (%d < %jd) of samplers",
                        passPtr->name, SG_MAX_SHADERSTAGE_IMAGES, numPixelShaderImages);
                    error = Error(message, "Reduce used samplers in the pass", Error::kDomainTypeApplication);
                    i = numTechniques;
                    break;
                }
            }
        }
        if (!error.hasReason()) {
            nanoem_unicode_string_factory_t *factory = m_project->unicodeStringFactory();
            AnnotationMap techniqueAnnotations, passAnnotations;
            StringMap shaderOutputVariables;
            bool needsBehaviorCompatibility = false;
            for (size_t i = 0; i < numTechniques; i++) {
                const Fx9__Effect__Technique *techniquePtr = effect->techniques[i];
                PrivateEffectUtils::parseAnnotations(
                    techniquePtr->annotations, techniquePtr->n_annotations, factory, techniqueAnnotations);
                passes.clear();
                const size_t numPasses = techniquePtr->n_passes;
                for (size_t j = 0; j < numPasses; j++) {
                    const Fx9__Effect__Pass *passPtr = techniquePtr->passes[j];
                    if (PrivateEffectUtils::isUnusedEmptyPass(passPtr, techniqueAnnotations)) {
                        continue;
                    }
                    PreshaderPair preshaders;
                    String commonHeaderComment;
                    StringUtils::format(commonHeaderComment,
                        "/*\n"
                        " [shader]\n"
                        " effect = %s\n"
                        " technique = %s\n"
                        " pass = %s\n",
                        nameConstString(), techniquePtr->name, passPtr->name);
                    UniformBufferOffsetMap vertexShaderRegisterUniformBufferOffsetMap,
                        pixelShaderRegisterUniformBufferOffsetMap;
                    String vertexShaderCode, pixelShaderCode;
                    sg_shader_desc shaderDescription;
                    Inline::clearZeroMemory(shaderDescription);
                    GlobalUniform::Buffer &pb = m_globalUniformPtr->m_pixelShaderBuffer;
                    shaderDescription.fs.uniform_blocks[0].size = pb.size();
                    shaderDescription.fs.uniform_blocks[0].uniforms[0] = sg_shader_uniform_desc { "ps_uniforms_vec4",
                        SG_UNIFORMTYPE_FLOAT4, Inline::saturateInt32(pb.elementCount()) };
                    GlobalUniform::Buffer &vb = m_globalUniformPtr->m_vertexShaderBuffer;
                    shaderDescription.vs.uniform_blocks[0].size = vb.size();
                    shaderDescription.vs.uniform_blocks[0].uniforms[0] = sg_shader_uniform_desc { "vs_uniforms_vec4",
                        SG_UNIFORMTYPE_FLOAT4, Inline::saturateInt32(vb.elementCount()) };
                    PipelineDescriptor pd;
                    pd.m_body.depth.write_enabled = true;
                    PassRegisterIndexMap passRegisterIndices;
                    PassSamplerDescriptions samplers(sg::set_shader_sampler && sg::query_backend() == SG_BACKEND_D3D11);
                    char itemName[Inline::kLongNameStackBufferSize];
                    StringUtils::format(itemName, sizeof(itemName), "Effects/%s/%s/%s", nameConstString(),
                        techniquePtr->name, passPtr->name);
                    if (!progress.tryLoadingItem(itemName)) {
                        error = Error::cancelled();
                        break;
                    }
                    switch (passPtr->implementation_case) {
                    /* for old compatibility */
                    case FX9__EFFECT__PASS__IMPLEMENTATION_IMPLEMENTATION_DX9MS: {
                        const sg_backend backend = sg::query_backend();
                        if (backend == SG_BACKEND_GLCORE33 || backend == SG_BACKEND_D3D11) {
                            const Fx9__Effect__Dx9ms__Pass *dx9ms = passPtr->implementation_dx9ms;
                            shaderOutputVariables.clear();
                            const Fx9__Effect__Dx9ms__Shader *vertexShader = dx9ms->vertex_shader;
                            dx9ms::parsePreshader(vertexShader, preshaders.vertex,
                                m_globalUniformPtr->m_preshaderVertexShaderBuffer,
                                passRegisterIndices.m_vertexPreshader);
                            dx9ms::retrieveShaderSymbols(vertexShader, passRegisterIndices.m_vertexShader,
                                vertexShaderRegisterUniformBufferOffsetMap);
                            dx9ms::retrieveShaderSamplers(dx9ms, SG_SHADERSTAGE_VS, shaderDescription.vs.images,
                                m_imageDescriptions, passRegisterIndices.m_vertexShaderSamplers, samplers);
                            String vertexShaderHeaderComment(commonHeaderComment);
                            PrivateEffectUtils::appendShaderVariablesHeaderComment<Fx9__Effect__Dx9ms__Shader,
                                Fx9__Effect__Dx9ms__Symbol, Fx9__Effect__Dx9ms__Uniform, Fx9__Effect__Dx9ms__Attribute>(
                                vertexShader, preshaders.vertex, vertexShaderHeaderComment);
                            if (backend == SG_BACKEND_GLCORE33) {
                                vertexShaderCode.append("#version 150\n"
                                                        "#define highp\n"
                                                        "#define middlep\n"
                                                        "#define lowp\n"
                                                        "#define attribute in\n"
                                                        "#define varying out\n"
                                                        "#define texture2D(s, v) texture((s), (v))\n"
                                                        "#define vs_o0 gl_Position\n");
                            }
                            vertexShaderCode.append(vertexShaderHeaderComment.c_str());
                            if (backend == SG_BACKEND_D3D11) {
                                dx9ms::createHLSLShader(
                                    vertexShader, shaderDescription, vertexShaderCode, shaderOutputVariables);
                                compileHLSLShaderSource(FX9__EFFECT__SHADER__TYPE__ST_VERTEX, techniquePtr->name,
                                    passPtr->name, shaderDescription.vs, vertexShaderCode, error);
                            }
                            else {
                                dx9ms::createShader(
                                    vertexShader, shaderDescription, vertexShaderCode, shaderOutputVariables);
                            }
                            const Fx9__Effect__Dx9ms__Shader *pixelShader = dx9ms->pixel_shader;
                            dx9ms::parsePreshader(pixelShader, preshaders.pixel,
                                m_globalUniformPtr->m_preshaderPixelShaderBuffer, passRegisterIndices.m_pixelPreshader);
                            dx9ms::retrieveShaderSymbols(pixelShader, passRegisterIndices.m_pixelShader,
                                pixelShaderRegisterUniformBufferOffsetMap);
                            dx9ms::retrieveShaderSamplers(dx9ms, SG_SHADERSTAGE_FS, shaderDescription.fs.images,
                                m_imageDescriptions, passRegisterIndices.m_pixelShaderSamplers, samplers);
                            String pixelShaderHeaderComment(commonHeaderComment);
                            PrivateEffectUtils::appendShaderVariablesHeaderComment<Fx9__Effect__Dx9ms__Shader,
                                Fx9__Effect__Dx9ms__Symbol, Fx9__Effect__Dx9ms__Uniform, Fx9__Effect__Dx9ms__Attribute>(
                                pixelShader, preshaders.pixel, pixelShaderHeaderComment);
                            if (backend == SG_BACKEND_GLCORE33) {
                                pixelShaderCode.append("#version 150\n"
                                                       "#define highp\n"
                                                       "#define middlep\n"
                                                       "#define lowp\n"
                                                       "#define varying in\n"
                                                       "#define texture2D(s, v) texture((s), (v))\n"
                                                       "#define texture2DLod(s, v) texture((s), (v))\n"
                                                       "#define gl_FragColor o_color0\n"
                                                       "out vec4 o_color0;\n");
                            }
                            pixelShaderCode.append(pixelShaderHeaderComment.c_str());
                            if (backend == SG_BACKEND_D3D11) {
                                dx9ms::createHLSLShader(
                                    pixelShader, shaderDescription, pixelShaderCode, shaderOutputVariables);
                                compileHLSLShaderSource(FX9__EFFECT__SHADER__TYPE__ST_PIXEL, techniquePtr->name,
                                    passPtr->name, shaderDescription.fs, pixelShaderCode, error);
                            }
                            else {
                                dx9ms::createShader(
                                    pixelShader, shaderDescription, pixelShaderCode, shaderOutputVariables);
                            }
                            if (PrivateEffectUtils::hasShaderSource(shaderDescription) && !error.hasReason()) {
                                convertPipeline<Fx9__Effect__Dx9ms__Pass, Fx9__Effect__Dx9ms__RenderState>(
                                    passPtr->implementation_dx9ms, pd);
                                /* DX9MS's uniform name was [pv]s_uniforms_vec (not "[pv]s_uniforms_vec4") */
                                shaderDescription.fs.uniform_blocks[0].uniforms[0].name = "ps_uniforms_vec";
                                shaderDescription.vs.uniform_blocks[0].uniforms[0].name = "vs_uniforms_vec";
                                needsBehaviorCompatibility = true;
                            }
                            else {
                                continue;
                            }
                        }
                        else {
                            error = Error("This effect cannot be compiled due to the renderer is neither OpenGL nor Direct3D11",
                                "Change the renderer to OpenGL/Direct3D11 or enable effect plugin and load the origin",
                                Error::kDomainTypeApplication);
                            i = numTechniques;
                        }
                        break;
                    }
                    case FX9__EFFECT__PASS__IMPLEMENTATION__NOT_SET:
                    default:
                        vertexShaderCode.append(commonHeaderComment.c_str());
                        pixelShaderCode.append(commonHeaderComment.c_str());
                        const Fx9__Effect__Shader *vertexShader = passPtr->vertex_shader,
                                                  *pixelShader = passPtr->pixel_shader;
                        PrivateEffectUtils::retrieveShaderSymbols(vertexShader, passRegisterIndices.m_vertexShader,
                            vertexShaderRegisterUniformBufferOffsetMap);
                        PrivateEffectUtils::retrieveShaderSamplers(vertexShader, SG_SHADERSTAGE_VS,
                            shaderDescription.vs.images, m_imageDescriptions, passRegisterIndices.m_vertexShaderSamplers,
                            samplers);
                        PrivateEffectUtils::attachShaderSource(vertexShader, techniquePtr->name, passPtr->name,
                            shaderDescription.vs, vertexShaderCode, error);
                        PrivateEffectUtils::retrieveShaderSymbols(
                            pixelShader, passRegisterIndices.m_pixelShader, pixelShaderRegisterUniformBufferOffsetMap);
                        PrivateEffectUtils::retrieveShaderSamplers(pixelShader, SG_SHADERSTAGE_FS,
                            shaderDescription.fs.images, m_imageDescriptions, passRegisterIndices.m_pixelShaderSamplers,
                            samplers);
                        const size_t numRenderStates = passPtr->n_render_states;
                        typedef tinystl::vector<Fx9__Effect__RenderState *, TinySTLAllocator> RenderStateList;
                        RenderStateList states(numRenderStates);
                        for (size_t i = 0; i < numRenderStates; i++) {
                            states[i] = passPtr->render_states[i];
                        }
                        qsort(
                            states.data(), states.size(), sizeof(states[0]), PrivateEffectUtils::sortRenderStateAscent);
                        SG_PUSH_GROUPF("effect::convertPipeline(size=%d)", states.size());
                        for (RenderStateList::const_iterator it = states.begin(), end = states.end(); it != end; ++it) {
                            const Fx9__Effect__RenderState *state = *it;
                            effect::RenderState::convertPipeline(state->key, state->value, pd);
                            /* capture the pass states into the authoritative D3D9 vector for
                               the dx9rt effect runtime (NANOEM_ENABLE_DX9RT_EFFECT) */
                            pd.m_stateVector.setRenderState(state->key, state->value);
                        }
                        SG_POP_GROUP();
                        if (const char *name = vertexShader->uniform_block_name) {
                            shaderDescription.vs.uniform_blocks[0].uniforms[0].name = name;
                        }
                        if (const char *name = pixelShader->uniform_block_name) {
                            shaderDescription.fs.uniform_blocks[0].uniforms[0].name = name;
                        }
                        if (!error.hasReason()) {
                            const bool outputStateInjected = PrivateEffectUtils::attachShaderSource(pixelShader,
                                techniquePtr->name, passPtr->name, shaderDescription.fs, pixelShaderCode, error,
                                compiledOutputState ? nullptr : &pd);
                            if (!outputStateInjected && !error.hasReason() &&
                                ((pd.m_hasAlphaTestEnabled && pd.m_alphaTestEnabled) ||
                                    (pd.m_hasSRGBWriteEnabled && pd.m_srgbWriteEnabled))) {
                                m_logger->log("Pass \"%s/%s/%s\" enables pixel shader output state emulation "
                                              "(alphaTest=%s, srgbWrite=%s) but source injection failed",
                                    nameConstString(), techniquePtr->name, passPtr->name,
                                    pd.m_hasAlphaTestEnabled && pd.m_alphaTestEnabled ? "true" : "false",
                                    pd.m_hasSRGBWriteEnabled && pd.m_srgbWriteEnabled ? "true" : "false");
                            }
                        }
                        break;
                    }
                    if (!PrivateEffectUtils::hasShaderSource(shaderDescription)) {
                        m_logger->log("Creating the pass Effects/%s/%s/%s failed due to empty source",
                            nameConstString(), techniquePtr->name, passPtr->name);
                    }
                    else if (!error.hasReason()) {
                        shaderDescription.attrs[0] = sg_shader_attr_desc { "a_position", "SV_POSITION", 0 };
                        shaderDescription.attrs[1] = sg_shader_attr_desc { "a_normal", "NORMAL", 0 };
                        shaderDescription.attrs[2] = sg_shader_attr_desc { "a_texcoord0", "TEXCOORD", 0 };
                        shaderDescription.attrs[3] = sg_shader_attr_desc { "a_texcoord1", "TEXCOORD", 1 };
                        shaderDescription.attrs[4] = sg_shader_attr_desc { "a_texcoord2", "TEXCOORD", 2 };
                        shaderDescription.attrs[5] = sg_shader_attr_desc { "a_texcoord3", "TEXCOORD", 3 };
                        shaderDescription.attrs[6] = sg_shader_attr_desc { "a_texcoord4", "TEXCOORD", 4 };
                        shaderDescription.attrs[7] = sg_shader_attr_desc { "a_color0", "COLOR", 0 };
                        const nanoem_rsize_t numSemantics =
                            passPtr->vertex_shader ? passPtr->vertex_shader->n_semantics : 0;
                        if (numSemantics > 0) {
                            for (nanoem_rsize_t i = 0; i < numSemantics; i++) {
                                const Fx9__Effect__Semantic *semantic = passPtr->vertex_shader->semantics[i];
                                const char *name = semantic->input_name;
                                int index = -1;
                                if (StringUtils::equalsIgnoreCase(name, "POSITION") ||
                                    StringUtils::equalsIgnoreCase(name, "SV_POSITION")) {
                                    index = 0;
                                }
                                else if (StringUtils::equalsIgnoreCase(name, "NORMAL")) {
                                    index = 1;
                                }
                                else if (StringUtils::equalsIgnoreCase(name, "TEXCOORD4")) {
                                    index = 6;
                                }
                                else if (StringUtils::equalsIgnoreCase(name, "TEXCOORD3")) {
                                    index = 5;
                                }
                                else if (StringUtils::equalsIgnoreCase(name, "TEXCOORD2")) {
                                    index = 4;
                                }
                                else if (StringUtils::equalsIgnoreCase(name, "TEXCOORD1")) {
                                    index = 3;
                                }
                                else if (StringUtils::equalsIgnoreCase(name, "TEXCOORD0") ||
                                    StringUtils::equalsIgnoreCase(name, "TEXCOORD")) {
                                    index = 2;
                                }
                                else if (StringUtils::equalsIgnoreCase(name, "COLOR0") ||
                                    StringUtils::equalsIgnoreCase(name, "COLOR")) {
                                    index = 7;
                                }
                                if (index >= 0) {
                                    shaderDescription.attrs[index] = sg_shader_attr_desc { semantic->parameter_name,
                                        semantic->output_name, Inline::saturateInt32(semantic->index) };
                                }
                            }
                        }
                        if (shaderDescription.fs.images[0].image_type == _SG_IMAGETYPE_DEFAULT) {
                            SamplerRegisterIndex samplerRegisterIndex;
                            samplerRegisterIndex.m_indices.push_back(0);
                            samplerRegisterIndex.m_type = FX9__EFFECT__DX9MS__PARAMETER_TYPE__PT_SAMPLER;
                            passRegisterIndices.m_pixelShaderSamplers.insert(
                                tinystl::make_pair(String("ps_s0"), samplerRegisterIndex));
                            shaderDescription.fs.images[0] =
                                sg_shader_image_desc { "ps_s0", SG_IMAGETYPE_2D, SG_SAMPLERTYPE_FLOAT };
                        }
                        StringList vertexShaderFallbackImageNames, pixelShaderFallbackImageNames;
                        PrivateEffectUtils::fillShaderImageDescriptions(
                            "vs", shaderDescription.vs.images, vertexShaderFallbackImageNames);
                        PrivateEffectUtils::fillShaderImageDescriptions(
                            "ps", shaderDescription.fs.images, pixelShaderFallbackImageNames);
                        PrivateEffectUtils::parseAnnotations(
                            passPtr->annotations, passPtr->n_annotations, factory, passAnnotations);
                        char label[Inline::kMarkerStringLength];
                        StringUtils::format(label, sizeof(label), "Effects/%s/%s/%s", nameConstString(),
                            techniquePtr->name, passPtr->name);
                        shaderDescription.label = label;
                        sg_shader shader = sg::make_shader(&shaderDescription);
                        if (sg::query_shader_state(shader) == SG_RESOURCESTATE_VALID) {
                            samplers.apply(shader, m_project->maxAnisotropyValue());
                            setShaderLabel(shader, label);
                            pd.m_body.shader = shader;
                            effect::Pass *pass = nanoem_new(Pass(this, passPtr->name, pd, passRegisterIndices,
                                passAnnotations, vertexShaderRegisterUniformBufferOffsetMap,
                                pixelShaderRegisterUniformBufferOffsetMap, preshaders, shaderDescription));
                            passes.push_back(pass);
                        }
                        else {
                            m_logger->log("Creating the pass Effects/%s/%s/%s failed", nameConstString(),
                                techniquePtr->name, passPtr->name);
                            sg::destroy_shader(shader);
                        }
                    }
                    else {
                        m_logger->log("Compiling the pass Effects/%s/%s/%s failed: %s", nameConstString(),
                            techniquePtr->name, passPtr->name, error.reasonConstString());
                    }
                }
                // An explicitly empty MMDPass masks the generic technique and the built-in fallback.
                // Do not treat passes that failed to compile as intentional no-ops.
                const bool emptyMMDPass =
                    numPasses == 0 && !techniqueAnnotations.stringAnnotation("MMDPass", String()).empty();
                if (!passes.empty() || emptyMMDPass) {
                    effect::Technique *technique =
                        nanoem_new(Technique(this, techniquePtr->name, techniqueAnnotations, passes));
                    m_hasScriptExternal |= technique->hasScriptExternal();
                    m_allTechniques.push_back(technique);
                    m_techniqueByPassTypes[technique->passType()].push_back(technique);
                }
            }
            m_needsBehaviorCompatibility = needsBehaviorCompatibility;
        }
        if (!error.hasReason()) {
            nanoem_unicode_string_factory_t *factory = m_project->unicodeStringFactory();
            const size_t numParameters = effect->n_parameters;
            for (size_t i = 0; i < numParameters; i++) {
                const Fx9__Effect__Parameter *parameterPtr = effect->parameters[i];
                TypedSemanticParameter parameter(parameterPtr->name, parameterPtr->semantic,
                    PrivateEffectUtils::determineParameterType(parameterPtr));
                parameter.m_value.resize(parameterPtr->value.len);
                parameter.m_shared = (parameterPtr->flags & TypedSemanticParameter::kShared) != 0;
                memcpy(parameter.m_value.data(), parameterPtr->value.data, parameterPtr->value.len);
                PrivateEffectUtils::parseAnnotations(
                    parameterPtr->annotations, parameterPtr->n_annotations, factory, parameter.m_annotations);
                m_parameters.insert(tinystl::make_pair(parameter.m_name, parameter));
            }
            StringSet includePathSet;
            if (effect->n_includes > 0) {
                for (size_t i = 0, numPaths = effect->n_includes; i < numPaths; i++) {
                    const Fx9__Effect__Include *include = effect->includes[i];
                    const char *location = include->location;
                    if (includePathSet.find(location) == includePathSet.end()) {
                        m_includePaths.push_back(location);
                        includePathSet.insert(location);
                    }
                }
            }
            else {
                for (size_t i = 0, numPaths = effect->n_compat_included_paths; i < numPaths; i++) {
                    const char *location = effect->compat_included_paths[i];
                    if (includePathSet.find(location) == includePathSet.end()) {
                        m_includePaths.push_back(location);
                        includePathSet.insert(location);
                    }
                }
            }
            succeeded = !error.isCancelled();
        }
        fx9__effect__effect__free_unpacked(effect, g_protobufc_allocator);
    }
    else {
        char message[Error::kMaxReasonLength];
        StringUtils::format(
            message, sizeof(message), "Cannot load this effect due to unacceptable data: size=%jd", size);
        error = Error(message, nullptr, Error::kDomainTypeApplication);
    }
    SG_POP_GROUP();
    return succeeded;
}

bool
Effect::load(const ByteArray &bytes, Progress &progress, Error &error)
{
    return load(bytes.data(), bytes.size(), progress, error);
}

bool
Effect::upload(effect::AttachmentType type, Progress &progress, Error &error)
{
    return upload(type, nullptr, progress, error);
}

bool
Effect::upload(effect::AttachmentType type, const Archiver *archiver, Progress &progress, Error &error)
{
    SG_PUSH_GROUPF("Effect::upload(name=%s)", nameConstString());
    m_errorMessages.clear();
    // Parameter order is unspecified. Resolve the script order before allocating any targets.
    for (const auto &item : m_parameters) {
        const TypedSemanticParameter &parameter = item.second;
        if (StringUtils::equals(StringUtils::toUpperCase(parameter.m_semantic).c_str(), "STANDARDSGLOBAL")) {
            handleStandardsGlobalSemantic(this, parameter, progress);
        }
    }
    for (ParameterMap::const_iterator it = m_parameters.begin(), end = m_parameters.end(); it != end; ++it) {
        const String &name = it->first;
        const TypedSemanticParameter &parameter = it->second;
        SemanticParameterHandlerMap::const_iterator it2 = m_semanticParameterHandlers.end();
        size_t semanticLength = parameter.m_semantic.size();
        if (semanticLength > 0) {
            it2 = m_semanticParameterHandlers.find(StringUtils::toUpperCase(parameter.m_semantic));
        }
        if (it2 != m_semanticParameterHandlers.end()) {
            if (it2->second != &handleStandardsGlobalSemantic) {
                it2->second(this, parameter, progress);
            }
        }
        else {
            switch (parameter.m_type) {
            case kParameterTypeBool: {
                GlobalUniform::Vector4List value;
                const size_t valueSize = parameter.m_value.size();
                if (valueSize > 0 && valueSize % sizeof(int) == 0) {
                    const int *ptr = reinterpret_cast<const int *>(parameter.m_value.data());
                    value.resize(valueSize / sizeof(int));
                    const size_t numValues = value.size();
                    for (size_t i = 0; i < numValues; i++) {
                        value[i] = Vector4(nanoem_f32_t(ptr[i]));
                    }
                }
                else {
                    value.push_back(Constants::kZeroV4);
                }
                m_boolParameterUniforms.insert(
                    tinystl::make_pair(name, NonSemanticParameter(name, value, parameter.m_annotations)));
                break;
            }
            case kParameterTypeInt: {
                GlobalUniform::Vector4List value;
                const size_t valueSize = parameter.m_value.size();
                if (valueSize > 0 && valueSize % sizeof(int) == 0) {
                    const int *ptr = reinterpret_cast<const int *>(parameter.m_value.data());
                    value.resize(valueSize / sizeof(int));
                    const size_t numValues = value.size();
                    for (size_t i = 0; i < numValues; i++) {
                        value[i] = Vector4(nanoem_f32_t(ptr[i]));
                    }
                }
                else {
                    value.push_back(Constants::kZeroV4);
                }
                m_intParameterUniforms.insert(
                    tinystl::make_pair(name, NonSemanticParameter(name, value, parameter.m_annotations)));
                break;
            }
            case kParameterTypeFloat: {
                GlobalUniform::Vector4List value;
                const size_t valueSize = parameter.m_value.size();
                if (valueSize > 0 && valueSize % sizeof(nanoem_f32_t) == 0) {
                    const nanoem_f32_t *ptr = reinterpret_cast<const nanoem_f32_t *>(parameter.m_value.data());
                    value.resize(valueSize / sizeof(nanoem_f32_t));
                    const size_t numValues = value.size();
                    for (size_t i = 0; i < numValues; i++) {
                        value[i] = Vector4(ptr[i]);
                    }
                }
                else {
                    value.push_back(Constants::kZeroV4);
                }
                m_floatParameterUniforms.insert(
                    tinystl::make_pair(name, NonSemanticParameter(name, value, parameter.m_annotations)));
                break;
            }
            case kParameterTypeFloat4: {
                GlobalUniform::Vector4List value;
                const size_t valueSize = parameter.m_value.size();
                if (valueSize > 0) {
                    if (valueSize % sizeof(value[0]) == 0) {
                        value.resize(valueSize / sizeof(value[0]));
                        memcpy(value.data(), parameter.m_value.data(), valueSize);
                    }
                    else if (valueSize % sizeof(Vector3) == 0) {
                        value.reserve(valueSize / sizeof(Vector3));
                        const size_t numElements = valueSize / sizeof(Vector3);
                        for (size_t i = 0; i < numElements; i++) {
                            const Vector3 *element = reinterpret_cast<const Vector3 *>(parameter.m_value.data());
                            value.push_back(Vector4(element[i], 0.0f));
                        }
                    }
                    else if (valueSize % sizeof(Vector2) == 0) {
                        value.reserve(valueSize / sizeof(Vector2));
                        const size_t numElements = valueSize / sizeof(Vector2);
                        for (size_t i = 0; i < numElements; i++) {
                            const Vector2 *element = reinterpret_cast<const Vector2 *>(parameter.m_value.data());
                            value.push_back(Vector4(element[i], 0.0f, 0.0f));
                        }
                    }
                    else {
                        value.push_back(Constants::kZeroV4);
                    }
                    m_vectorParameterUniforms.insert(
                        tinystl::make_pair(name, NonSemanticParameter(name, value, parameter.m_annotations)));
                }
                break;
            }
            case kParameterTypeTexture:
            case kParameterTypeTexture1D:
            case kParameterTypeTexture2D:
            case kParameterTypeTexture3D:
            case kParameterTypeTextureCube: {
                createImageResourceFromArchive(parameter, archiver, progress, error);
                break;
            }
            default:
                break;
            }
        }
    }
    if (type == kAttachmentTypeNone && scriptOrder() != IEffect::kScriptOrderTypePostProcess) {
        for (TechniqueList::const_iterator it = m_allTechniques.begin(), end = m_allTechniques.end(); it != end; ++it) {
            Technique *technique = *it;
            technique->enableImplicitViewportClear();
        }
    }
    bool cancelled = error.isCancelled(), succeeded = m_errorMessages.empty() && !cancelled;
    if (succeeded) {
        m_enabled.first = m_enabled.second = true;
    }
    else if (!cancelled) {
        String message;
        for (StringList::const_iterator it = m_errorMessages.begin(), end = m_errorMessages.end(); it != end; ++it) {
            message.append(it->c_str());
            message.append("\n");
        }
        error = Error(message.c_str(), nullptr, Error::kDomainTypeApplication);
    }
    SG_POP_GROUP();
    return succeeded;
}

void
Effect::resizeAllRenderTargetImages(
    const Vector2UI16 &size, StringSet &sharedRenderColorImageNames, StringSet &sharedOffscreenImageNames)
{
    SG_PUSH_GROUPF("Effect::resizeAllRenderTargetImages(name=%s)", nameConstString());
    bool enableAA = RenderTargetColorImageContainer::kAntialiasEnabled;
    const int sampleCount = resolveMMEEffectRenderTargetSampleCount(m_project, enableAA);
    const int maxImageSize = metalEffectMaxRenderTargetSize();
    for (DrawableNamedRenderTargetColorImageContainerMap::iterator it = m_drawableNamedRenderTargetColorImages.begin(),
                                                                   end = m_drawableNamedRenderTargetColorImages.end();
         it != end; ++it) {
        NamedRenderTargetColorImageContainerMap &containers = it->second;
        for (NamedRenderTargetColorImageContainerMap::iterator it2 = containers.begin(), end2 = containers.end();
             it2 != end2; ++it2) {
            RenderTargetColorImageContainer *container = it2->second;
            if (container->isSharedTexture()) {
                sharedRenderColorImageNames.insert(it2->first);
            }
            else {
                container->resizeWithScale(size, maxImageSize);
                container->setSampleCount(sampleCount);
                container->invalidate(this);
            }
        }
    }
    for (RenderTargetDepthStencilImageContainerMap::iterator it = m_renderTargetDepthStencilImages.begin(),
                                                             end = m_renderTargetDepthStencilImages.end();
         it != end; ++it) {
        RenderTargetDepthStencilImageContainer *container = it->second;
        container->resizeWithScale(size, maxImageSize);
        container->setSampleCount(m_scriptOrder == kScriptOrderTypePostProcess && m_project->isEffectResolveChainEnabled()
                ? 1 : sampleCount);
        container->invalidate(this);
    }
    for (OffscreenRenderTargetImageContainerMap::iterator it = m_offscreenRenderTargetImages.begin(),
                                                          end = m_offscreenRenderTargetImages.end();
         it != end; ++it) {
        OffscreenRenderTargetImageContainer *container = it->second;
        if (container->isSharedTexture()) {
            sharedOffscreenImageNames.insert(it->first);
        }
        else {
            container->resizeWithScale(this, size, maxImageSize, sampleCount);
        }
    }
    // Allocation sizes and image handles may both change during resize.
    destroyAllStagingBuffers(m_imageStagingBuffers);
    destroyAllRenderTargetNormalizers();
    PassList passes;
    for (TechniqueList::iterator it = m_allTechniques.begin(), end = m_allTechniques.end(); it != end; ++it) {
        Technique *technique = *it;
        technique->getAllPasses(passes);
        for (PassList::iterator it2 = passes.begin(), end2 = passes.end(); it2 != end2; ++it2) {
            Pass *pass = *it2;
            pass->resetVertexBuffer();
        }
    }
    resetPassDescription();
    SG_POP_GROUP();
}

void
Effect::resetAllSharedRenderTargetColorImages(const StringSet &names)
{
    sg_image invalid = { SG_INVALID_ID };
    // Per-drawable clones also hold shared handles. Only update views, never unrelated local targets.
    for (auto &item : m_drawableNamedRenderTargetColorImages) {
        for (auto &entry : item.second) {
            RenderTargetColorImageContainer *container = entry.second;
            if (container->isSharedTexture() && names.find(entry.first) != names.end()) {
                if (const auto *shared = m_project->findSharedRenderTargetImageContainer(entry.first, nullptr)) {
                    container->inherit(shared);
                }
                else {
                    container->setColorImageHandle(invalid);
                }
            }
        }
    }
}

void
Effect::resetAllSharedOffscreenRenderTargets(const StringSet &names)
{
    sg_image invalid = { SG_INVALID_ID };
    for (StringSet::const_iterator it = names.begin(), end = names.end(); it != end; ++it) {
        const String &name = *it;
        OffscreenRenderTargetImageContainerMap::iterator it2 = m_offscreenRenderTargetImages.find(name);
        if (it2 != m_offscreenRenderTargetImages.end() && it2->second->isSharedTexture()) {
            if (const auto *shared = m_project->findSharedRenderTargetImageContainer(name, nullptr)) {
                it2->second->inherit(shared);
            }
            else {
                it2->second->setColorImageHandle(invalid);
            }
        }
    }
}

void
Effect::markAllAnimatedImagesUpdatable()
{
    for (AnimatedImageContainerMap::iterator it = m_animatedTextureImages.begin(), end = m_animatedTextureImages.end();
         it != end; ++it) {
        AnimatedImageContainer *container = it->second;
        container->markDirty();
    }
    for (StagingBufferMap::iterator it = m_imageStagingBuffers.begin(), end = m_imageStagingBuffers.end(); it != end;
         ++it) {
        if (!it->second.m_immutable) {
            it->second.m_read = false;
            it->second.m_feedback = false;
        }
    }
}

void
Effect::createAllDrawableRenderTargetColorImages(const IDrawable *drawable)
{
    const NamedRenderTargetColorImageContainerMap &sourceContainers = m_drawableNamedRenderTargetColorImages[nullptr];
    NamedRenderTargetColorImageContainerMap &destContainers = m_drawableNamedRenderTargetColorImages[drawable];
    for (NamedRenderTargetColorImageContainerMap::const_iterator it = sourceContainers.begin(),
                                                                 end = sourceContainers.end();
         it != end; ++it) {
        const String &name = it->first;
        const RenderTargetColorImageContainer *sourceContainer = it->second;
        NamedRenderTargetColorImageContainerMap::const_iterator it2 = destContainers.find(name);
        RenderTargetColorImageContainer *destContainer = nullptr;
        if (it2 != destContainers.end()) {
            if (sourceContainer->isSharedTexture()) {
                it2->second->inherit(sourceContainer);
            }
        }
        else {
            String label;
            StringUtils::format(label, "%s/%s", name.c_str(), drawable->nameConstString());
            destContainer = nanoem_new(RenderTargetColorImageContainer(label));
            if (sourceContainer->isSharedTexture()) {
                destContainer->share(sourceContainer);
            }
            else {
                destContainer->copyDescription(sourceContainer);
                destContainer->create(this);
            }
        }
        if (destContainer) {
            destContainers.insert(tinystl::make_pair(name, destContainer));
        }
    }
}

void
Effect::destroyAllDrawableRenderTargetColorImages(const IDrawable *drawable)
{
    DrawableNamedRenderTargetColorImageContainerMap::iterator it =
        m_drawableNamedRenderTargetColorImages.find(drawable);
    if (it != m_drawableNamedRenderTargetColorImages.end()) {
        destroyAllRenderTargetColorImages(it->second);
        /* Why: leave no empty drawable key so repeated attach/remove does not grow the map forever. */
        m_drawableNamedRenderTargetColorImages.erase(it);
    }
}

void
Effect::generateRenderTargetMipmapImagesChain()
{
    if (const NamedRenderTargetColorImageContainerMap *containers =
            findNamedRenderTargetColorImageContainerMap(nullptr)) {
        NamedRenderTargetColorImageContainerMap::const_iterator it =
            containers->find(m_currentNamedPrimaryRenderTargetColorImageDescription.first);
        if (it != containers->end()) {
            generateRenderTargetMipmapImagesChain(nullptr, m_currentNamedPrimaryRenderTargetColorImageDescription.first,
                it->second->colorImageDescription());
        }
    }
}

void
Effect::generateOffscreenMipmapImagesChain(const effect::OffscreenRenderTargetOption &option)
{
    const sg_image_desc &colorImageDesc = option.m_colorImageDescription;
    if (colorImageDesc.num_mipmaps > 1 && !sg::is_backend_metal(sg::query_backend())) {
        const String &name = option.m_parameterName;
        OffscreenRenderTargetImageContainerMap::const_iterator it = m_offscreenRenderTargetImages.find(name);
        if (it != m_offscreenRenderTargetImages.end()) {
            SG_PUSH_GROUPF("Effect::generateOffscreenMipmapImagesChain(numImages=%d)", colorImageDesc.num_mipmaps);
            OffscreenRenderTargetImageContainer *offscreenContainer = it->second;
            PixelFormat format;
            format.setColorPixelFormat(colorImageDesc.pixel_format, 0);
            format.setDepthPixelFormat(SG_PIXELFORMAT_NONE);
            format.setNumSamples(colorImageDesc.sample_count);
            RenderTargetMipmapGenerator *generator = offscreenContainer->mipmapGenerator();
            if (!generator) {
                generator = nanoem_new(RenderTargetMipmapGenerator(this, name.c_str(), colorImageDesc));
                offscreenContainer->setMipmapGenerator(generator);
            }
            generator->blitSourceImage(this, offscreenContainer->colorImageHandle(), format, name.c_str());
            generator->generateAllMipmapImages(this, format, offscreenContainer, name.c_str());
            SG_POP_GROUP();
        }
    }
}

void
Effect::destroy()
{
    SG_PUSH_GROUPF("Effect::destroy(name=%s)", nameConstString());
    if (UserDataDestructor destructor = m_userData.second) {
        destructor(m_userData.first, this);
    }
    destroyAllRenderTargetNormalizers();
    destroyAllOverridenImages();
    m_imageSamplers.clear();
    destroyAllTechniques();
    destroyAllSemanticImages(m_resourceImages);
    destroyAllRenderTargetDepthStencilImages(m_renderTargetDepthStencilImages);
    {
        /* shared render targets this effect created but other effects still sample must
         * survive this destroy: hand their containers to the project instead of deleting
         * them below, otherwise every surviving effect samples a destroyed image */
        DrawableNamedRenderTargetColorImageContainerMap::iterator itDrawable =
            m_drawableNamedRenderTargetColorImages.find(nullptr);
        if (itDrawable != m_drawableNamedRenderTargetColorImages.end()) {
            NamedRenderTargetColorImageContainerMap &containers = itDrawable->second;
            NamedRenderTargetColorImageContainerMap retained;
            for (NamedRenderTargetColorImageContainerMap::const_iterator it = containers.begin(),
                                                                         end = containers.end();
                 it != end; ++it) {
                if (!m_project->detachSharedRenderTargetImageContainer(it->first, this, it->second)) {
                    retained.insert(tinystl::make_pair(it->first, it->second));
                }
            }
            containers = retained;
        }
        OffscreenRenderTargetImageContainerMap retainedOffscreen;
        for (OffscreenRenderTargetImageContainerMap::const_iterator it = m_offscreenRenderTargetImages.begin(),
                                                                   end = m_offscreenRenderTargetImages.end();
             it != end; ++it) {
            if (!m_project->detachSharedRenderTargetImageContainer(it->first, this, it->second)) {
                retainedOffscreen.insert(tinystl::make_pair(it->first, it->second));
            }
        }
        m_offscreenRenderTargetImages = retainedOffscreen;
    }
    destroyAllDrawableNamedRenderTargetColorImages();
    destroyAllOffscreenRenderTargetImages(m_offscreenRenderTargetImages);
    destroyAllAnimatedImages(m_animatedTextureImages);
    destroyAllStagingBuffers(m_imageStagingBuffers);
    m_project->removeAllSharedRenderTargetImageContainers(this);
    m_project->releaseAllOffscreenRenderTarget(this);
    /* Why: residual labels mean a container/path forgot removeImageLabel+destroy.
     * For ray-mmd this used to leave live Metal/D3D textures after effect unload
     * (project reload, Main-slot reassignment). Destroy the handles as a safety net. */
    if (!m_namedImageHandles.empty()) {
        SG_PUSH_GROUPF("Effect::destroy(leakedImages=%d)", m_namedImageHandles.size());
        for (NamedHandleMap::const_iterator it = m_namedImageHandles.begin(), end = m_namedImageHandles.end();
             it != end; ++it) {
            const sg_image image = { static_cast<uint32_t>(it->first) };
            SG_INSERT_MARKERF("Effect::destroy(leakedImage=%d, leakedName=%s)", it->first, it->second.c_str());
            sg::destroy_image(image);
        }
        SG_POP_GROUP();
        m_namedImageHandles.clear();
    }
    if (!m_namedShaderHandles.empty()) {
        SG_PUSH_GROUPF("Effect::destroy(leakedShaders=%d)", m_namedShaderHandles.size());
        for (NamedHandleMap::const_iterator it = m_namedShaderHandles.begin(), end = m_namedShaderHandles.end();
             it != end; ++it) {
            const sg_shader shader = { static_cast<uint32_t>(it->first) };
            SG_INSERT_MARKERF("Effect::destroy(leakedShader=%d, leakedName=%s)", it->first, it->second.c_str());
            sg::destroy_shader(shader);
        }
        SG_POP_GROUP();
        m_namedShaderHandles.clear();
    }
    SG_POP_GROUP();
}

const RenderTargetColorImageContainer *
Effect::findRenderTargetImageContainer(const IDrawable *drawable, sg_image value) const NANOEM_DECL_NOEXCEPT
{
    const RenderTargetColorImageContainer *containerPtr = nullptr;
    const NamedRenderTargetColorImageContainerMap *containers = findNamedRenderTargetColorImageContainerMap(drawable);
    for (NamedRenderTargetColorImageContainerMap::const_iterator it = containers->begin(), end = containers->end();
         it != end; ++it) {
        const RenderTargetColorImageContainer *container = it->second;
        if (container->colorImageHandle().id == value.id) {
            containerPtr = container;
            break;
        }
    }
    return containerPtr;
}

const RenderTargetColorImageContainer *
Effect::searchRenderTargetColorImageContainer(const IDrawable *drawable, sg_image value) const NANOEM_DECL_NOEXCEPT
{
    const RenderTargetColorImageContainer *containerPtr = nullptr;
    if (sg::is_valid(value)) {
        if (const RenderTargetColorImageContainer *sharedContainer =
                m_project->findSharedRenderTargetImageContainer(value, nullptr)) {
            containerPtr = sharedContainer;
        }
        else if (const RenderTargetColorImageContainer *container = findRenderTargetImageContainer(drawable, value)) {
            containerPtr = container;
        }
    }
    return containerPtr;
}

void
Effect::resetPassBindings(const effect::Pass *pass)
{
    ImageSamplerMap::iterator it = m_imageSamplers.find(pass);
    if (it != m_imageSamplers.end()) {
        it->second = ImageSamplerBindings();
    }
    // All Draw commands in this pass share the values set before execute().
    m_globalUniformPtr->m_vertexShaderBuffer.reset();
    m_globalUniformPtr->m_pixelShaderBuffer.reset();
}

bool
Effect::hasPrivateOffscreenTargets() const
{
    for (const auto &item : m_offscreenRenderTargetOptions) {
        if (!m_project->findSharedRenderTargetImageContainer(item.first, this)) {
            return true;
        }
    }
    return false;
}

void
Effect::setOffscreenRenderTargetName(const String &parameterName, const String &name)
{
    auto it = m_offscreenRenderTargetOptions.find(parameterName);
    if (it != m_offscreenRenderTargetOptions.end()) {
        it->second.m_name = name;
    }
}

void
Effect::getAllOffscreenRenderTargetOptions(OffscreenRenderTargetOptionList &value) const
{
    value.clear();
    for (OffscreenRenderTargetOptionMap::const_iterator it = m_offscreenRenderTargetOptions.begin(),
                                                        end = m_offscreenRenderTargetOptions.end();
         it != end; ++it) {
        OffscreenRenderTargetOption option = it->second;
        const String &name = option.m_parameterName;
        OffscreenRenderTargetImageContainerMap::const_iterator it2 = m_offscreenRenderTargetImages.find(name);
        const bool found = it2 != m_offscreenRenderTargetImages.end();
        if (found) {
            const OffscreenRenderTargetImageContainer *container = it2->second;
            option.m_colorImage = container->colorImageHandle();
            option.m_depthStencilImage = container->depthStencilImageHandle();
            option.m_colorImageDescription = container->colorImageDescription();
            option.m_depthStencilImageDescription = container->depthStencilImageDescription();
            option.m_sharedImageReferenceCount = m_project->countSharedRenderTargetImageContainer(name, this);
        }
        value.push_back(option);
    }
}

void
Effect::getAllRenderTargetImageContainers(NamedRenderTargetColorImageContainerMap &value) const
{
    DrawableNamedRenderTargetColorImageContainerMap::const_iterator it =
        m_drawableNamedRenderTargetColorImages.find(nullptr);
    if (it != m_drawableNamedRenderTargetColorImages.end()) {
        value = it->second;
    }
}

void
Effect::getAllUIWidgetParameters(UIWidgetParameterList &value)
{
    value.clear();
    nanoem_unicode_string_factory_t *factory = m_project->unicodeStringFactory();
    const auto append = [&value, factory](NonSemanticParameter &parameter, ParameterType type) {
        const AnnotationMap &annotations = parameter.m_annotations;
        if (annotations.findAnnotation("UIWidget") != annotations.end() ||
            annotations.findAnnotation("UIVisible") != annotations.end()) {
            UIWidgetParameter widget(type, annotations, &parameter.m_values, factory);
            if (widget.m_name.empty()) {
                widget.m_name = parameter.m_name;
            }
            if (widget.m_visible && widget.m_widgetType != UIWidgetParameter::kUIWidgetTypeMaxEnum) {
                value.push_back(widget);
            }
        }
    };
    for (auto &item : m_boolParameterUniforms) {
        append(item.second, kParameterTypeBool);
    }
    for (auto &item : m_intParameterUniforms) {
        append(item.second, kParameterTypeInt);
    }
    for (auto &item : m_floatParameterUniforms) {
        append(item.second, kParameterTypeFloat);
    }
    for (auto &item : m_vectorParameterUniforms) {
        append(item.second, kParameterTypeFloat4);
    }
}

void
Effect::getPassUniformBuffer(PassUniformBufferMap &value) const
{
    value = m_passUniformBuffer;
}

void
Effect::getPrimaryRenderTargetColorImageSubPixelOffset(Vector4 &value) const
{
    const sg_image_desc &colorImageDesc = m_currentNamedPrimaryRenderTargetColorImageDescription.second;
    const int width = colorImageDesc.width;
    const int height = colorImageDesc.height;
    value = Vector4(Vector2(-0.5f) / Vector2(glm::max(width, 1), glm::max(height, 1)), 0, 0);
}

void
Effect::attachAllResources(FileEntityMap &allAttachments) const
{
    allAttachments.insert(tinystl::make_pair(filename(), fileURI()));
    attachEffectIncludePathSet(allAttachments);
    attachEffectImageResource(allAttachments);
    Project::LoadedEffectSet renderTargetEffectSet;
    m_project->getAllOffscreenRenderTargetEffects(this, renderTargetEffectSet);
    for (Project::LoadedEffectSet::const_iterator it = renderTargetEffectSet.begin(), end = renderTargetEffectSet.end();
         it != end; ++it) {
        Effect *renderTargetEffect = *it;
        allAttachments.insert(tinystl::make_pair(renderTargetEffect->filename(), renderTargetEffect->fileURI()));
        renderTargetEffect->attachEffectIncludePathSet(allAttachments);
        renderTargetEffect->attachEffectImageResource(allAttachments);
    }
}

void
Effect::setImageLabel(sg_image texture, const String &name)
{
    setImageLabel(texture, name.c_str());
}

void
Effect::setImageLabel(sg_image texture, const char *name)
{
    NamedHandleMap::const_iterator it = m_namedImageHandles.find(texture.id);
    if (it == m_namedImageHandles.end()) {
        char nameBuffer[Inline::kMarkerStringLength];
        StringUtils::format(nameBuffer, sizeof(nameBuffer), "Effects/%s/Images/%s", nameConstString(), name);
        SG_LABEL_IMAGE(texture, nameBuffer);
        SG_INSERT_MARKERF("Effect::setImageLabel(handle=%d, name=%s)", texture.id, nameBuffer);
        m_namedImageHandles.insert(tinystl::make_pair(texture.id, String(nameBuffer)));
    }
}

void
Effect::setShaderLabel(sg_shader shader, const char *name)
{
    NamedHandleMap::const_iterator it = m_namedShaderHandles.find(shader.id);
    if (it == m_namedShaderHandles.end()) {
        char nameBuffer[Inline::kMarkerStringLength];
        StringUtils::format(nameBuffer, sizeof(nameBuffer), "Effects/%s/%s", nameConstString(), name);
        SG_LABEL_SHADER(shader, nameBuffer);
        SG_INSERT_MARKERF("Effect::setShaderLabel(handle=%d, name=%s)", shader.id, nameBuffer);
        m_namedShaderHandles.insert(tinystl::make_pair(shader.id, String(nameBuffer)));
    }
}

void
Effect::removeImageLabel(sg_image texture)
{
    NamedHandleMap::const_iterator it = m_namedImageHandles.find(texture.id);
    if (it != m_namedImageHandles.end()) {
        SG_INSERT_MARKERF("Effect::removeImageLabel(handle=%d, name=%s)", it->first, it->second.c_str());
        m_namedImageHandles.erase(it);
    }
}

void
Effect::removeShaderLabel(sg_shader shader)
{
    NamedHandleMap::const_iterator it = m_namedShaderHandles.find(shader.id);
    if (it != m_namedShaderHandles.end()) {
        SG_INSERT_MARKERF("Effect::removeShaderLabel(handle=%d, name=%s)", it->first, it->second.c_str());
        m_namedShaderHandles.erase(it);
    }
}

const Project *
Effect::project() const NANOEM_DECL_NOEXCEPT
{
    return m_project;
}

Project *
Effect::project() NANOEM_DECL_NOEXCEPT
{
    return m_project;
}

const effect::Logger *
Effect::logger() const NANOEM_DECL_NOEXCEPT
{
    return m_logger;
}

effect::Logger *
Effect::logger() NANOEM_DECL_NOEXCEPT
{
    return m_logger;
}

StringList
Effect::allIncludePaths() const
{
    return m_includePaths;
}

String
Effect::name() const
{
    return m_name;
}

const char *
Effect::nameConstString() const NANOEM_DECL_NOEXCEPT
{
    return m_name.c_str();
}

void
Effect::setName(const String &value)
{
    m_name = value;
}

String
Effect::filename() const
{
    if (Project::isArchiveURI(m_fileURI)) {
        return URI::lastPathComponent(m_fileURI.fragment());
    }
    else if (!m_filename.empty()) {
        return m_filename;
    }
    else {
        return m_fileURI.lastPathComponent();
    }
}

void
Effect::setFilename(String value)
{
    m_filename = value;
}

URI
Effect::fileURI() const
{
    return m_fileURI;
}

URI
Effect::resolvedFileURI() const
{
    return m_project->resolveFileURI(m_fileURI);
}

void
Effect::setFileURI(const URI &value)
{
    m_fileURI = value;
}

Effect::UserData
Effect::userData() const
{
    return m_userData;
}

void
Effect::setUserData(const UserData &value)
{
    m_userData = value;
}

Vector4
Effect::clearColor() const NANOEM_DECL_NOEXCEPT
{
    return m_clearColor;
}

nanoem_f32_t
Effect::clearDepth() const NANOEM_DECL_NOEXCEPT
{
    return m_clearDepth;
}

bool
Effect::canEnable() const NANOEM_DECL_NOEXCEPT
{
    return m_enabled.second;
}

bool
Effect::isEnabled() const NANOEM_DECL_NOEXCEPT
{
    return m_enabled.first && m_enabled.second;
}

void
Effect::setEnabled(bool value)
{
    if (m_enabled.second) {
        m_enabled.first = value;
    }
}

bool
Effect::isPassUniformBufferInspectionEnabled() const NANOEM_DECL_NOEXCEPT
{
    return m_enablePassUniformBufferInspection;
}

void
Effect::setPassUniformBufferInspectionEnabled(bool value)
{
    m_passUniformBuffer.clear();
    m_enablePassUniformBufferInspection = value;
}

GlobalUniform *
Effect::globalUniform()
{
    return m_globalUniformPtr;
}

effect::ViewPassSet
Effect::viewPassSet() const
{
    return m_viewPassSet;
}

void
Effect::setGlobalParameters(const IDrawable *drawable, const Project *project, effect::Pass *pass)
{
    nanoem_parameter_assert(project, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    for (BoolParameterUniformMap::const_iterator it = m_boolParameterUniforms.begin(),
                                                 end = m_boolParameterUniforms.end();
         it != end; ++it) {
        const NonSemanticParameter &parameter = it->second;
        writeUniformBuffer(parameter.m_name, pass, parameter);
    }
    for (IntParameterUniformMap::const_iterator it = m_intParameterUniforms.begin(), end = m_intParameterUniforms.end();
         it != end; ++it) {
        const NonSemanticParameter &parameter = it->second;
        writeUniformBuffer(parameter.m_name, pass, parameter);
    }
    for (FloatParameterUniformMap::const_iterator it = m_floatParameterUniforms.begin(),
                                                  end = m_floatParameterUniforms.end();
         it != end; ++it) {
        const NonSemanticParameter &parameter = it->second;
        writeUniformBuffer(parameter.m_name, pass, parameter);
    }
    for (VectorParameterUniformMap::const_iterator it = m_vectorParameterUniforms.begin(),
                                                   end = m_vectorParameterUniforms.end();
         it != end; ++it) {
        const NonSemanticParameter &parameter = it->second;
        writeUniformBuffer(parameter.m_name, pass, parameter);
    }
    if (!m_viewportPixelUniforms.empty()) {
        const Vector4 viewportParameterValue(project->deviceScaleViewportPrimaryImageSize(), 0, 0);
        for (SemanticUniformList::const_iterator it = m_viewportPixelUniforms.begin(),
                                                 end = m_viewportPixelUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, viewportParameterValue);
        }
    }
    if (!m_timeUniforms.empty()) {
        const Vector4 time(static_cast<nanoem_f32_t>(project->effectTimeSeconds(true).x));
        for (SemanticUniformList::const_iterator it = m_timeUniforms.begin(), end = m_timeUniforms.end(); it != end;
             ++it) {
            writeUniformBuffer(*it, pass, time);
        }
    }
    if (!m_elapsedTimeUniforms.empty()) {
        const Vector4 elapsedTime(static_cast<nanoem_f32_t>(project->effectTimeSeconds(true).y));
        for (SemanticUniformList::const_iterator it = m_elapsedTimeUniforms.begin(), end = m_elapsedTimeUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, elapsedTime);
        }
    }
    if (!m_systemTimeUniforms.empty()) {
        const Vector4 systemTime(static_cast<nanoem_f32_t>(project->effectTimeSeconds(false).x));
        for (SemanticUniformList::const_iterator it = m_systemTimeUniforms.begin(), end = m_systemTimeUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, systemTime);
        }
    }
    if (!m_elapsedSystemTimeUniforms.empty()) {
        const Vector4 elapsedSystemTime(static_cast<nanoem_f32_t>(project->effectTimeSeconds(false).y));
        for (SemanticUniformList::const_iterator it = m_elapsedSystemTimeUniforms.begin(),
                                                 end = m_elapsedSystemTimeUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, elapsedSystemTime);
        }
    }
    if (!m_mousePositionUniforms.empty()) {
        const Vector4 mousePosition(project->logicalScaleMovingCursorPosition(), 0.0, 0.0f);
        for (SemanticUniformList::const_iterator it = m_mousePositionUniforms.begin(),
                                                 end = m_mousePositionUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, mousePosition);
        }
    }
    if (!m_leftMouseDownUniforms.empty()) {
        const Vector4 leftMouseDown(project->logicalScaleLastCursorPosition(Project::kCursorTypeMouseLeft));
        for (SemanticUniformList::const_iterator it = m_leftMouseDownUniforms.begin(),
                                                 end = m_leftMouseDownUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, leftMouseDown);
        }
    }
    if (!m_middleMouseDownUniforms.empty()) {
        const Vector4 middleMouseDown(project->logicalScaleLastCursorPosition(Project::kCursorTypeMouseMiddle));
        for (SemanticUniformList::const_iterator it = m_middleMouseDownUniforms.begin(),
                                                 end = m_middleMouseDownUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, middleMouseDown);
        }
    }
    if (!m_rightMouseDownUniforms.empty()) {
        const Vector4 rightMouseDown(project->logicalScaleLastCursorPosition(Project::kCursorTypeMouseRight));
        for (SemanticUniformList::const_iterator it = m_rightMouseDownUniforms.begin(),
                                                 end = m_rightMouseDownUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, rightMouseDown);
        }
    }
    const NamedRenderTargetColorImageContainerMap *containers = findNamedRenderTargetColorImageContainerMap(drawable);
    setFoundImageSamplers(m_textureResourceUniforms, m_resourceImages, pass);
    setFoundImageSamplers(m_renderTargetColorUniforms, *containers, pass);
    setFoundImageSamplers(m_offscreenRenderTargetUniforms, m_offscreenRenderTargetImages, pass);
    setTextureValues(*containers, pass);
    m_initializeGlobal = true;
}

void
Effect::setCameraParameters(const ICamera *camera, const Matrix4x4 &world, const effect::Pass *pass)
{
    nanoem_parameter_assert(camera, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    if (!m_cameraDirectionUniforms.empty()) {
        const Vector4 direction(camera->direction(), 0);
        for (SemanticUniformList::const_iterator it = m_cameraDirectionUniforms.begin(),
                                                 end = m_cameraDirectionUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, direction);
        }
    }
    if (!m_cameraPositionUniforms.empty()) {
        const Vector4 position(camera->position(), 1);
        for (SemanticUniformList::const_iterator it = m_cameraPositionUniforms.begin(),
                                                 end = m_cameraPositionUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, position);
        }
        writeUniformBuffer("Place", pass, position);
    }
    if (!m_cameraMatrixUniforms.empty()) {
        Matrix4x4 view, projection, result;
        camera->getViewTransform(view, projection);
        for (MatrixUniformMap::const_iterator it = m_cameraMatrixUniforms.begin(), end = m_cameraMatrixUniforms.end();
             it != end; ++it) {
            it->second.multiply(world, view, projection, result);
            writeUniformBuffer(it->first, pass, result);
        }
        writeUniformBuffer("matWorld", pass, world);
        writeUniformBuffer("matWorldViewProj", pass, projection * view * world);
    }
}

void
Effect::setLightParameters(const ILight *light, bool adjustment, effect::Pass *pass)
{
    nanoem_parameter_assert(light, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    if (!m_lightDirectionUniforms.empty()) {
        const Vector4 direction(glm::normalize(light->direction()), 0);
        for (SemanticUniformList::const_iterator it = m_lightDirectionUniforms.begin(),
                                                 end = m_lightDirectionUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, direction);
        }
        writeUniformBuffer("LightDir", pass, direction);
    }
    if (!m_lightPositionUniforms.empty()) {
        const Vector4 position(-light->direction(), 0);
        for (SemanticUniformList::const_iterator it = m_lightPositionUniforms.begin(),
                                                 end = m_lightPositionUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, position);
        }
    }
    const Vector3 lightColor(light->color());
    if (adjustment) {
        if (!m_lightAmbientUniforms.empty()) {
            const Vector4 ambient(lightColor - Vector3(0.3f), 1);
            for (SemanticUniformList::const_iterator it = m_lightAmbientUniforms.begin(),
                                                     end = m_lightAmbientUniforms.end();
                 it != end; ++it) {
                writeUniformBuffer(*it, pass, ambient);
            }
        }
        if (!m_lightDiffuseUniforms.empty()) {
            const Vector4 diffuse(1);
            for (SemanticUniformList::const_iterator it = m_lightDiffuseUniforms.begin(),
                                                     end = m_lightDiffuseUniforms.end();
                 it != end; ++it) {
                writeUniformBuffer(*it, pass, diffuse);
            }
        }
        if (!m_lightSpecularUniforms.empty()) {
            const Vector4 specular(lightColor, 1);
            for (SemanticUniformList::const_iterator it = m_lightSpecularUniforms.begin(),
                                                     end = m_lightSpecularUniforms.end();
                 it != end; ++it) {
                writeUniformBuffer(*it, pass, specular);
            }
        }
    }
    else {
        if (!m_lightAmbientUniforms.empty()) {
            const Vector4 ambient(lightColor, 1);
            for (SemanticUniformList::const_iterator it = m_lightAmbientUniforms.begin(),
                                                     end = m_lightAmbientUniforms.end();
                 it != end; ++it) {
                writeUniformBuffer(*it, pass, ambient);
            }
        }
        if (!m_lightDiffuseUniforms.empty()) {
            const Vector4 diffuse(0);
            for (SemanticUniformList::const_iterator it = m_lightDiffuseUniforms.begin(),
                                                     end = m_lightDiffuseUniforms.end();
                 it != end; ++it) {
                writeUniformBuffer(*it, pass, diffuse);
            }
        }
        if (!m_lightSpecularUniforms.empty()) {
            const Vector4 specular(lightColor, 1);
            for (SemanticUniformList::const_iterator it = m_lightSpecularUniforms.begin(),
                                                     end = m_lightSpecularUniforms.end();
                 it != end; ++it) {
                writeUniformBuffer(*it, pass, specular);
            }
        }
    }
}

void
Effect::setAllAccessoryParameters(const Accessory *accessory, const Project *project, effect::Pass *pass)
{
    nanoem_parameter_assert(accessory, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    for (SemanticUniformList::const_iterator it = m_controlObjectUniforms.begin(), end = m_controlObjectUniforms.end();
         it != end; ++it) {
        const String &parameterName = *it;
        ControlObjectTargetMap::iterator it2 = m_controlObjectTargets.find(*it);
        if (it2 != m_controlObjectTargets.end()) {
            ControlObjectTarget &target = it2->second;
            const String &targetName = target.m_name;
            const Accessory *foundAccessory = nullptr;
            const Model *foundModel = nullptr;
            if (StringUtils::equals(targetName.c_str(), "(self)")) {
                foundAccessory = accessory;
            }
            else if (StringUtils::equals(targetName.c_str(), "(OffscreenOwner)")) {
                const tinystl::pair<const Model *, const Accessory *> &pair =
                    findOffscreenOwnerObject(accessory, project);
                foundModel = pair.first;
                foundAccessory = pair.second;
            }
            else {
                foundAccessory = project->findAccessoryByFilename(targetName);
                foundModel = project->findModelByFilename(targetName);
            }
            if (foundAccessory) {
                setAccessoryParameter(parameterName, foundAccessory, target, pass);
            }
            else if (foundModel) {
                setModelParameter(parameterName, foundModel, target, pass);
            }
            else {
                setDefaultControlParameterValues(parameterName, target, pass);
            }
        }
    }
    nanodxm_rsize_t numVertices, numMaterials;
    nanodxmDocumentGetVertices(accessory->data(), &numVertices);
    writeUniformBuffer("VertexCount", pass, nanoem_f32_t(numVertices));
    nanodxmDocumentGetMaterials(accessory->data(), &numMaterials);
    writeUniformBuffer("SubsetCount", pass, nanoem_f32_t(numMaterials));
    writeUniformBuffer("transp", pass, accessory->isTranslucent());
    writeUniformBuffer("opadd", pass, accessory->isAddBlendEnabled());
}

void
Effect::setAccessoryParameter(
    const String &name, const Accessory *accessory, ControlObjectTarget &target, effect::Pass *pass)
{
    nanoem_parameter_assert(accessory, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    const char *item = target.m_item.c_str();
    if (StringUtils::equals(item, "Rxyz")) {
        const Vector4 orientation(PrivateEffectUtils::angle(accessory), 0.0f);
        writeUniformBuffer(name, pass, orientation);
        target.m_value = orientation;
    }
    else if (StringUtils::equals(item, "Rx")) {
        const Vector4 orientationX(PrivateEffectUtils::angle(accessory).x);
        writeUniformBuffer(name, pass, orientationX);
        target.m_value = orientationX;
    }
    else if (StringUtils::equals(item, "Ry")) {
        const Vector4 orientationY(PrivateEffectUtils::angle(accessory).y);
        writeUniformBuffer(name, pass, orientationY);
        target.m_value = orientationY;
    }
    else if (StringUtils::equals(item, "Rz")) {
        const Vector4 orientationZ(PrivateEffectUtils::angle(accessory).z);
        writeUniformBuffer(name, pass, orientationZ);
        target.m_value = orientationZ;
    }
    else if (StringUtils::equals(item, "Si")) {
        const Vector4 scaleFactor(accessory->scaleFactor() * 10.0f);
        writeUniformBuffer(name, pass, scaleFactor);
        target.m_value = scaleFactor;
    }
    else if (StringUtils::equals(item, "Tr")) {
        const Vector4 opacityFactor(accessory->opacity());
        writeUniformBuffer(name, pass, opacityFactor);
        target.m_value = opacityFactor;
    }
    else if (StringUtils::equals(item, "XYZ")) {
        const Vector4 translation(accessory->fullWorldTransform()[3]);
        writeUniformBuffer(name, pass, translation);
        target.m_value = translation;
    }
    else if (StringUtils::equals(item, "X")) {
        const Vector4 translationX(accessory->fullWorldTransform()[3].x);
        writeUniformBuffer(name, pass, translationX);
        target.m_value = translationX;
    }
    else if (StringUtils::equals(item, "Y")) {
        const Vector4 translationY(accessory->fullWorldTransform()[3].y);
        writeUniformBuffer(name, pass, translationY);
        target.m_value = translationY;
    }
    else if (StringUtils::equals(item, "Z")) {
        const Vector4 translationZ(accessory->fullWorldTransform()[3].z);
        writeUniformBuffer(name, pass, translationZ);
        target.m_value = translationZ;
    }
    else if (target.m_item.empty()) {
        switch (target.m_type) {
        case kParameterTypeBool: {
            const Vector4 visible(accessory->isVisible());
            writeUniformBuffer(name, pass, visible);
            target.m_value = visible;
            break;
        }
        case kParameterTypeFloat: {
            const Vector4 scaleFactor(accessory->scaleFactor() * 10.0f);
            writeUniformBuffer(name, pass, scaleFactor);
            target.m_value = scaleFactor;
            break;
        }
        case kParameterTypeFloat4: {
            const Vector4 translation(accessory->fullWorldTransform()[3]);
            writeUniformBuffer(name, pass, translation);
            target.m_value = translation;
            break;
        }
        case kParameterTypeFloat4x4: {
            writeUniformBuffer(name, pass, accessory->fullWorldTransform());
            break;
        }
        default:
            break;
        }
    }
}

void
Effect::setAllModelParameters(const Model *model, const Project *project, Pass *pass)
{
    nanoem_parameter_assert(model, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    for (SemanticUniformList::const_iterator it = m_controlObjectUniforms.begin(), end = m_controlObjectUniforms.end();
         it != end; ++it) {
        const String &parameterName = *it;
        ControlObjectTargetMap::iterator it2 = m_controlObjectTargets.find(*it);
        if (it2 != m_controlObjectTargets.end()) {
            ControlObjectTarget &target = it2->second;
            const String &targetName = target.m_name;
            const Model *foundModel = nullptr;
            const Accessory *foundAccessory = nullptr;
            if (StringUtils::equals(targetName.c_str(), "(self)")) {
                foundModel = model;
            }
            else if (StringUtils::equals(targetName.c_str(), "(OffscreenOwner)")) {
                const tinystl::pair<const Model *, const Accessory *> &pair = findOffscreenOwnerObject(model, project);
                foundModel = pair.first;
                foundAccessory = pair.second;
            }
            else {
                foundModel = project->findModelByFilename(targetName);
                foundAccessory = project->findAccessoryByFilename(targetName);
            }
            if (foundModel) {
                setModelParameter(parameterName, foundModel, target, pass);
            }
            else if (foundAccessory) {
                setAccessoryParameter(parameterName, foundAccessory, target, pass);
            }
            else {
                setDefaultControlParameterValues(parameterName, target, pass);
            }
        }
    }
    nanoem_rsize_t numMaterials;
    writeUniformBuffer("VertexCount", pass, nanoem_f32_t(model->numRenderVertices()));
    nanoemModelGetAllMaterialObjects(model->data(), &numMaterials);
    writeUniformBuffer("SubsetCount", pass, nanoem_f32_t(numMaterials));
    writeUniformBuffer("transp", pass, model->isTranslucent());
    writeUniformBuffer("opadd", pass, model->isAddBlendEnabled());
}

void
Effect::setModelParameter(const String &name, const Model *model, ControlObjectTarget &target, Pass *pass)
{
    nanoem_parameter_assert(pass, "must not be nullptr");
    nanoem_parameter_assert(model, "must not be nullptr");
    const String &item = target.m_item;
    if (!item.empty()) {
        if (const model::Bone *bone = model::Bone::cast(model->findBone(item))) {
            ParameterType type = target.m_type;
            if (type == kParameterTypeFloat4) {
                const Vector4 position(bone->worldTransformOrigin(), 1);
                writeUniformBuffer(name, pass, position);
                target.m_value = position;
            }
            else if (type == kParameterTypeFloat4x4) {
                writeUniformBuffer(name, pass, bone->worldTransform());
                target.m_value = Vector4(bone->worldTransformOrigin(), 1);
            }
        }
        else if (const model::Morph *morph = model::Morph::cast(model->findMorph(item))) {
            if (target.m_type == kParameterTypeFloat) {
                const Vector4 weight(morph->effectiveWeight());
                writeUniformBuffer(name, pass, morph->effectiveWeight());
                target.m_value = weight;
            }
        }
    }
    else {
        switch (target.m_type) {
        case kParameterTypeBool: {
            const Vector4 visible(model->isVisible());
            writeUniformBuffer(name, pass, visible);
            target.m_value = visible;
            break;
        }
        case kParameterTypeFloat: {
            const Vector4 scaleFactor(1);
            writeUniformBuffer(name, pass, scaleFactor);
            target.m_value = scaleFactor;
            break;
        }
        case kParameterTypeFloat4: {
            nanoem_rsize_t numBones;
            if (nanoem_model_bone_t *const *bones = nanoemModelGetAllBoneObjects(model->data(), &numBones)) {
                const model::Bone *bone = model::Bone::cast(bones[0]);
                const Vector4 position(bone->worldTransformOrigin(), 1);
                writeUniformBuffer(name, pass, position);
                target.m_value = position;
            }
            break;
        }
        case kParameterTypeFloat4x4: {
            const Matrix4x4 worldTransform(model->worldTransform());
            writeUniformBuffer(name, pass, worldTransform);
            target.m_value = Vector4(worldTransform[3]);
            break;
        }
        default:
            break;
        }
    }
}

void
Effect::setMaterialParameters(const Accessory *accessory, const nanodxm_material_t *materialPtr, Pass *pass)
{
    nanoem_parameter_assert(accessory, "must not be nullptr");
    nanoem_parameter_assert(materialPtr, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    const nanodxm_color_t &df = nanodxmMaterialGetDiffuse(materialPtr);
    const nanodxm_color_t &em = nanodxmMaterialGetEmissive(materialPtr);
    const nanodxm_color_t &sp = nanodxmMaterialGetSpecular(materialPtr);
    const Vector4 diffuse(df.r, df.g, df.b, df.a * accessory->opacity()),
        specular(Vector3(sp.r, sp.g, sp.b) * Vector3(0.1f), 1.0f),
        specularPower(nanodxmMaterialGetShininess(materialPtr));
    if (!m_materialAmbientUniforms.empty()) {
        const Vector4 ambient(df.r, df.g, df.b, 1.0f);
        for (SemanticUniformList::const_iterator it = m_materialAmbientUniforms.begin(),
                                                 end = m_materialAmbientUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, ambient);
        }
    }
    if (!m_materialDiffuseUniforms.empty()) {
        for (SemanticUniformList::const_iterator it = m_materialDiffuseUniforms.begin(),
                                                 end = m_materialDiffuseUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, diffuse);
        }
    }
    if (!m_materialEmissiveUniforms.empty()) {
        const Vector4 emissive(em.r, em.g, em.b, 1.0f);
        for (SemanticUniformList::const_iterator it = m_materialEmissiveUniforms.begin(),
                                                 end = m_materialEmissiveUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, emissive);
        }
    }
    if (!m_materialSpecularPowerUniforms.empty()) {
        for (SemanticUniformList::const_iterator it = m_materialSpecularPowerUniforms.begin(),
                                                 end = m_materialSpecularPowerUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, specularPower);
        }
    }
    if (!m_materialSpecularUniforms.empty()) {
        for (SemanticUniformList::const_iterator it = m_materialSpecularUniforms.begin(),
                                                 end = m_materialSpecularUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, specular);
        }
    }
    if (!m_addingDiffuseImageBlendFactorUniforms.empty()) {
        const Vector4 addingDiffuseTextureBlendFactor(0);
        for (SemanticUniformList::const_iterator it = m_addingDiffuseImageBlendFactorUniforms.begin(),
                                                 end = m_addingDiffuseImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, addingDiffuseTextureBlendFactor);
        }
    }
    if (!m_addingSphereImageBlendFactorUniforms.empty()) {
        const Vector4 addingSphereTextureBlendFactor(0);
        for (SemanticUniformList::const_iterator it = m_addingSphereImageBlendFactorUniforms.begin(),
                                                 end = m_addingSphereImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, addingSphereTextureBlendFactor);
        }
    }
    if (!m_multiplyingDiffuseImageBlendFactorUniforms.empty()) {
        const Vector4 multiplyingDiffuseTextureBlendFactor(1);
        for (SemanticUniformList::const_iterator it = m_multiplyingDiffuseImageBlendFactorUniforms.begin(),
                                                 end = m_multiplyingDiffuseImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, multiplyingDiffuseTextureBlendFactor);
        }
    }
    if (!m_multiplyingSphereImageBlendFactorUniforms.empty()) {
        const Vector4 multiplyingSphereTextureBlendFactor(1);
        for (SemanticUniformList::const_iterator it = m_multiplyingSphereImageBlendFactorUniforms.begin(),
                                                 end = m_multiplyingSphereImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, multiplyingSphereTextureBlendFactor);
        }
    }
    if (!m_materialToonColorUniforms.empty()) {
        const Vector4 toonColor(1);
        for (SemanticUniformList::const_iterator it = m_materialToonColorUniforms.begin(),
                                                 end = m_materialToonColorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, toonColor);
        }
    }
    if (const Accessory::Material *material = accessory->findMaterial(materialPtr)) {
        const IImageView *diffuseImage = material->diffuseImage();
        const nanoem_model_material_sphere_map_texture_type_t sphereMapTextureType = material->sphereTextureMapType();
        if (sphereMapTextureType != NANOEM_MODEL_MATERIAL_SPHERE_MAP_TEXTURE_TYPE_NONE) {
            for (SemanticUniformList::const_iterator it = m_sphereImageUniforms.begin(),
                                                     end = m_sphereImageUniforms.end();
                 it != end; ++it) {
                setImageUniform(*it, pass, createOverrideImage(*it, diffuseImage, true));
            }
            writeUniformBuffer("use_texture", pass, 0);
            writeUniformBuffer("use_spheremap", pass, 1);
        }
        else {
            for (SemanticUniformList::const_iterator it = m_diffuseImageUniforms.begin(),
                                                     end = m_diffuseImageUniforms.end();
                 it != end; ++it) {
                setImageUniform(*it, pass, createOverrideImage(*it, diffuseImage, true));
            }
            writeUniformBuffer("use_texture", pass, 1);
            writeUniformBuffer("use_spheremap", pass, 0);
        }
        const bool isAddSphereMap = sphereMapTextureType == NANOEM_MODEL_MATERIAL_SPHERE_MAP_TEXTURE_TYPE_ADD;
        writeUniformBuffer("spadd", pass, isAddSphereMap);
    }
    else {
        writeUniformBuffer("use_texture", pass, 0);
        writeUniformBuffer("use_spheremap", pass, 0);
        writeUniformBuffer("spadd", pass, 0);
    }
    const Vector3 lightColor(project()->globalLight()->color());
    writeUniformBuffer("EgColor", pass, diffuse * Vector4(lightColor - Vector3(0.3f), 1.0f));
    writeUniformBuffer("SpcColor", pass, Vector4(Vector3(specular) * lightColor, specularPower.x));
    writeUniformBuffer("use_toon", pass, 0);
    writeUniformBuffer("use_subtexture", pass, 0);
    writeUniformBuffer("opadd", pass, 0);
}

void
Effect::setMaterialParameters(const nanoem_model_material_t *materialPtr, const String &target, Pass *pass)
{
    nanoem_parameter_assert(materialPtr, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    const model::Material *material = model::Material::cast(materialPtr);
    // MME geometry semantics include PMX material morphs, including opacity used for alpha testing.
    const model::Material::Color mixedColor = material->color();
    if (!m_materialAmbientUniforms.empty()) {
        const Vector4 ambient(mixedColor.m_diffuse, 1);
        for (SemanticUniformList::const_iterator it = m_materialAmbientUniforms.begin(),
                                                 end = m_materialAmbientUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, ambient);
        }
    }
    if (!m_materialDiffuseUniforms.empty()) {
        const Vector4 diffuse(mixedColor.m_diffuse, mixedColor.m_diffuseOpacity);
        for (SemanticUniformList::const_iterator it = m_materialDiffuseUniforms.begin(),
                                                 end = m_materialDiffuseUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, diffuse);
        }
    }
    if (!m_materialEmissiveUniforms.empty()) {
        const Vector4 emissive(mixedColor.m_ambient, 1);
        for (SemanticUniformList::const_iterator it = m_materialEmissiveUniforms.begin(),
                                                 end = m_materialEmissiveUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, emissive);
        }
    }
    if (!m_materialSpecularPowerUniforms.empty()) {
        const Vector4 specularPower(
            glm::abs(mixedColor.m_specularPower) < Constants::kEpsilon ? 1.0f : mixedColor.m_specularPower);
        for (SemanticUniformList::const_iterator it = m_materialSpecularPowerUniforms.begin(),
                                                 end = m_materialSpecularPowerUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, specularPower);
        }
    }
    if (!m_materialSpecularUniforms.empty()) {
        const Vector4 specular(mixedColor.m_specular, 1);
        for (SemanticUniformList::const_iterator it = m_materialSpecularUniforms.begin(),
                                                 end = m_materialSpecularUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, specular);
        }
    }
    const model::Material::Color &addColor = material->add();
    if (!m_addingDiffuseImageBlendFactorUniforms.empty()) {
        const Vector4 addingDiffuseTextureBlendFactor(addColor.m_diffuseTextureBlendFactor);
        for (SemanticUniformList::const_iterator it = m_addingDiffuseImageBlendFactorUniforms.begin(),
                                                 end = m_addingDiffuseImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, addingDiffuseTextureBlendFactor);
        }
        writeUniformBuffer("TexCAdd", pass, addingDiffuseTextureBlendFactor);
    }
    if (!m_addingSphereImageBlendFactorUniforms.empty()) {
        const Vector4 addingSphereTextureBlendFactor(addColor.m_sphereTextureBlendFactor);
        for (SemanticUniformList::const_iterator it = m_addingSphereImageBlendFactorUniforms.begin(),
                                                 end = m_addingSphereImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, addingSphereTextureBlendFactor);
        }
        writeUniformBuffer("SphCAdd", pass, addingSphereTextureBlendFactor);
    }
    const model::Material::Color &mulColor = material->mul();
    if (!m_multiplyingDiffuseImageBlendFactorUniforms.empty()) {
        const Vector4 multiplyingDiffuseTextureBlendFactor(mulColor.m_diffuseTextureBlendFactor);
        for (SemanticUniformList::const_iterator it = m_multiplyingDiffuseImageBlendFactorUniforms.begin(),
                                                 end = m_multiplyingDiffuseImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, multiplyingDiffuseTextureBlendFactor);
        }
        writeUniformBuffer("TexCMul", pass, multiplyingDiffuseTextureBlendFactor);
    }
    if (!m_multiplyingSphereImageBlendFactorUniforms.empty()) {
        const Vector4 multiplyingSphereTextureBlendFactor(mulColor.m_sphereTextureBlendFactor);
        for (SemanticUniformList::const_iterator it = m_multiplyingSphereImageBlendFactorUniforms.begin(),
                                                 end = m_multiplyingSphereImageBlendFactorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, multiplyingSphereTextureBlendFactor);
        }
        writeUniformBuffer("SphCMul", pass, multiplyingSphereTextureBlendFactor);
    }
    if (!m_materialToonColorUniforms.empty()) {
        const Vector4 toonColor(material->toonColor());
        for (SemanticUniformList::const_iterator it = m_materialToonColorUniforms.begin(),
                                                 end = m_materialToonColorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, toonColor);
        }
    }
    if (const IImageView *diffuseImage = material->diffuseImage()) {
        for (SemanticUniformList::const_iterator it = m_diffuseImageUniforms.begin(),
                                                 end = m_diffuseImageUniforms.end();
             it != end; ++it) {
            setImageUniform(*it, pass, createOverrideImage(*it, diffuseImage, true));
        }
    }
    if (const IImageView *sphereImage = material->sphereMapImage()) {
        for (SemanticUniformList::const_iterator it = m_sphereImageUniforms.begin(), end = m_sphereImageUniforms.end();
             it != end; ++it) {
            setImageUniform(*it, pass, createOverrideImage(*it, sphereImage, true));
        }
    }
    if (const IImageView *toonImage = material->toonImage()) {
        if (!m_toonImageUniforms.empty() || target == kPassTypeObjectSelfShadow) {
            for (SemanticUniformList::const_iterator it = m_toonImageUniforms.begin(), end = m_toonImageUniforms.end();
                 it != end; ++it) {
                setImageUniform(*it, pass, createOverrideImage(*it, toonImage, false));
            }
        }
        else if (target == kPassTypeObject) {
            m_firstImageHandle = toonImage->handle();
        }
    }
    const Vector3 lightColor(project()->globalLight()->color());
    const nanoem_model_material_sphere_map_texture_type_t sphereMapTextureType = material->sphereMapImage() != nullptr
        ? nanoemModelMaterialGetSphereMapTextureType(materialPtr)
        : NANOEM_MODEL_MATERIAL_SPHERE_MAP_TEXTURE_TYPE_NONE;
    const bool isAddSphereMap = sphereMapTextureType == NANOEM_MODEL_MATERIAL_SPHERE_MAP_TEXTURE_TYPE_ADD;
    writeUniformBuffer("EgColor", pass,
        glm::clamp(Vector4(mixedColor.m_ambient + mixedColor.m_diffuse * lightColor, mixedColor.m_diffuseOpacity),
            Vector4(0), Vector4(1)));
    writeUniformBuffer("SpcColor", pass, Vector4(mixedColor.m_specular * lightColor, mixedColor.m_specularPower));
    writeUniformBuffer("spadd", pass, isAddSphereMap);
    const bool usingDiffuseTexture = material->diffuseImage() != nullptr;
    writeUniformBuffer("use_texture", pass, usingDiffuseTexture);
    const bool usingSphereMapTexture = sphereMapTextureType != NANOEM_MODEL_MATERIAL_SPHERE_MAP_TEXTURE_TYPE_NONE;
    writeUniformBuffer("use_spheremap", pass, usingSphereMapTexture);
    const bool usingSubTexture = sphereMapTextureType == NANOEM_MODEL_MATERIAL_SPHERE_MAP_TEXTURE_TYPE_SUB_TEXTURE;
    writeUniformBuffer("use_subtexture", pass, usingSubTexture);
    const bool useToonTexture = material->toonImage() != nullptr;
    writeUniformBuffer("use_toon", pass, useToonTexture);
}

void
Effect::setEdgeParameters(const nanoem_model_material_t *materialPtr, nanoem_f32_t edgeSize, Pass *pass)
{
    nanoem_parameter_assert(materialPtr, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    BX_UNUSED_1(edgeSize);
    if (!m_materialEdgeColorUniforms.empty()) {
        const model::Material *material = model::Material::cast(materialPtr);
        const model::Material::Edge &edge = material->edge();
        const Vector4 color(edge.m_color, edge.m_opacity);
        for (SemanticUniformList::const_iterator it = m_materialEdgeColorUniforms.begin(),
                                                 end = m_materialEdgeColorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, color);
        }
    }
}

void
Effect::setShadowParameters(const ILight *light, const ICamera *camera, const Matrix4x4 &world, Pass *pass)
{
    nanoem_parameter_assert(light, "must not be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    if (!m_cameraMatrixUniforms.empty()) {
        Matrix4x4 shadow, view, projection, result;
        light->getShadowTransform(shadow);
        camera->getViewTransform(view, projection);
        shadow = shadow * world;
        for (MatrixUniformMap::const_iterator it = m_cameraMatrixUniforms.begin(), end = m_cameraMatrixUniforms.end();
             it != end; ++it) {
            it->second.multiply(shadow, view, projection, result);
            writeUniformBuffer(it->first, pass, result);
        }
        writeUniformBuffer("matWorld", pass, shadow);
        writeUniformBuffer("matWorldViewProj", pass, projection * view * world);
    }
    if (!m_materialGroundColorUniforms.empty()) {
        const Vector4 color(light->groundShadowColor(), 1.0f + light->isTranslucentGroundShadowEnabled() * -0.5f);
        for (SemanticUniformList::const_iterator it = m_materialGroundColorUniforms.begin(),
                                                 end = m_materialGroundColorUniforms.end();
             it != end; ++it) {
            writeUniformBuffer(*it, pass, color);
        }
    }
}

void
Effect::setShadowMapParameters(const ShadowCamera *shadowCamera, const Matrix4x4 &world, Pass *pass)
{
    nanoem_parameter_assert(shadowCamera, "must NOT be nullptr");
    nanoem_parameter_assert(pass, "must not be nullptr");
    if (!m_lightMatrixUniforms.empty()) {
        Matrix4x4 view, projection, result;
        shadowCamera->getViewProjection(view, projection);
        for (MatrixUniformMap::const_iterator it = m_lightMatrixUniforms.begin(), end = m_lightMatrixUniforms.end();
             it != end; ++it) {
            it->second.multiply(world, view, projection, result);
            writeUniformBuffer(it->first, pass, result);
        }
    }
    if (shadowCamera->isEnabled()) {
        const sg_image shadowMapImage = shadowCamera->colorImage();
        bool sameOutput = m_currentRenderTargetPassDescription.color_attachments[0].image.id == shadowMapImage.id;
        m_firstImageHandle = sameOutput ? m_project->sharedFallbackImage() : shadowMapImage;
    }
}

void
Effect::handleWorldMatrixSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorld, false, false);
}

void
Effect::handleViewMatrixSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeView, false, false);
}

void
Effect::handleProjectMatrixSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeProjection, false, false);
}

void
Effect::handleWorldViewMatrixSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldView, false, false);
}

void
Effect::handleViewProjectMatrixSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeViewProjection, false, false);
}

void
Effect::handleWorldViewProjectionMatrixSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldViewProjection, false, false);
}

void
Effect::handleWorldMatrixSemanticInverse(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorld, true, false);
}

void
Effect::handleViewMatrixSemanticInverse(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeView, true, false);
}

void
Effect::handleProjectMatrixSemanticInverse(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeProjection, true, false);
}

void
Effect::handleWorldViewMatrixSemanticInverse(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldView, true, false);
}

void
Effect::handleViewProjectMatrixSemanticInverse(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeViewProjection, true, false);
}

void
Effect::handleWorldViewProjectionMatrixSemanticInverse(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldViewProjection, true, false);
}
void
Effect::handleWorldMatrixSemanticTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorld, false, true);
}

void
Effect::handleViewMatrixSemanticTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeView, false, true);
}

void
Effect::handleProjectMatrixSemanticTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeProjection, false, true);
}

void
Effect::handleWorldViewMatrixSemanticTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldView, false, true);
}

void
Effect::handleViewProjectMatrixSemanticTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeViewProjection, false, true);
}

void
Effect::handleWorldViewProjectionMatrixSemanticTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldViewProjection, false, true);
}

void
Effect::handleWorldMatrixSemanticInverseTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorld, true, true);
}

void
Effect::handleViewMatrixSemanticInverseTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeView, true, true);
}

void
Effect::handleProjectMatrixSemanticInverseTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeProjection, true, true);
}

void
Effect::handleWorldViewMatrixSemanticInverseTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldView, true, true);
}

void
Effect::handleViewProjectMatrixSemanticInverseTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeViewProjection, true, true);
}

void
Effect::handleWorldViewProjectionMatrixSemanticInverseTranspose(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    self->handleMatrixSemantics(parameter, kMatrixTypeWorldViewProjection, true, true);
}

void
Effect::handleDiffuseSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        if (it != annotations.end()) {
            const String &name = parameter.m_name;
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectGeometryValueLiteral)) {
                self->m_materialDiffuseUniforms.insert(name);
            }
            else if (StringUtils::equals(value.c_str(), kObjectLightValueLiteral)) {
                self->m_lightDiffuseUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->addMissingParameterKeyError(kObjectKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleAmbientSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        if (it != annotations.end()) {
            const String &name = parameter.m_name;
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectGeometryValueLiteral)) {
                self->m_materialAmbientUniforms.insert(name);
            }
            else if (StringUtils::equals(value.c_str(), kObjectLightValueLiteral)) {
                self->m_lightAmbientUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->addMissingParameterKeyError(kObjectKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleEmissiveSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectGeometryValueLiteral)) {
                const String &name = parameter.m_name;
                self->m_materialEmissiveUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->addMissingParameterKeyError(kObjectKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleSpecularSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        if (it != annotations.end()) {
            const String &name = parameter.m_name;
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectGeometryValueLiteral)) {
                self->m_materialSpecularUniforms.insert(name);
            }
            else if (StringUtils::equals(value.c_str(), kObjectLightValueLiteral)) {
                self->m_lightSpecularUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->addMissingParameterKeyError(kObjectKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleSpecularPowerSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        const String &name = parameter.m_name;
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectGeometryValueLiteral)) {
                self->m_materialSpecularPowerUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->m_materialSpecularPowerUniforms.insert(name);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat, parameter);
    }
}

void
Effect::handleToonColorSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        const String &name = parameter.m_name;
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectGeometryValueLiteral)) {
                self->m_materialToonColorUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->m_materialToonColorUniforms.insert(name);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleEdgeColorSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        const String &name = parameter.m_name;
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectGeometryValueLiteral)) {
                self->m_materialEdgeColorUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->m_materialEdgeColorUniforms.insert(name);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleGroundShadowColorSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_materialGroundColorUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handlePositionSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        if (it != annotations.end()) {
            const String &name = parameter.m_name;
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectLightValueLiteral)) {
                self->m_lightPositionUniforms.insert(name);
            }
            else if (StringUtils::equals(value.c_str(), kObjectCameraValueLiteral)) {
                self->m_cameraPositionUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->addMissingParameterKeyError(kObjectKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleDirectionSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kObjectKeyLiteral);
        if (it != annotations.end()) {
            const String &name = parameter.m_name;
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kObjectLightValueLiteral)) {
                self->m_lightDirectionUniforms.insert(name);
            }
            else if (StringUtils::equals(value.c_str(), kObjectCameraValueLiteral)) {
                self->m_cameraDirectionUniforms.insert(name);
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        else {
            self->addMissingParameterKeyError(kObjectKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleMaterialTextureSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    const ParameterType parameterType = parameter.m_type;
    if (parameterType == kParameterTypeTexture || parameterType == kParameterTypeTexture2D) {
        self->m_diffuseImageUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeTexture, parameter);
    }
}

void
Effect::handleMaterailSphereMapSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    const ParameterType parameterType = parameter.m_type;
    if (parameterType == kParameterTypeTexture || parameterType == kParameterTypeTexture2D) {
        self->m_sphereImageUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeTexture, parameter);
    }
}

void
Effect::handleMaterialToonTextureSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    const ParameterType parameterType = parameter.m_type;
    if (parameterType == kParameterTypeTexture || parameterType == kParameterTypeTexture2D) {
        self->m_toonImageUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeTexture, parameter);
    }
}

void
Effect::handleAddingTextureSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_addingDiffuseImageBlendFactorUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleMultiplyingTextureSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_multiplyingDiffuseImageBlendFactorUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleAddingSphereTextureSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_addingSphereImageBlendFactorUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleMultiplyingSphereTextureSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_multiplyingSphereImageBlendFactorUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleViewportPixelSizeSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_viewportPixelUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleTimeSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kSyncInEditModeKeyLiteral);
        const String &name = parameter.m_name;
        if (it != annotations.end()) {
            if (it->second.m_bool) {
                self->m_timeUniforms.insert(name);
                return;
            }
        }
        self->m_systemTimeUniforms.insert(name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat, parameter);
    }
}

void
Effect::handleElapsedTimeSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat) {
        const AnnotationMap &annotations = parameter.m_annotations;
        const AnnotationMap::const_iterator it = annotations.findAnnotation(kSyncInEditModeKeyLiteral);
        const String &name = parameter.m_name;
        if (it != annotations.end()) {
            if (it->second.m_bool) {
                self->m_elapsedTimeUniforms.insert(name);
                return;
            }
        }
        self->m_elapsedSystemTimeUniforms.insert(name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat, parameter);
    }
}

void
Effect::handleMousePositionSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_mousePositionUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleLeftMouseDownSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_leftMouseDownUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleMiddleMouseDownSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_middleMouseDownUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleRightMouseDownSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        self->m_rightMouseDownUniforms.insert(parameter.m_name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleControlObjectSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    const AnnotationMap &annotations = parameter.m_annotations;
    AnnotationMap::const_iterator it = annotations.findAnnotation(kNameKeyLiteral);
    if (it != annotations.end()) {
        ControlObjectTarget target(it->second.m_string, parameter.m_type);
        AnnotationMap::const_iterator it2 = annotations.findAnnotation(kItemKeyLiteral);
        if (it2 != parameter.m_annotations.end()) {
            target.m_item = it2->second.m_string;
        }
        const String &parameterName = parameter.m_name;
        self->m_controlObjectTargets.insert(tinystl::make_pair(parameterName, target));
        self->m_controlObjectUniforms.insert(parameterName);
    }
    else {
        self->addMissingParameterKeyError(kNameKeyLiteral, parameter);
    }
}

void
Effect::handleRenderColorTargetSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    const ParameterType parameterType = parameter.m_type;
    if (parameterType == kParameterTypeTexture || parameterType == kParameterTypeTexture2D) {
        const String &name = parameter.m_name;
        Project *project = self->m_project;
        RenderTargetColorImageContainer *sharedContainer = project->findSharedRenderTargetImageContainer(name, nullptr),
                                        *container = nanoem_new(RenderTargetColorImageContainer(name));
        if (sharedContainer) {
            container->share(sharedContainer);
        }
        else {
            Vector2 scaleFactor(1);
            const AnnotationMap &annotations = parameter.m_annotations;
            const Vector4 size(constrainMetalEffectRenderTargetSize(
                self->determineImageSize(annotations, self->scaledViewportImageSize(Vector2(1)), scaleFactor)));
            const sg_pixel_format format =
                self->determineColorTargetFormat(annotations, self->m_project->viewportPixelFormat());
            const int numMipLevels =
                constrainMetalEffectRenderTargetMipLevels(self->determineMipLevels(annotations, 1), format);
            // Shared attachments can switch between MRT slots and RT0 in an offscreen pass.
            // Match its single-sample depth by default, unless the effect opts into MSAA.
            bool enableAA = !parameter.m_shared && RenderTargetColorImageContainer::kAntialiasEnabled;
            AnnotationMap::const_iterator it2 = annotations.findAnnotation(kAntiAliasKeyLiteral);
            if (it2 != annotations.end()) {
                enableAA = it2->second.toBool();
            }
            // The scene is already resolved before postprocessing. Private fullscreen targets
            // need one sample per pixel. Shared and offscreen targets can still receive geometry.
            if (!parameter.m_shared && self->scriptOrder() == kScriptOrderTypePostProcess &&
                project->isEffectResolveChainEnabled()) {
                enableAA = false;
            }
            enableAA = enableAA && (!sg::is_backend_metal(sg::query_backend()) || sg::query_pixelformat(format).msaa);
            container->setAntialiasEnabled(enableAA);
            self->setNormalizedColorImageContainer(parameter.m_name, numMipLevels, container);
            int sampleCount = resolveMMEEffectRenderTargetSampleCount(project, enableAA);
            container->create(self, size, scaleFactor, numMipLevels, sampleCount, format);
            if (parameter.m_shared) {
                project->setSharedRenderTargetImageContainer(name, self, container);
            }
        }
        self->m_drawableNamedRenderTargetColorImages[nullptr].insert(tinystl::make_pair(name, container));
        self->m_renderTargetColorUniforms.insert(name);
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeTexture, parameter);
    }
}

void
Effect::handleRenderDepthStencilTargetSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    const ParameterType parameterType = parameter.m_type;
    if (parameterType == kParameterTypeTexture || parameterType == kParameterTypeTexture2D) {
        Vector2 scaleFactor(1);
        const AnnotationMap &annotations = parameter.m_annotations;
        const Vector4 size(constrainMetalEffectRenderTargetSize(
            self->determineImageSize(annotations, self->scaledViewportImageSize(Vector2(1)), scaleFactor)));
        const sg_pixel_format format =
            self->determineDepthStencilPixelFormat(annotations, SG_PIXELFORMAT_DEPTH_STENCIL);
        // Named depth follows the bound color target, including its sample count.
        const int numMipLevels = 1;
        const String &name = parameter.m_name;
        bool enableAA = RenderTargetColorImageContainer::kAntialiasEnabled &&
            !(self->scriptOrder() == kScriptOrderTypePostProcess && self->m_project->isEffectResolveChainEnabled());
        RenderTargetDepthStencilImageContainer *container = nanoem_new(RenderTargetDepthStencilImageContainer(name));
        ImageDescriptionMap::const_iterator it = self->m_imageDescriptions.find(parameter.m_name);
        if (it != self->m_imageDescriptions.end()) {
            container->setImageDescription(it->second);
        }
        int sampleCount = resolveMMEEffectRenderTargetSampleCount(self->m_project, enableAA);
        container->configure(size, scaleFactor, numMipLevels, sampleCount, format);
        self->m_renderTargetDepthStencilUniforms.insert(name);
        self->m_renderTargetDepthStencilImages.insert(tinystl::make_pair(name, container));
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeTexture, parameter);
    }
}

void
Effect::handleAnimatedTextureSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress &progress)
{
    const ParameterType parameterType = parameter.m_type;
    if (parameterType == kParameterTypeTexture || parameterType == kParameterTypeTexture2D) {
        const AnnotationMap &annotations = parameter.m_annotations;
        AnnotationMap::const_iterator it = annotations.findAnnotation(kResourceNameKeyLiteral);
        if (it != annotations.end()) {
            AnnotationMap::const_iterator it2 = annotations.findAnnotation(kSeekVariableKeyLiteral);
            String seekVariable;
            if (it2 != annotations.end()) {
                seekVariable = it2->second.m_string;
            }
            const nanoem_f32_t offset = annotations.floatAnnotation(kOffsetKeyLiteral, 0.0f),
                               speed = annotations.floatAnnotation(kSpeedKeyLiteral, 1.0f);
            Error error;
            String filename;
            FileUtils::canonicalizePathSeparator(it->second.m_string.c_str(), filename);
            const URI &fileURI = effect::resolveEffectImageURI(self->fileURI(), filename);
            image::APNG *animation = nullptr;
            FileReaderScope scope(self->m_project->translator());
            if (scope.open(fileURI, error)) {
                animation = ImageLoader::decodeAPNG(scope.reader(), error);
            }
            if (animation) {
                const String &name = parameter.m_name;
                AnimatedImageContainer *container =
                    nanoem_new(AnimatedImageContainer(name, seekVariable, animation, offset, speed));
                container->create();
                self->m_animatedTextureImages.insert(tinystl::make_pair(name, container));
                self->m_animatedTextureUniforms.insert(name);
            }
            else {
                IEventPublisher *eventPublisher = self->m_project->eventPublisher();
                error.notify(eventPublisher);
                Error innerError;
                self->createImageResourceFromArchive(parameter, nullptr, progress, innerError);
                innerError.notify(eventPublisher);
            }
        }
        else {
            self->addMissingParameterKeyError(kObjectKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeTexture, parameter);
    }
}

void
Effect::handleOffscreenRenderTargetSemantic(
    Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    const ParameterType parameterType = parameter.m_type;
    if (parameterType == kParameterTypeTexture || parameterType == kParameterTypeTexture2D) {
        const String &name = parameter.m_name;
        Project *project = self->m_project;
        RenderTargetColorImageContainer *sharedContainer = project->findSharedRenderTargetImageContainer(name, nullptr);
        OffscreenRenderTargetImageContainer *container = nanoem_new(OffscreenRenderTargetImageContainer(name));
        // An unqualified declaration owns its target even when a parent
        // exports a shared texture with the same name (e.g. cascaded shadows).
        if (parameter.m_shared && sharedContainer) {
            container->share(sharedContainer);
        }
        else {
            Vector2 scaleFactor(1);
            const AnnotationMap &annotations = parameter.m_annotations;
            const Vector4 size(constrainMetalEffectRenderTargetSize(
                self->determineImageSize(annotations, self->scaledViewportImageSize(Vector2(1)), scaleFactor)));
            const sg_pixel_format format = self->determineColorTargetFormat(annotations, SG_PIXELFORMAT_RGBA8);
            const int numMipLevels =
                constrainMetalEffectRenderTargetMipLevels(self->determineMipLevels(annotations, 1), format);
            AnnotationMap::const_iterator it;
            String description;
            Vector4 clearColor(Constants::kZeroV3, 1.0f);
            bool enableAA = false;
            it = annotations.findAnnotation(kClearColorKeyLiteral);
            if (it != annotations.end()) {
                clearColor = glm::clamp(it->second.m_vector, 0.0f, 1.0f);
            }
            nanoem_f32_t clearDepth = glm::clamp(annotations.floatAnnotation(kClearDepthKeyLiteral, 1.0f), 0.0f, 1.0f);
            it = annotations.findAnnotation(kAntiAliasKeyLiteral);
            if (it != annotations.end()) {
                enableAA = it->second.toBool();
            }
            it = annotations.findAnnotation(kDescriptionKeyLiteral);
            if (it != annotations.end()) {
                description = it->second.m_string;
            }
            OffscreenRenderTargetOption option(parameter.m_name, description, clearColor, clearDepth);
            it = annotations.findAnnotation(kDefaultEffectKeyLiteral);
            if (it != annotations.end()) {
                MutableString newValueString;
                StringUtils::copyString(it->second.m_string, newValueString);
                char *ptr = newValueString.data();
                while (char *p = StringUtils::indexOf(ptr, ';')) {
                    *p = '\0';
                    if (char *q = StringUtils::indexOf(ptr, '=')) {
                        *q = '\0';
                        q += 1;
                        option.m_conditions.push_back(
                            tinystl::make_pair(StringUtils::skipWhiteSpaces(ptr), StringUtils::skipWhiteSpaces(q)));
                    }
                    ptr = p + 1;
                }
                if (char *q = StringUtils::indexOf(ptr, '=')) {
                    *q = '\0';
                    q += 1;
                    option.m_conditions.push_back(
                        tinystl::make_pair(StringUtils::skipWhiteSpaces(ptr), StringUtils::skipWhiteSpaces(q)));
                }
            }
            enableAA = enableAA && (!sg::is_backend_metal(sg::query_backend()) || sg::query_pixelformat(format).msaa);
            container->setAntialiasEnabled(enableAA);
            self->setNormalizedColorImageContainer(parameter.m_name, numMipLevels, container);
            int sampleCount = resolveMMEEffectRenderTargetSampleCount(project, enableAA);
            container->create(self, size, scaleFactor, numMipLevels, sampleCount, format);
            self->m_offscreenRenderTargetOptions.insert(tinystl::make_pair(name, option));
            if (parameter.m_shared) {
                project->setSharedRenderTargetImageContainer(name, self, container);
            }
        }
        self->m_offscreenRenderTargetUniforms.insert(name);
        self->m_offscreenRenderTargetImages.insert(tinystl::make_pair(name, container));
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeTexture, parameter);
    }
}

void
Effect::handleTextureValueSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat4) {
        AnnotationMap::const_iterator it = parameter.m_annotations.findAnnotation(kResourceNameKeyLiteral);
        if (it == parameter.m_annotations.end()) {
            it = parameter.m_annotations.findAnnotation(kTextureNameKeyLiteral);
        }
        if (it != parameter.m_annotations.end()) {
            self->m_textureValueTargets.insert(tinystl::make_pair(parameter.m_name, it->second.m_string));
        }
        else {
            self->addMissingParameterKeyError(kTextureNameKeyLiteral, parameter);
        }
    }
    else {
        self->addInvalidParameterTypeError(kParameterTypeFloat4, parameter);
    }
}

void
Effect::handleStandardsGlobalSemantic(Effect *self, const TypedSemanticParameter &parameter, Progress & /* progress */)
{
    if (parameter.m_type == kParameterTypeFloat) {
        const AnnotationMap &annotations = parameter.m_annotations;
        AnnotationMap::const_iterator it;
        it = annotations.findAnnotation(kScriptOutputKeyLiteral);
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kScriptOutputColorValueLiteral)) {
                self->m_scriptOutput = value;
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        it = annotations.findAnnotation(kScriptClassKeyLiteral);
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kScriptClassObjectValueLiteral)) {
                self->m_scriptClass = kScriptClassTypeObject;
            }
            else if (StringUtils::equals(value.c_str(), kScriptClassSceneValueLiteral)) {
                self->m_scriptClass = kScriptClassTypeScene;
            }
            else if (StringUtils::equals(value.c_str(), kScriptClassSceneObjectValueLiteral)) {
                self->m_scriptClass = kScriptClassTypeSceneObject;
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        it = annotations.findAnnotation(kScriptOrderKeyLiteral);
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            if (StringUtils::equals(value.c_str(), kScriptOrderStandardValueLiteral)) {
                self->m_scriptOrder = kScriptOrderTypeStandard;
            }
            else if (StringUtils::equals(value.c_str(), kScriptOrderPostProcessValueLiteral)) {
                self->m_scriptOrder = kScriptOrderTypePostProcess;
            }
            else if (StringUtils::equals(value.c_str(), kScriptOrderPreProcessValueLiteral)) {
                self->m_scriptOrder = kScriptOrderTypePreProcess;
            }
            else {
                self->addInvalidParameterValueError(value, parameter);
            }
        }
        it = annotations.findAnnotation(kScriptKeyLiteral);
        if (it != annotations.end()) {
            const String &value = it->second.m_string;
            Effect::parseScript(value, self->m_standardScript);
        }
    }
    else {
        self->addMissingParameterKeyError(kNameKeyLiteral, parameter);
    }
}

sg_image_type
Effect::determineImageType(const AnnotationMap &annotations)
{
    AnnotationMap::const_iterator it = annotations.findAnnotation(kResourceTypeKeyLiteral);
    sg_image_type type = _SG_IMAGETYPE_DEFAULT;
    if (it != annotations.end()) {
        const String &value = it->second.m_string;
        if (StringUtils::equals(value.c_str(), kResourceType1DValueLiteral)) {
            type = SG_IMAGETYPE_2D;
        }
        else if (StringUtils::equals(value.c_str(), kResourceType2DValueLiteral)) {
            type = SG_IMAGETYPE_2D;
        }
        else if (StringUtils::equals(value.c_str(), kResourceType3DValueLiteral)) {
            type = SG_IMAGETYPE_3D;
        }
        else if (StringUtils::equals(value.c_str(), kResourceTypeCubeValueLiteral)) {
            type = SG_IMAGETYPE_CUBE;
        }
    }
    return type;
}

sg_image_type
Effect::determineImageType(const AnnotationMap &annotations, ParameterType parameterType)
{
    sg_image_type type = _SG_IMAGETYPE_DEFAULT;
    if (parameterType >= kParameterTypeTexture1D && parameterType <= kParameterTypeTextureCube) {
        switch (parameterType) {
        case kParameterTypeTexture1D:
        case kParameterTypeTexture2D:
            type = SG_IMAGETYPE_2D;
            break;
        case kParameterTypeTexture3D:
            type = SG_IMAGETYPE_3D;
            break;
        case kParameterTypeTextureCube:
            type = SG_IMAGETYPE_CUBE;
            break;
        default:
            break;
        }
    }
    else {
        type = determineImageType(annotations);
    }
    return type;
}

int
Effect::determineMipLevels(const AnnotationMap &annotations, int defaultLevel)
{
    AnnotationMap::const_iterator it = annotations.findAnnotation(kMiplevelsKeyLiteral);
    if (it == annotations.end()) {
        it = annotations.findAnnotation(kLevelsKeyLiteral);
    }
    // Zero requests the complete chain. Its length depends on the decoded
    // image or the current viewport, not the placeholder dimensions.
    const int value = it != annotations.end() ? it->second.toInt() : defaultLevel;
    return value > 0 ? glm::min(value, int(SG_MAX_MIPMAPS)) : int(SG_MAX_MIPMAPS);
}

const Effect::NamedRenderTargetColorImageContainerMap *
Effect::findNamedRenderTargetColorImageContainerMap(const IDrawable *drawable) const
{
    const NamedRenderTargetColorImageContainerMap *result = nullptr;
    DrawableNamedRenderTargetColorImageContainerMap::const_iterator it =
        m_drawableNamedRenderTargetColorImages.find(drawable);
    if (it != m_drawableNamedRenderTargetColorImages.end() && !it->second.empty()) {
        result = &it->second;
    }
    else {
        static const NamedRenderTargetColorImageContainerMap kNullMap;
        it = m_drawableNamedRenderTargetColorImages.find(nullptr);
        result = it != m_drawableNamedRenderTargetColorImages.end() ? &it->second : &kNullMap;
    }
    return result;
}

effect::Technique *
Effect::matchAccessoryTechnique(const String &passType, nanoem_rsize_t numMaterials, nanoem_rsize_t materialIndex,
    const nanodxm_material_t *material, const Accessory *accessory) const
{
    const auto it = m_techniqueByPassTypes.find(passType);
    if (it != m_techniqueByPassTypes.end()) {
        MaterialIndexSet subset;
        const Accessory::Material *materialPtr = accessory->findMaterial(material);
        for (effect::Technique *technique : it->second) {
            subset.clear();
            parseSubset(technique->subset(), numMaterials, subset);
            const bool matchSubset =
                subset.empty() || subset.find(Inline::saturateInt32(materialIndex)) != subset.end();
            if (matchSubset && technique->match(materialPtr)) {
                return technique;
            }
        }
    }
    return nullptr;
}

effect::Technique *
Effect::internalFindTechnique(const String &passType, nanoem_rsize_t numMaterials, nanoem_rsize_t materialIndex,
    const nanodxm_material_t *material, Accessory *accessory)
{
    effect::Technique *technique = matchAccessoryTechnique(passType, numMaterials, materialIndex, material, accessory);
    if (technique) {
        sg_pipeline_desc &desc = technique->mutablePipelineDescription();
        Accessory::setStandardPipelineDescription(desc);
        desc.face_winding = SG_FACEWINDING_CCW;
        desc.cull_mode = SG_CULLMODE_NONE;
        // X files store opacity in the diffuse color. Emissive has only RGB.
        const bool translucent = nanodxmMaterialGetDiffuse(material).a * accessory->opacity() < 1.0f;
        desc.colors[0].blend.enabled = translucent && m_scriptOrder == kScriptOrderTypeStandard &&
            (passType == kPassTypeObject || passType == kPassTypeObjectSelfShadow) &&
            !m_project->isOffscreenRenderPassActive();
        desc.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
        if (passType == kPassTypeZplot) {
            m_project->setCurrentRenderPass(m_project->shadowCamera()->pass());
        }
        else if (passType == kPassTypeShadow) {
            Project::setShadowDepthStencilState(desc.depth, desc.stencil);
        }
        else if (!translucent) {
            desc.cull_mode = SG_CULLMODE_BACK;
        }
        resetPassDescription();
    }
    return technique;
}

effect::Technique *
Effect::internalFindTechnique(
    const String &passType, nanoem_rsize_t numMaterials, const nanoem_model_material_t *material)
{
    TechniqueListMap::const_iterator it = m_techniqueByPassTypes.find(passType);
    effect::Technique *foundTechnique = nullptr;
    if (it != m_techniqueByPassTypes.end()) {
        tinystl::unordered_set<int, TinySTLAllocator> subset;
        const int materialIndex = model::Material::index(material);
        const TechniqueList &techniques = it->second;
        for (TechniqueList::const_iterator it2 = techniques.begin(), end2 = techniques.end(); it2 != end2; ++it2) {
            effect::Technique *technique = *it2;
            subset.clear();
            parseSubset(technique->subset(), numMaterials, subset);
            const bool matchSubset = subset.empty() || subset.find(materialIndex) != subset.end();
            if (matchSubset && technique->match(material)) {
                sg_pipeline_desc &desc = technique->mutablePipelineDescription();
                const bool isEdge = passType == kPassTypeEdge;
                // MME model color passes inherit source-alpha blending even for opaque PMX
                // materials: their diffuse texture may mask a second, coplanar layer.
                sg_blend_state &blend = desc.colors[0].blend;
                blend = {};
                blend.enabled = (passType == kPassTypeObject || passType == kPassTypeObjectSelfShadow) &&
                    !m_diffuseImageUniforms.empty();
                if (blend.enabled && m_project->isOffscreenRenderPassActive()) {
                    // Offscreen masks are sampled again. Accumulate coverage as As + Ad * (1 - As)
                    // so a translucent texel cannot punch a hole in an opaque layer behind it.
                    blend.src_factor_alpha = SG_BLENDFACTOR_ONE;
                    blend.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                }
                if (isEdge) {
                    Model::setEdgePipelineDescription(desc);
                    desc.cull_mode = SG_CULLMODE_FRONT;
                }
                else {
                    Model::setStandardPipelineDescription(desc);
                    desc.cull_mode =
                        nanoemModelMaterialIsCullingDisabled(material) ? SG_CULLMODE_NONE : SG_CULLMODE_BACK;
                }
                desc.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
                if (nanoemModelMaterialIsPointDrawEnabled(material)) {
                    desc.primitive_type = SG_PRIMITIVETYPE_POINTS;
                }
                else if (nanoemModelMaterialIsLineDrawEnabled(material)) {
                    desc.primitive_type = SG_PRIMITIVETYPE_LINES;
                }
                if (passType == kPassTypeZplot) {
                    m_project->setCurrentRenderPass(m_project->shadowCamera()->pass());
                }
                else if (passType == kPassTypeShadow) {
                    Project::setShadowDepthStencilState(desc.depth, desc.stencil);
                }
                resetPassDescription();
                foundTechnique = technique;
                break;
            }
        }
    }
    return foundTechnique;
}

IEffect::ImageResourceParameter
Effect::createImageResourceParameter(const TypedSemanticParameter &parameter) const
{
    return createImageResourceParameter(parameter, URI(), String());
}

IEffect::ImageResourceParameter
Effect::createImageResourceParameter(
    const TypedSemanticParameter &parameter, const URI &fileURI, const String &filename) const
{
    Vector2 scaleFactor(0);
    const AnnotationMap &annotations = parameter.m_annotations;
    const Vector4 size(determineImageSize(annotations, Vector4(64, 64, 1, 0), scaleFactor));
    sg_image_desc desc;
    Inline::clearZeroMemory(desc);
    ImageDescriptionMap::const_iterator it2 = m_imageDescriptions.find(parameter.m_name);
    if (it2 != m_imageDescriptions.end()) {
        desc = it2->second;
    }
    const Vector3SI32 imageSize(size);
    desc.width = imageSize.x;
    desc.height = imageSize.y;
    desc.num_slices = imageSize.z;
    const sg_pixel_format defaultPixelFormat =
        desc.pixel_format != _SG_PIXELFORMAT_DEFAULT ? desc.pixel_format : SG_PIXELFORMAT_RGBA8;
    desc.pixel_format = determinePixelFormat(annotations, defaultPixelFormat);
    desc.type = determineImageType(annotations, parameter.m_type);
    if (desc.num_mipmaps == 0) {
        desc.num_mipmaps = determineMipLevels(annotations, SG_MAX_MIPMAPS);
    }
    constrainMetalEffectTextureMipLevels(desc);
    return ImageResourceParameter(parameter.m_name, fileURI, filename, desc, parameter.m_shared);
}

void
Effect::createBlankImageResource(const TypedSemanticParameter &parameter)
{
    ImageResourceParameter resourceParameter(createImageResourceParameter(parameter));
    resourceParameter.m_desc.num_mipmaps = 1;
    resourceParameter.m_desc.usage = SG_USAGE_DYNAMIC;
    RenderState::normalizeMinFilter(resourceParameter.m_desc.min_filter);
    registerImageResource(sg::make_image(&resourceParameter.m_desc), resourceParameter);
}

void
Effect::createImageResourceFromArchive(
    const TypedSemanticParameter &parameter, const Archiver *archiver, Progress &progress, Error &error)
{
    const AnnotationMap &annotations = parameter.m_annotations;
    AnnotationMap::const_iterator it = annotations.findAnnotation("ResourceName");
    if (it != annotations.end()) {
        createImageResourceFromArchive(it->second.m_string, parameter, archiver, progress, error);
    }
    else {
        createBlankImageResource(parameter);
    }
}

void
Effect::createImageResourceFromArchive(const String &name, const TypedSemanticParameter &parameter,
    const Archiver *archiver, Progress &progress, Error &error)
{
    String filename;
    FileUtils::canonicalizePathSeparator(name.c_str(), filename);
    const URI &imageURI = effect::resolveEffectImageURI(fileURI(), filename);
    if (archiver && Project::isArchiveURI(imageURI)) {
        const URI &resolvedURI = m_project->resolveFileURI(imageURI);
        Archiver::Entry entry;
        ByteArray bytes;
        if (!progress.tryLoadingItem(imageURI)) {
            error = Error::cancelled();
        }
        else if (archiver->findEntry(resolvedURI.fragment(), entry, error) && archiver->extract(entry, bytes, error)) {
            const ImageResourceParameter resourceParameter(createImageResourceParameter(parameter, imageURI, filename));
            decodeImageData(bytes, resourceParameter, error);
        }
    }
    else if (FileUtils::exists(imageURI)) {
        FileReaderScope scope(m_project->translator());
        if (!progress.tryLoadingItem(imageURI)) {
            error = Error::cancelled();
        }
        else if (scope.open(imageURI, error)) {
            ByteArray bytes;
            FileUtils::read(scope, bytes, error);
            if (!error.hasReason()) {
                const ImageResourceParameter resourceParameter(
                    createImageResourceParameter(parameter, imageURI, filename));
                decodeImageData(bytes, resourceParameter, error);
            }
        }
    }
    else {
        m_logger->log("Image \"%s\" of \"%s\" in \"%s\" cannot be loaded", name.c_str(),
            imageURI.absolutePathConstString(), nameConstString());
    }
}

void
Effect::registerImageResource(sg_image image, const ImageResourceParameter &parameter)
{
    const String &name = parameter.m_name;
    setImageLabel(image, name);
    m_textureResourceUniforms.insert(name);
    m_resourceImages.insert(tinystl::make_pair(name, image));
    m_imageResources.push_back(parameter);
    RenderTargetColorImageContainer *sharedContainer = m_project->findSharedRenderTargetImageContainer(name, nullptr);
    if (sharedContainer && parameter.m_shared) {
        sharedContainer->setColorImageHandle(image);
    }
}

sg_image
Effect::createOverrideImage(const String &name, const IImageView *image, bool mipmap)
{
    ImageDescriptionMap::const_iterator it = m_imageDescriptions.find(name);
    sg_image handle = image->handle();
    if (it != m_imageDescriptions.end()) {
        const sg_image_desc originImageDescription(image->description());
        bx::HashMurmur2A hash;
        hash.begin();
        hash.add(name.c_str(), Inline::saturateInt32(name.size()));
        hash.add(handle);
        const nanoem_u32_t key = hash.end();
        OverridenImageHandleMap::const_iterator it2 = m_overridenImageHandles.find(key);
        if (it2 != m_overridenImageHandles.end()) {
            handle = it2->second;
        }
        else if (originImageDescription.width > 0 && originImageDescription.height > 0) {
            const sg_image_desc &overridenImageDescription = it->second;
            sg_image_desc imageDescription(originImageDescription);
            imageDescription.pixel_format =
                resolveTexturePixelFormat(originImageDescription.pixel_format, overridenImageDescription.pixel_format);
            const sg_filter minFilterValue = overridenImageDescription.min_filter;
            const int numMipmaps = overridenImageDescription.num_mipmaps;
            if (mipmap && m_project->isMipmapEnabled() && numMipmaps != 1 && imageDescription.num_mipmaps > 1) {
                switch (minFilterValue) {
                case SG_FILTER_LINEAR: {
                    imageDescription.min_filter = SG_FILTER_LINEAR_MIPMAP_LINEAR;
                    break;
                }
                case SG_FILTER_NEAREST: {
                    imageDescription.min_filter = SG_FILTER_NEAREST_MIPMAP_NEAREST;
                    break;
                }
                case SG_FILTER_LINEAR_MIPMAP_LINEAR:
                case SG_FILTER_LINEAR_MIPMAP_NEAREST:
                case SG_FILTER_NEAREST_MIPMAP_LINEAR:
                case SG_FILTER_NEAREST_MIPMAP_NEAREST: {
                    imageDescription.min_filter = minFilterValue;
                    break;
                }
                default:
                    break;
                }
            }
            else {
                imageDescription.min_filter = minFilterValue;
                RenderState::normalizeMinFilter(imageDescription.min_filter);
                imageDescription.num_mipmaps = 1;
            }
            imageDescription.mag_filter = overridenImageDescription.mag_filter;
            imageDescription.wrap_u = overridenImageDescription.wrap_u;
            imageDescription.wrap_v = overridenImageDescription.wrap_v;
            char suffix[Inline::kMarkerStringLength], label[Inline::kMarkerStringLength];
            StringUtils::format(suffix, sizeof(suffix), "%s/%s", name.c_str(), image->filenameConstString());
            if (Inline::isDebugLabelEnabled()) {
                StringUtils::format(label, sizeof(label), "Effects/%s/%s", nameConstString(), suffix);
                imageDescription.label = label;
            }
            sg_image view = { SG_INVALID_ID };
            if (sg::make_image_view && sg::query_backend() == SG_BACKEND_D3D11) {
                view = sg::make_image_view(handle, &imageDescription);
            }
            handle = view.id != SG_INVALID_ID ? view : sg::make_image(&imageDescription);
            setImageLabel(handle, suffix);
            m_overridenImageHandles.insert(tinystl::make_pair(key, handle));
        }
    }
    return handle;
}

namespace {
/* dx9rt authoritative D3DFMT lookup with the FMT_/D3DFMT_ prefix variants stripped,
   so format resolution matches the dx9rt pixel format table exactly */
sg_pixel_format
resolveDX9PixelFormat(const String &name, sg_pixel_format defaultFormat) NANOEM_DECL_NOEXCEPT
{
    static const char *kPrefixes[] = { "", "FMT_", "D3DFMT_" };
    for (size_t i = 0; i < BX_COUNTOF(kPrefixes); i++) {
        const size_t length = StringUtils::length(kPrefixes[i]);
        if (name.size() > length && strncmp(name.c_str(), kPrefixes[i], length) == 0) {
            const dx9rt::PixelFormatResult result = dx9rt::pixelFormatFromName(name.c_str() + length);
            if (result.isValid()) {
                return result.format;
            }
        }
    }
    return defaultFormat;
}
} /* namespace anonymous */

sg_pixel_format
Effect::determinePixelFormat(const AnnotationMap &annotations, sg_pixel_format defaultFormat) const NANOEM_DECL_NOEXCEPT
{
    AnnotationMap::const_iterator it = annotations.findAnnotation(kFormatKeyLiteral);
    sg_pixel_format choosedFormat = defaultFormat;
    if (it != annotations.end()) {
        ImageFormatMap::const_iterator it2 = m_imageFormats.find(it->second.m_string);
        choosedFormat = it2 != m_imageFormats.end() ? it2->second : defaultFormat;
        if (choosedFormat == defaultFormat && effect::isDX9RuntimeEffectEnabled()) {
            choosedFormat = resolveDX9PixelFormat(it->second.m_string, defaultFormat);
        }
    }
    return choosedFormat;
}

sg_pixel_format
Effect::determineColorTargetFormat(const AnnotationMap &annotations, sg_pixel_format defaultFormat) const NANOEM_DECL_NOEXCEPT
{
    // A red-only render target drops COLOR.a on write and reads back 1 for .a.
    // Keep an alpha channel for D3D9 alpha masks. Uploaded image data retains
    // its original byte layout and luminance-only targets stay single channel.
    const auto it = annotations.findAnnotation(kFormatKeyLiteral);
    if (it != annotations.end()) {
        const char *name = it->second.m_string.c_str();
        if (StringUtils::hasPrefix(name, "D3DFMT_")) {
            name += sizeof("D3DFMT_") - 1;
        }
        else if (StringUtils::hasPrefix(name, "FMT_")) {
            name += sizeof("FMT_") - 1;
        }
        if (StringUtils::equalsIgnoreCase(name, "A8") || StringUtils::equalsIgnoreCase(name, "A1") ||
            StringUtils::equalsIgnoreCase(name, "A8L8")) {
            return SG_PIXELFORMAT_RGBA8;
        }
    }
    return determinePixelFormat(annotations, defaultFormat);
}

sg_pixel_format
Effect::determineDepthStencilPixelFormat(
    const AnnotationMap &annotations, sg_pixel_format defaultFormat) const NANOEM_DECL_NOEXCEPT
{
    AnnotationMap::const_iterator it = annotations.findAnnotation(kFormatKeyLiteral);
    sg_pixel_format choosedFormat = defaultFormat;
    if (it != annotations.end()) {
        ImageFormatMap::const_iterator it2 = m_depthStencilImageFormats.find(it->second.m_string);
        choosedFormat = it2 != m_depthStencilImageFormats.end() ? it2->second : defaultFormat;
        if (choosedFormat == defaultFormat && effect::isDX9RuntimeEffectEnabled()) {
            choosedFormat = resolveDX9PixelFormat(it->second.m_string, defaultFormat);
        }
    }
    return choosedFormat;
}

Vector4
Effect::scaledViewportImageSize(const Vector2 &scaleFactor) const NANOEM_DECL_NOEXCEPT
{
    static const Vector2 kMaxSize(UINT16_MAX), kMinSize(1);
    const Vector2 size(m_project->deviceScaleViewportPrimaryImageSize()),
        normalizedScaleFactor(glm::max(scaleFactor, 0.0f));
    return Vector4(glm::clamp(size * normalizedScaleFactor, kMinSize, kMaxSize), 1, normalizedScaleFactor.x);
}

Vector4
Effect::determineImageSize(
    const AnnotationMap &annotations, const Vector4 &defaultValue, Vector2 &scaleFactor) const NANOEM_DECL_NOEXCEPT
{
    AnnotationMap::const_iterator it = annotations.findAnnotation(kViewportRatioKeyLiteral);
    Vector4 result(defaultValue);
    if (it != annotations.end()) {
        scaleFactor = it->second.m_vector;
        result = scaledViewportImageSize(scaleFactor);
    }
    else {
        it = annotations.findAnnotation(kDimensionsKeyLiteral);
        if (it != annotations.end()) {
            scaleFactor = Vector2(0);
            static const Vector3 kMaxDimension(UINT16_MAX, UINT16_MAX, UINT8_MAX), kMinDimension(1, 1, 0);
            const Vector4 dimension(it->second.m_vector);
            result = Vector4(glm::clamp(Vector3(dimension), kMinDimension, kMaxDimension), 0);
        }
        else {
            const sg_limits limits = sg::query_limits();
            AnnotationMap::const_iterator it1 = annotations.findAnnotation(kWidthKeyLiteral);
            AnnotationMap::const_iterator it2 = annotations.findAnnotation(kHeightKeyLiteral);
            AnnotationMap::const_iterator it3 = annotations.findAnnotation(kDepthKeyLiteral);
            // Explicit dimensions stay fixed. Unsized render targets follow the viewport.
            if (it1 != annotations.end()) {
                scaleFactor = Vector2(0);
            }
            if (it1 != annotations.end() && it2 != annotations.end() && it3 != annotations.end()) {
                const int limit3D = limits.max_image_size_3d > 0 ? limits.max_image_size_3d : UINT16_MAX,
                          width = glm::clamp(it1->second.toInt(), 1, limit3D),
                          height = glm::clamp(it2->second.toInt(), 1, limit3D),
                          depth = glm::clamp(it3->second.toInt(), 1, limit3D);
                result = Vector4(width, height, depth, 0);
            }
            else if (it1 != annotations.end() && it2 != annotations.end()) {
                const int limit2D = limits.max_image_size_2d > 0 ? limits.max_image_size_2d : UINT16_MAX,
                          width = glm::clamp(it1->second.toInt(), 1, limit2D),
                          height = glm::clamp(it2->second.toInt(), 1, limit2D);
                result = Vector4(width, height, 1, 0);
            }
            else if (it1 != annotations.end()) {
                const int limit2D = limits.max_image_size_2d > 0 ? limits.max_image_size_2d : UINT16_MAX,
                          width = glm::clamp(it1->second.toInt(), 1, limit2D);
                result = Vector4(width, width, 1, 0);
            }
        }
    }
    return result;
}

void
Effect::setImageUniform(const String &name, const effect::Pass *pass, sg_image handle)
{
    SamplerRegisterIndex::List indices;
    if (pass->findPixelShaderSamplerRegisterIndex(name, indices)) {
        for (SamplerRegisterIndex::List::const_iterator it = indices.begin(), end = indices.end(); it != end; ++it) {
            if (*it < SG_MAX_SHADERSTAGE_IMAGES) {
                m_imageSamplers[pass].m_pixel[*it] = handle;
            }
        }
    }
    if (pass->findVertexShaderSamplerRegisterIndex(name, indices)) {
        for (SamplerRegisterIndex::List::const_iterator it = indices.begin(), end = indices.end(); it != end; ++it) {
            if (*it < SG_MAX_SHADERSTAGE_IMAGES) {
                m_imageSamplers[pass].m_vertex[*it] = handle;
            }
        }
    }
}

bool
Effect::writeUniformBuffer(
    const RegisterIndex &registerIndex, const void *ptr, size_t size, GlobalUniform::Buffer &bufferPtr)
{
    bool result = true;
    if (registerIndex.m_type != nanoem_u32_t(-1)) {
        size_t bytesToWrite, bufferCapacity, count = registerIndex.m_count, offset = registerIndex.m_index;
        void *mutablePtr = nullptr;
        switch (static_cast<Fx9__Effect__Dx9ms__RegisterSet>(registerIndex.m_type)) {
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_FLOAT4: {
            bytesToWrite = glm::min(size, sizeof(bufferPtr.m_float4[0]) * count);
            bufferCapacity = bufferPtr.m_float4.size();
            mutablePtr = offset < bufferCapacity ? &bufferPtr.m_float4[offset] : nullptr;
            break;
        }
        case FX9__EFFECT__DX9MS__REGISTER_SET__RS_SAMPLER:
        default:
            bytesToWrite = bufferCapacity = 0;
            break;
        }
        if (mutablePtr && offset + count <= bufferCapacity) {
            memcpy(mutablePtr, ptr, bytesToWrite);
        }
        else {
            result = false;
        }
    }
    return result;
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, const void *ptr, size_t size)
{
    nanoem_parameter_assert(passPtr, "must not be nullptr");
    nanoem_parameter_assert(ptr, "must not be nullptr");
    RegisterIndex registerIndex;
    bool written = false;
    if (passPtr->findVertexPreshaderRegisterIndex(name, registerIndex)) {
        written = writeUniformBuffer(registerIndex, ptr, size, m_globalUniformPtr->m_preshaderVertexShaderBuffer);
        if (!written) {
            m_logger->log("Parameter \"%s\" in \"Effects/%s/%s/%s\" cannot be written due to size buffer flow\n",
                name.c_str(), nameConstString(), passPtr->technique()->nameConstString(), passPtr->nameConstString());
        }
    }
    if (passPtr->findPixelPreshaderRegisterIndex(name, registerIndex)) {
        written = writeUniformBuffer(registerIndex, ptr, size, m_globalUniformPtr->m_preshaderPixelShaderBuffer);
        if (!written) {
            m_logger->log("Parameter \"%s\" in \"Effects/%s/%s/%s\" cannot be written due to size buffer flow\n",
                name.c_str(), nameConstString(), passPtr->technique()->nameConstString(), passPtr->nameConstString());
        }
    }
    if (passPtr->findVertexShaderRegisterIndex(name, registerIndex)) {
        written = writeUniformBuffer(registerIndex, ptr, size, m_globalUniformPtr->m_vertexShaderBuffer);
        if (!written) {
            m_logger->log("Parameter \"%s\" in \"Effects/%s/%s/%s\" cannot be written due to size buffer flow\n",
                name.c_str(), nameConstString(), passPtr->technique()->nameConstString(), passPtr->nameConstString());
        }
    }
    if (passPtr->findPixelShaderRegisterIndex(name, registerIndex)) {
        written = writeUniformBuffer(registerIndex, ptr, size, m_globalUniformPtr->m_pixelShaderBuffer);
        if (!written) {
            m_logger->log("Parameter \"%s\" in \"Effects/%s/%s/%s\" cannot be written due to size buffer flow\n",
                name.c_str(), nameConstString(), passPtr->technique()->nameConstString(), passPtr->nameConstString());
        }
    }
    if (m_enablePassUniformBufferInspection && written) {
        const nanoem_u8_t *bytes = reinterpret_cast<const nanoem_u8_t *>(ptr);
        m_passUniformBuffer[passPtr->name()][name].assign(bytes, bytes + size);
    }
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, bool value)
{
    writeUniformBuffer(name, passPtr, Vector4(value));
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, int value)
{
    writeUniformBuffer(name, passPtr, Vector4(nanoem_f32_t(value)));
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, nanoem_f32_t value)
{
    writeUniformBuffer(name, passPtr, Vector4(value));
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, const Vector4 &value)
{
    writeUniformBuffer(name, passPtr, glm::value_ptr(value), sizeof(value));
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, const Matrix4x4 &value)
{
    writeUniformBuffer(name, passPtr, glm::value_ptr(value), sizeof(value));
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, const ByteArray *value)
{
    writeUniformBuffer(name, passPtr, value->data(), value->size());
}

void
Effect::writeUniformBuffer(const String &name, const effect::Pass *passPtr, const effect::NonSemanticParameter &value)
{
    writeUniformBuffer(name, passPtr, value.m_values.data(), value.m_values.size() * sizeof(value.m_values[0]));
}

void
Effect::setDefaultControlParameterValues(
    const String &name, const ControlObjectTarget &target, const effect::Pass *pass)
{
    if (Model::isLoadableExtension(URI::pathExtension(target.m_name))) {
        switch (target.m_type) {
        case kParameterTypeBool: {
            writeUniformBuffer(name, pass, false);
            break;
        }
        case kParameterTypeFloat: {
            writeUniformBuffer(name, pass, target.m_item.empty() ? 1.0f : 0.0f);
            break;
        }
        case kParameterTypeFloat4: {
            writeUniformBuffer(name, pass, Vector4(0, 0, 0, 1));
            break;
        }
        case kParameterTypeFloat4x4: {
            writeUniformBuffer(name, pass, Model::kInitialWorldMatrix);
            break;
        }
        default:
            break;
        }
    }
    else {
        switch (target.m_type) {
        case kParameterTypeBool: {
            writeUniformBuffer(name, pass, false);
            break;
        }
        case kParameterTypeFloat: {
            writeUniformBuffer(name, pass, target.m_item.empty() ? 10.0f : 0.0f);
            break;
        }
        case kParameterTypeFloat4: {
            writeUniformBuffer(name, pass, Vector4(0, 0, 0, 1));
            break;
        }
        case kParameterTypeFloat4x4: {
            writeUniformBuffer(name, pass, Accessory::kInitialWorldMatrix);
            break;
        }
        default:
            break;
        }
    }
}

void
Effect::setFoundImageSamplers(
    const SemanticUniformList &uniforms, const SemanticImageMap &images, const effect::Pass *passPtr)
{
    if (!uniforms.empty() && !images.empty()) {
        for (SemanticUniformList::const_iterator it = uniforms.begin(), end = uniforms.end(); it != end; ++it) {
            const String &name = *it;
            SemanticImageMap::const_iterator it2 = images.find(name);
            if (it2 != images.end()) {
                setImageUniform(name, passPtr, it2->second);
            }
        }
    }
}

void
Effect::setFoundImageSamplers(const SemanticUniformList &uniforms,
    const NamedRenderTargetColorImageContainerMap &containers, const effect::Pass *passPtr)
{
    if (!uniforms.empty() && !containers.empty()) {
        for (SemanticUniformList::const_iterator it = uniforms.begin(), end = uniforms.end(); it != end; ++it) {
            const String &name = *it;
            NamedRenderTargetColorImageContainerMap::const_iterator it2 = containers.find(name);
            if (it2 != containers.end()) {
                setImageUniform(name, passPtr, it2->second->colorImageHandle());
            }
        }
    }
}

void
Effect::setFoundImageSamplers(const SemanticUniformList &uniforms,
    const OffscreenRenderTargetImageContainerMap &containers, const effect::Pass *passPtr)
{
    if (!uniforms.empty() && !containers.empty()) {
        for (SemanticUniformList::const_iterator it = uniforms.begin(), end = uniforms.end(); it != end; ++it) {
            const String &name = *it;
            OffscreenRenderTargetImageContainerMap::const_iterator it2 = containers.find(name);
            if (it2 != containers.end()) {
                setImageUniform(name, passPtr, it2->second->colorImageHandle());
            }
        }
    }
}

void
Effect::setFoundImageSamplers(const effect::SemanticUniformList &uniforms, const AnimatedImageContainerMap &containers,
    const effect::Pass *passPtr)
{
    if (!uniforms.empty() && !containers.empty()) {
        RegisterIndex registerIndex;
        const GlobalUniform::Vector4List &fv4 = m_globalUniformPtr->m_pixelShaderBuffer.m_float4;
        for (SemanticUniformList::const_iterator it = uniforms.begin(), end = uniforms.end(); it != end; ++it) {
            const String &name = *it;
            AnimatedImageContainerMap::const_iterator it2 = containers.find(name);
            if (it2 != containers.end()) {
                AnimatedImageContainer *container = it2->second;
                nanoem_f32_t value = 0;
                if (passPtr->findPixelShaderRegisterIndex(container->seekVariableNameConstString(), registerIndex)) {
                    value = fv4[registerIndex.m_index].x;
                }
                else {
                    value = m_project->currentLocalFrameIndex() / nanoem_f32_t(m_project->baseFPS());
                }
                value = glm::max((value * container->speed()) - container->offset(), 0.0f);
                container->update(value);
                setImageUniform(name, passPtr, container->colorImage());
            }
        }
    }
}

void
Effect::setTextureValues(
    const NamedRenderTargetColorImageContainerMap &containers, effect::Pass *passPtr, bool beforeClear)
{
    // Only passes that actually consume this parameter may trigger a GPU wait.
    auto registerCount = [passPtr](const String &name) {
        RegisterIndex index;
        nanoem_u32_t count = 0;
        if (passPtr->findVertexPreshaderRegisterIndex(name, index)) {
            count = glm::max(count, index.m_count);
        }
        if (passPtr->findPixelPreshaderRegisterIndex(name, index)) {
            count = glm::max(count, index.m_count);
        }
        if (passPtr->findVertexShaderRegisterIndex(name, index)) {
            count = glm::max(count, index.m_count);
        }
        if (passPtr->findPixelShaderRegisterIndex(name, index)) {
            count = glm::max(count, index.m_count);
        }
        return count;
    };
    for (const auto &item : m_textureValueTargets) {
        const String &name = item.first, &target = item.second;
        const nanoem_u32_t count = registerCount(name);
        if (!count) {
            continue;
        }
        sg_image image = { SG_INVALID_ID };
        const sg_image_desc *desc = nullptr;
        const auto offscreen = m_offscreenRenderTargetImages.find(target);
        const auto color = containers.find(target);
        const auto resource = m_resourceImages.find(target);
        if (offscreen != m_offscreenRenderTargetImages.end()) {
            image = offscreen->second->colorImageHandle();
            desc = &offscreen->second->colorImageDescription();
        }
        else if (color != containers.end()) {
            image = color->second->colorImageHandle();
            desc = &color->second->colorImageDescription();
        }
        else if (resource != m_resourceImages.end()) {
            image = resource->second;
            for (const auto &entry : m_imageResources) {
                if (entry.m_name == target) {
                    desc = &entry.m_desc;
                    break;
                }
            }
        }
        if (!desc || !sg::is_valid(image) || desc->width <= 0 || desc->height <= 0 ||
            (desc->type != _SG_IMAGETYPE_DEFAULT && desc->type != SG_IMAGETYPE_2D)) {
            continue;
        }
        bool feedback = false;
        for (const auto &attachment : m_currentRenderTargetPassDescription.color_attachments) {
            if (attachment.image.id == image.id) {
                feedback = true;
                break;
            }
        }
        if (beforeClear && !feedback) {
            continue;
        }
        const sg_backend backend = sg::query_backend();
        const size_t pixels = size_t(desc->width) * desc->height;
        const size_t values = glm::min(pixels, size_t(count));
        StagingBuffer &sb = m_imageStagingBuffers[target];
        size_t required = values;
        if (!sb.m_read || sb.m_image.id != image.id) {
            // Aliases of the same image must share one read, even if a scalar
            // happens to precede an array in the parameter map.
            for (const auto &alias : m_textureValueTargets) {
                if (&alias != &item && alias.second == target) {
                    required = glm::max(required, glm::min(pixels, size_t(registerCount(alias.first))));
                }
            }
        }
        // OpenGL transfers a whole subresource. Metal and D3D11 only transfer
        // the prefix needed by this pass's float4 array.
        const bool bounded = sg::is_backend_metal(backend) || backend == SG_BACKEND_D3D11;
        const size_t bytes = (bounded ? required : pixels) * sizeof(Vector4);
        if (sb.m_image.id != image.id || sb.m_content.size() < bytes) {
            if (sg::is_valid(sb.m_handle)) {
                sg::destroy_buffer(sb.m_handle);
            }
            sg_buffer_desc bd = {};
            bd.size = bytes;
            bd.usage = SG_USAGE_STREAM;
            char label[Inline::kMarkerStringLength];
            if (Inline::isDebugLabelEnabled()) {
                StringUtils::format(label, sizeof(label), "Effects/%s/Images/%s/StagingBuffer",
                    nameConstString(), target.c_str());
                bd.label = label;
            }
            sb.m_handle = sg::make_buffer(&bd);
            sb.m_image = image;
            sb.m_content.resize(bytes);
            sb.m_read = false;
            sb.m_feedback = false;
            sb.m_immutable = !desc->render_target && desc->usage != SG_USAGE_DYNAMIC && desc->usage != SG_USAGE_STREAM;
            SG_LABEL_BUFFER(sb.m_handle, bd.label);
        }
        if (!sb.m_read && sg::query_buffer_state(sb.m_handle) == SG_RESOURCESTATE_VALID) {
            if (!sb.m_immutable) {
                // Encode all earlier render targets before sampling their resolved textures.
                m_project->flushAllCommandBuffers();
            }
            memset(sb.m_content.data(), 0, sb.m_content.size());
            sg::read_image(image, sb.m_handle, sb.m_content.data(), sb.m_content.size());
            sb.m_read = backend != SG_BACKEND_D3D11 || TextureUtils::expandTextureValues(desc->pixel_format, sb.m_content);
        }
        // Self-feedback reads the previous frame for both the update and
        // subsequent geometry passes. Other render targets remain live.
        sb.m_feedback = sb.m_feedback || feedback;
        if (sb.m_read && !beforeClear) {
            writeUniformBuffer(name, passPtr, sb.m_content.data(), values * sizeof(Vector4));
        }
    }
}

void
Effect::updatePassImageHandles(effect::Pass *pass, sg_bindings &bindings)
{
    nanoem_parameter_assert(pass, "must not be nullptr");
    sg_image *pixelShaderImages = bindings.fs_images, *vertexShaderImages = bindings.vs_images,
             fallbackImage = m_project->sharedFallbackImage();
    const ImageSamplerMap::const_iterator it = m_imageSamplers.find(pass);
    if (it != m_imageSamplers.end()) {
        const ImageSamplerBindings &images = it->second;
        memcpy(pixelShaderImages, images.m_pixel, sizeof(images.m_pixel));
        memcpy(vertexShaderImages, images.m_vertex, sizeof(images.m_vertex));
    }
    if (pass->pixelShaderImageCount() > 0 && !sg::is_valid(pixelShaderImages[0])) {
        pixelShaderImages[0] = m_firstImageHandle;
    }
    PrivateEffectUtils::fillFallbackImage(pixelShaderImages, pass->pixelShaderImageCount(), fallbackImage);
    PrivateEffectUtils::fillFallbackImage(vertexShaderImages, pass->vertexShaderImageCount(), fallbackImage);
}

void
Effect::handleMatrixSemantics(
    const TypedSemanticParameter &parameter, MatrixType matrixType, bool inversed, bool transposed)
{
    const String &name = parameter.m_name;
    if (m_needsBehaviorCompatibility) {
        transposed = transposed ? false : true;
    }
    if (parameter.m_type == kParameterTypeFloat4x4) {
        AnnotationMap::const_iterator it = parameter.m_annotations.findAnnotation(kObjectKeyLiteral);
        if (it == parameter.m_annotations.end() ||
            StringUtils::equals(it->second.m_string.c_str(), kObjectCameraValueLiteral)) {
            m_cameraMatrixUniforms.insert(
                tinystl::make_pair(name, MatrixUniform(name, matrixType, inversed, transposed)));
        }
        else if (StringUtils::equals(it->second.m_string.c_str(), kObjectLightValueLiteral)) {
            m_lightMatrixUniforms.insert(
                tinystl::make_pair(name, MatrixUniform(name, matrixType, inversed, transposed)));
        }
    }
    else {
        addInvalidParameterTypeError(kParameterTypeFloat4x4, parameter);
    }
}

void
Effect::addMissingParameterKeyError(const String &name, const TypedSemanticParameter &parameter)
{
    String message;
    StringUtils::format(message, "Required key \"%s\" of \"%s : %s\" is missing.", name.c_str(),
        parameter.m_name.c_str(), parameter.m_semantic.c_str());
    m_errorMessages.push_back(message);
}

void
Effect::addInvalidParameterValueError(const String &value, const TypedSemanticParameter &parameter)
{
    String message;
    StringUtils::format(message, "\"%s\" is invalid at \"%s: %s\".", value.c_str(), parameter.m_name.c_str(),
        parameter.m_semantic.c_str());
    m_errorMessages.push_back(message);
}

void
Effect::addInvalidParameterTypeError(ParameterType expected, const TypedSemanticParameter &parameter)
{
    String message;
    StringUtils::format(message, "Expected type \"%s\" but actual \"%s\" at \"%s: %s\".", toString(expected),
        toString(parameter.m_type), parameter.m_name.c_str(), parameter.m_semantic.c_str());
    m_errorMessages.push_back(message);
}

void
Effect::destroyAllRenderTargetNormalizers()
{
    SG_PUSH_GROUPF("Effect::destroyAllRenderTargetNormalizers(size=%d)", m_normalizers.size());
    m_implicitDepth.destroy(this);
    for (RenderTargetNormalizerList::iterator it = m_normalizers.begin(), end = m_normalizers.end(); it != end; ++it) {
        (*it)->destroy();
        nanoem_delete(*it);
    }
    m_normalizers.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllOverridenImages()
{
    SG_PUSH_GROUPF("Effect::destroy(overridenImages=%d)", m_overridenImageHandles.size());
    for (OverridenImageHandleMap::iterator it = m_overridenImageHandles.begin(), end = m_overridenImageHandles.end();
         it != end; ++it) {
        removeImageLabel(it->second);
        sg::destroy_image(it->second);
    }
    m_overridenImageHandles.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllTechniques()
{
    SG_PUSH_GROUPF("Effect::destroyAllTechniques(size=%d)", m_allTechniques.size());
    for (TechniqueList::iterator it = m_allTechniques.begin(), end = m_allTechniques.end(); it != end; ++it) {
        Technique *technique = *it;
        technique->destroy();
        nanoem_delete(technique);
    }
    m_allTechniques.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllSemanticImages(SemanticImageMap &images)
{
    SG_PUSH_GROUPF("Effect::destroyAllSemanticImages(size=%d)", images.size());
    for (SemanticImageMap::iterator it = images.begin(), end = images.end(); it != end; ++it) {
        removeImageLabel(it->second);
        sg::destroy_image(it->second);
    }
    images.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllDrawableNamedRenderTargetColorImages()
{
    for (DrawableNamedRenderTargetColorImageContainerMap::iterator it = m_drawableNamedRenderTargetColorImages.begin(),
                                                                   end = m_drawableNamedRenderTargetColorImages.end();
         it != end; ++it) {
        destroyAllRenderTargetColorImages(it->second);
    }
    m_drawableNamedRenderTargetColorImages.clear();
}

void
Effect::destroyAllRenderTargetColorImages(NamedRenderTargetColorImageContainerMap &containers)
{
    SG_PUSH_GROUPF("Effect::destroyAllRenderTargetColorImages(size=%d)", containers.size());
    for (NamedRenderTargetColorImageContainerMap::iterator it = containers.begin(), end = containers.end(); it != end;
         ++it) {
        RenderTargetColorImageContainer *container = it->second;
        container->destroy(this);
        nanoem_delete(container);
    }
    containers.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllRenderTargetDepthStencilImages(RenderTargetDepthStencilImageContainerMap &containers)
{
    SG_PUSH_GROUPF("Effect::destroyAllRenderTargetDepthStencilImages(size=%d)", containers.size());
    for (RenderTargetDepthStencilImageContainerMap::iterator it = containers.begin(), end = containers.end(); it != end;
         ++it) {
        RenderTargetDepthStencilImageContainer *container = it->second;
        container->destroy(this);
        nanoem_delete(container);
    }
    containers.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllOffscreenRenderTargetImages(OffscreenRenderTargetImageContainerMap &containers)
{
    SG_PUSH_GROUPF("Effect::destroyAllOffscreenRenderTargetImages(size=%d)", containers.size());
    for (OffscreenRenderTargetImageContainerMap::iterator it = containers.begin(), end = containers.end(); it != end;
         ++it) {
        OffscreenRenderTargetImageContainer *container = it->second;
        container->destroy(this);
        nanoem_delete(container);
    }
    containers.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllAnimatedImages(AnimatedImageContainerMap &containers)
{
    SG_PUSH_GROUPF("Effect::destroyAllAnimatedImages(size=%d)", containers.size());
    for (AnimatedImageContainerMap::const_iterator it = containers.begin(), end = containers.end(); it != end; ++it) {
        AnimatedImageContainer *container = it->second;
        container->destroy();
        nanoem_delete(container);
    }
    containers.clear();
    SG_POP_GROUP();
}

void
Effect::destroyAllStagingBuffers(StagingBufferMap &buffers)
{
    SG_PUSH_GROUPF("Effect::destroyAllStagingBuffers(size=%d)", buffers.size());
    for (StagingBufferMap::const_iterator it = buffers.begin(), end = buffers.end(); it != end; ++it) {
        const StagingBuffer &sb = it->second;
        sg::destroy_buffer(sb.m_handle);
    }
    buffers.clear();
    SG_POP_GROUP();
}

void
Effect::setClearColor(const String &parameterName)
{
    VectorParameterUniformMap::const_iterator it = m_vectorParameterUniforms.find(parameterName);
    if (it != m_vectorParameterUniforms.end()) {
        m_clearColor = it->second.m_values.front();
    }
}

void
Effect::setClearDepth(const String &parameterName)
{
    FloatParameterUniformMap::const_iterator it = m_floatParameterUniforms.find(parameterName);
    if (it != m_floatParameterUniforms.end()) {
        m_clearDepth = it->second.m_values.front().x;
    }
}

tinystl::pair<const Model *, const Accessory *>
Effect::findOffscreenOwnerObject(const IDrawable *ownerDrawable, const Project *project) const NANOEM_DECL_NOEXCEPT
{
    tinystl::pair<const Model *, const Accessory *> pair(nullptr, nullptr);
    if (const IDrawable *owner = project->nestedOffscreenOwner()) {
        pair.first = project->findModelByHandle(owner->handle());
        pair.second = project->findAccessoryByHandle(owner->handle());
        return pair;
    }
    const IEffect *ownerEffect = ownerDrawable->activeEffect();
    const Project::ModelList *models = project->allModels();
    for (Project::ModelList::const_iterator it = models->begin(), end = models->end(); it != end; ++it) {
        Model *model = *it;
        if (model != ownerDrawable && model->activeEffect() == ownerEffect) {
            pair.first = model;
            break;
        }
    }
    const Project::AccessoryList *accessories = project->allAccessories();
    for (Project::AccessoryList::const_iterator it = accessories->begin(), end = accessories->end(); it != end; ++it) {
        Accessory *accessory = *it;
        if (accessory != ownerDrawable && accessory->activeEffect() == ownerEffect) {
            pair.second = accessory;
            break;
        }
    }
    return pair;
}

void
Effect::decodeImageData(const ByteArray &bytes, const ImageResourceParameter &parameter, Error &error)
{
    sg_image_desc desc;
    nanoem_u8_t *decodedImagePtr = nullptr;
    Inline::clearZeroMemory(desc);
    const URI &fileURI = parameter.m_fileURI;
    if (ImageLoader::decodeImageWithSTB(
            bytes.data(), bytes.size(), parameter.m_filename.c_str(), desc, &decodedImagePtr, error)) {
        desc.mag_filter = desc.min_filter = SG_FILTER_LINEAR;
        const sg_range &data = desc.data.subimage[0][0];
        ImageResourceParameter newParameter(parameter);
        newParameter.m_desc.width = desc.width;
        newParameter.m_desc.height = desc.height;
        newParameter.m_desc.pixel_format = resolveTexturePixelFormat(desc.pixel_format, parameter.m_desc.pixel_format);
        constrainMetalEffectTextureMipLevels(newParameter.m_desc);
        createImageResource(data.ptr, data.size, newParameter);
        ImageLoader::releaseDecodedImageWithSTB(&decodedImagePtr);
    }
    else if (StringUtils::equalsIgnoreCase(fileURI.pathExtension().c_str(), "dds")) {
        MemoryReader reader(&bytes);
        nanoem_u32_t signature;
        FileUtils::readTyped(&reader, signature, error);
        if (signature == image::DDS::kSignature) {
            reader.seek(0, ISeekable::kSeekTypeBegin, error);
            error = Error();
            if (image::DDS *dds = ImageLoader::decodeDDS(&reader, error)) {
                dds->setImageDescription(desc);
                desc.pixel_format = resolveTexturePixelFormat(desc.pixel_format, parameter.m_desc.pixel_format);
                constrainMetalEffectTextureMipLevels(desc);
                sg_image image = sg::make_image(&desc);
                nanoem_delete(dds);
                nanoem_assert(sg::query_image_state(image) == SG_RESOURCESTATE_VALID, "image must be valid");
                if (sg::is_valid(image)) {
                    ImageResourceParameter resource(parameter);
                    resource.m_desc = desc;
                    Inline::clearZeroMemory(resource.m_desc.data);
                    resource.m_desc.label = nullptr;
                    registerImageResource(image, resource);
                }
            }
        }
    }
    else if (StringUtils::equalsIgnoreCase(fileURI.pathExtension().c_str(), "pfm")) {
        if (image::PFM *pfm = ImageLoader::decodePFM(bytes, error)) {
            pfm->setImageDescription(desc);
            desc.pixel_format = resolveTexturePixelFormat(desc.pixel_format, parameter.m_desc.pixel_format);
            constrainMetalEffectTextureMipLevels(desc);
            sg_image image = sg::make_image(&desc);
            nanoem_delete(pfm);
            nanoem_assert(sg::query_image_state(image) == SG_RESOURCESTATE_VALID, "image must be valid");
            if (sg::is_valid(image)) {
                ImageResourceParameter resource(parameter);
                resource.m_desc = desc;
                Inline::clearZeroMemory(resource.m_desc.data);
                resource.m_desc.label = nullptr;
                registerImageResource(image, resource);
            }
        }
    }
    else {
        error = Error();
        createImageResource(bytes.data(), bytes.size(), parameter);
    }
}

void
Effect::setNormalizedColorImageContainer(
    const String &name, int numMipLevels, effect::RenderTargetColorImageContainer *container)
{
    ImageDescriptionMap::const_iterator it = m_imageDescriptions.find(name);
    if (it != m_imageDescriptions.end()) {
        const sg_backend backend = sg::query_backend();
        if (backend == SG_BACKEND_GLCORE33 || backend == SG_BACKEND_GLES3) {
            sg_image_desc desc(it->second);
            if (numMipLevels == 1) {
                effect::RenderState::normalizeMinFilter(desc.min_filter);
            }
            container->setColorImageDescription(desc);
        }
        else {
            container->setColorImageDescription(it->second);
        }
    }
}

void
Effect::resetPassDescription()
{
    sg_image_desc &colorImageDesc = m_currentNamedPrimaryRenderTargetColorImageDescription.second;
    Inline::clearZeroMemory(m_currentRenderTargetPassDescription);
    Inline::clearZeroMemory(m_currentNamedDepthStencilImageDescription.second);
    Inline::clearZeroMemory(colorImageDesc);
    m_currentNamedPrimaryRenderTargetColorImageDescription.first = String();
    m_currentNamedDepthStencilImageDescription.first = String();
    // Use the same implicit outputs at entry and after RenderColorTarget0=
    // or RenderDepthStencilTarget=, including the single-sample resolve chain.
    setRenderTargetColorImageDescription(nullptr, 0, String());
    setRenderTargetDepthStencilImageDescription(String());
    m_firstImageHandle = m_project->sharedFallbackImage();
}

RenderTargetNormalizer *
Effect::findOrCreateIntermediate(sg_image image, const sg_image_desc &desc, int width, int height, int samples)
{
    for (RenderTargetNormalizerList::const_iterator it = m_normalizers.begin(), end = m_normalizers.end(); it != end;
         ++it) {
        if ((*it)->matches(image, width, height, samples)) {
            return *it;
        }
    }
    RenderTargetNormalizer *copy = nanoem_new(RenderTargetNormalizer(this));
    if (!copy->create(image, desc, width, height, samples)) {
        copy->destroy();
        nanoem_delete(copy);
        return nullptr;
    }
    m_normalizers.push_back(copy);
    return copy;
}

bool
Effect::prepareRenderPass(const IDrawable *drawable, const char *label, const sg_bindings &bindings, sg_pass active,
    RenderTargetPlan &plan, bool external)
{
    sg_pass_desc targets(m_currentRenderTargetPassDescription);
    const sg_image_desc &primary = m_currentNamedPrimaryRenderTargetColorImageDescription.second;
    if (sg::is_valid(active) && (!m_project->getRenderPassDescription(active, targets) ||
                                    !sg::is_valid(targets.color_attachments[0].image))) {
        /* Host-owned passes such as the shadow camera have their own layout. */
        plan.m_handle = active;
        plan.m_format = m_project->findRenderPassPixelFormat(active, m_project->sampleCount());
        plan.m_width = primary.width;
        plan.m_height = primary.height;
        return true;
    }
    // A later pass may sample a target again in the same frame after this
    // draw or clear. Its cached TEXTUREVALUE then refers to an older image.
    for (auto &entry : m_imageStagingBuffers) {
        StagingBuffer &sb = entry.second;
        if (!sb.m_immutable && !sb.m_feedback && sb.m_read) {
            for (const auto &attachment : targets.color_attachments) {
                if (attachment.image.id == sb.m_image.id) {
                    sb.m_read = false;
                    break;
                }
            }
        }
    }
    if (external) {
        /* ScriptExternal=Color captures only RT0. The script's other targets
         * remain selected for the commands following the capture. */
        for (int i = 1; i < SG_MAX_COLOR_ATTACHMENTS; ++i) {
            targets.color_attachments[i] = sg_pass_attachment_desc();
        }
    }
    const int count = Project::countColorAttachments(targets);
    if (count == 0) {
        m_logger->log("%s has no primary render target", label);
        return false;
    }
    for (int i = count; i < SG_MAX_COLOR_ATTACHMENTS; ++i) {
        if (sg::is_valid(targets.color_attachments[i].image)) {
            m_logger->log("%s has a gap before render target %d", label, i);
            return false;
        }
    }
    const sg_pass_desc logicalTargets(targets);
    plan.m_format.setNumColorAttachemnts(count);
    bool redirected = false;
    for (int i = 0; i < count; ++i) {
        sg_pass_attachment_desc &attachment = targets.color_attachments[i];
        const sg_image image = attachment.image;
        for (int j = 0; j < i; ++j) {
            if (image.id == logicalTargets.color_attachments[j].image.id) {
                m_logger->log("%s binds the same output to slots %d and %d", label, j, i);
                return false;
            }
        }
        sg_image_desc desc = {};
        if (sg::query_image_desc) {
            desc = sg::query_image_desc(image);
        }
        else if (const RenderTargetColorImageContainer *container = searchRenderTargetColorImageContainer(drawable, image)) {
            desc = container->colorImageDescription();
        }
        else if (i == 0) {
            desc = primary;
        }
        if (desc.width <= 0 || desc.height <= 0 || desc.pixel_format == _SG_PIXELFORMAT_DEFAULT ||
            attachment.mip_level != 0 || attachment.slice != 0) {
            m_logger->log("%s has an invalid or unsupported color attachment %d (image=%u)", label, i, image.id);
            return false;
        }
        if (i == 0) {
            plan.m_width = desc.width;
            plan.m_height = desc.height;
            plan.m_format.setNumSamples(desc.sample_count);
        }
        plan.m_format.setColorPixelFormat(desc.pixel_format, i);
        const int samples = plan.m_format.numSamples();
        if (RenderTargetPlan::needsIntermediate(bindings, image, desc, plan.m_width, plan.m_height, samples)) {
            RenderTargetNormalizer *copy = findOrCreateIntermediate(image, desc, plan.m_width, plan.m_height, samples);
            if (!copy) {
                m_logger->log("%s cannot allocate intermediate for color attachment %d", label, i);
                return false;
            }
            plan.m_copies[i] = copy;
            attachment.image = copy->image();
            redirected = true;
        }
    }
    sg_image &depth = targets.depth_stencil_attachment.image;
    sg_image_desc depthDesc = m_currentNamedDepthStencilImageDescription.second;
    if (sg::query_image_desc && sg::is_valid(depth)) {
        depthDesc = sg::query_image_desc(depth);
    }
    if (RenderTargetPlan::samples(bindings, depth)) {
        m_logger->log("%s cannot sample the active depth attachment", label);
        return false;
    }
    if (!sg::is_valid(depth) || (depthDesc.width > 0 && (depthDesc.width != plan.m_width ||
        depthDesc.height != plan.m_height || depthDesc.sample_count != plan.m_format.numSamples()))) {
        /* A script can change RT0 without re-selecting its depth target.
         * Keep implicit depth buffers per size/sample count, not per command. */
        Inline::clearZeroMemory(depthDesc);
        depthDesc.width = plan.m_width;
        depthDesc.height = plan.m_height;
        depthDesc.sample_count = plan.m_format.numSamples();
        depthDesc.pixel_format = SG_PIXELFORMAT_DEPTH_STENCIL;
        depthDesc.render_target = true;
        depth = m_implicitDepth.findImage(this, depthDesc);
        if (!sg::is_valid(depth)) {
            m_logger->log("%s cannot allocate a matching depth buffer", label);
            return false;
        }
        redirected = true;
    }
    plan.m_format.setDepthPixelFormat(depthDesc.pixel_format == _SG_PIXELFORMAT_DEFAULT
            ? SG_PIXELFORMAT_DEPTH_STENCIL : depthDesc.pixel_format);
    if (!redirected && sg::is_valid(active)) {
        plan.m_handle = active;
    }
    else {
        targets.label = Inline::isDebugLabelEnabled() ? label : nullptr;
        plan.m_handle = m_project->registerEffectRenderPass(targets, plan.m_format);
        if (!sg::is_valid(plan.m_handle)) {
            m_logger->log("%s cannot create a pass for %d color attachments and depth image %u", label, count, depth.id);
            return false;
        }
        m_project->setRenderPassName(plan.m_handle, label);
    }
    return sg::is_valid(plan.m_handle);
}

bool
Effect::internalDrawRenderPass(const IDrawable *drawable, effect::Pass *pass, int offset, int numIndices,
    sg_pipeline_desc &pd, sg_bindings &bindings, ScriptClassType classType)
{
    nanoem_parameter_assert(pass, "must not be nullptr");
    /* Resolve the actual sampler table before selecting outputs. The last
     * assignment to a register wins, including animated and fallback images. */
    setFoundImageSamplers(m_animatedTextureUniforms, m_animatedTextureImages, pass);
    updatePassImageHandles(pass, bindings);
    const bool scene = classType == kScriptClassTypeScene;
    char label[Inline::kMarkerStringLength];
    StringUtils::format(label, sizeof(label), "Effects/%s/%s/%s/Draw%sPass", nameConstString(),
        pass->technique()->nameConstString(), pass->nameConstString(), scene ? "Scene" : "Geometry");
    sg_pass active = { SG_INVALID_ID };
    if (!scene && !m_project->isOffscreenRenderPassActive() &&
        m_currentNamedPrimaryRenderTargetColorImageDescription.first.empty() &&
        m_currentNamedDepthStencilImageDescription.first.empty() &&
        Project::countColorAttachments(m_currentRenderTargetPassDescription) == 1) {
        active = m_project->currentRenderPass();
        if (!sg::is_valid(active)) {
            active = m_project->viewportPrimaryPass();
        }
    }
    RenderTargetPlan plan;
    if (!prepareRenderPass(drawable, label, bindings, active, plan, false)) {
        return false;
    }
    plan.configure(pd);
    if (pd.colors[0].write_mask == _SG_COLORMASK_DEFAULT) {
        pd.colors[0].write_mask = SG_COLORMASK_RGBA;
    }
    const sg_pipeline pipeline = pass->registerPipelineSet(pd);
    if (!sg::is_valid(pipeline)) {
        return false;
    }
    sg_pass_action pa = {};
    for (int i = 0; i < pd.color_count; ++i) {
        pa.colors[i].action = SG_ACTION_LOAD;
    }
    pa.depth.action = pa.stencil.action = SG_ACTION_LOAD;
    if (!scene && m_project->isOffscreenRenderPassActive()) {
        m_project->prepareOffscreenDraw(plan.m_handle, pa);
    }
    plan.read();
    {
        sg::PassBlock pb(m_project->sharedSerialDrawQueue(), m_project->beginRenderPass(plan.m_handle), pa);
        const PipelineDescriptor &state = pass->pipelineDescriptor();
        if (state.m_hasScissorTestEnabled && !state.m_scissorTestEnabled) {
            pb.applyScissorRect(0, 0, plan.m_width, plan.m_height);
        }
        // D3D9 evaluates geometry at integer pixel centers. Draw=Buffer already
        // compensates in its quad UVs and must retain the normal D3D11 viewport.
        pb.applyPipelineBindings(pipeline, bindings, !scene && sg::query_backend() == SG_BACKEND_D3D11);
        pass->applyUniformBlocks(pb);
        pb.draw(offset, numIndices);
    }
    plan.write();
    return true;
}

void
Effect::generateRenderTargetMipmapImagesChain(const IDrawable *drawable, const String &colorContainerName,
    const sg_image_desc &imageDescription)
{
    if (imageDescription.num_mipmaps > 1 && !sg::is_backend_metal(sg::query_backend())) {
        const NamedRenderTargetColorImageContainerMap *containers =
            findNamedRenderTargetColorImageContainerMap(drawable);
        NamedRenderTargetColorImageContainerMap::const_iterator it = containers->find(colorContainerName);
        if (it != containers->end()) {
            SG_PUSH_GROUPF("Effect::generateRenderTargetMipmapImagesChain(numImages=%d)", imageDescription.num_mipmaps);
            RenderTargetColorImageContainer *colorImageContainer = it->second;
            PixelFormat format;
            format.setColorPixelFormat(imageDescription.pixel_format, 0);
            format.setDepthPixelFormat(SG_PIXELFORMAT_NONE);
            format.setNumSamples(imageDescription.sample_count);
            RenderTargetMipmapGenerator *generator = colorImageContainer->mipmapGenerator();
            if (!generator) {
                generator = nanoem_new(
                    RenderTargetMipmapGenerator(this, colorImageContainer->nameConstString(), imageDescription));
                colorImageContainer->setMipmapGenerator(generator);
            }
            char label[Inline::kMarkerStringLength];
            const char *name = m_currentNamedPrimaryRenderTargetColorImageDescription.first.c_str();
            StringUtils::format(label, sizeof(label), "Effects/%s/%s", nameConstString(), name);
            generator->blitSourceImage(this, colorImageContainer->colorImageHandle(), format, label);
            generator->generateAllMipmapImages(this, format, colorImageContainer, label);
            SG_POP_GROUP();
        }
    }
}

bool
Effect::validateTechnique(const String &passType) const NANOEM_DECL_NOEXCEPT
{
    return isEnabled() && !(passType == kPassTypeZplot && m_scriptClass == kScriptClassTypeScene);
}

bool
Effect::findParameterUniform(const String &name, Vector4 &value) const NANOEM_DECL_NOEXCEPT
{
    BoolParameterUniformMap::const_iterator it = m_boolParameterUniforms.find(name);
    bool found = it != m_boolParameterUniforms.end();
    if (found) {
        value = it->second.m_values.front();
    }
    else {
        IntParameterUniformMap::const_iterator it2 = m_intParameterUniforms.find(name);
        found = it2 != m_intParameterUniforms.end();
        if (found) {
            value = it2->second.m_values.front();
        }
        else {
            FloatParameterUniformMap::const_iterator it3 = m_floatParameterUniforms.find(name);
            found = it3 != m_floatParameterUniforms.end();
            if (found) {
                value = it3->second.m_values.front();
            }
            else {
                ControlObjectTargetMap::const_iterator it4 = m_controlObjectTargets.find(name);
                found = it4 != m_controlObjectTargets.end();
                if (found) {
                    value = it4->second.m_value;
                }
            }
        }
    }
    return found;
}

void
Effect::setParameterUniform(const String &name, const Vector4 &value)
{
    BoolParameterUniformMap::iterator it = m_boolParameterUniforms.find(name);
    if (it != m_boolParameterUniforms.end()) {
        it->second.m_values.front() = value;
    }
    else {
        IntParameterUniformMap::iterator it2 = m_intParameterUniforms.find(name);
        if (it2 != m_intParameterUniforms.end()) {
            it2->second.m_values.front() = value;
        }
        else {
            FloatParameterUniformMap::iterator it3 = m_floatParameterUniforms.find(name);
            if (it3 != m_floatParameterUniforms.end()) {
                it3->second.m_values.front() = value;
            }
            else {
                ControlObjectTargetMap::iterator it4 = m_controlObjectTargets.find(name);
                if (it4 != m_controlObjectTargets.end()) {
                    it4->second.m_value = value;
                }
            }
        }
    }
}

void
Effect::pushLoopCounter(const String &name, size_t scriptIndex, LoopCounter::Stack &counterStack)
{
    size_t count = 0;
    if (counterStack.empty() || counterStack.back().m_last != 0) {
        Vector4 value;
        if (name.empty() || !findParameterUniform(name, value)) {
            m_logger->log("LoopByCount \"%s\" at %d in \"%s\" has no parameter", name.c_str(), scriptIndex,
                nameConstString());
        }
        else if (value.x > 0 && value.x < static_cast<nanoem_f32_t>(UINT32_MAX)) {
            count = static_cast<size_t>(value.x);
        }
    }
    counterStack.push_back(LoopCounter(name, count, scriptIndex));
    SG_PUSH_GROUPF("Effect::pushLoopCounter(name=%s)", name.c_str());
}

void
Effect::handleLoopGetIndex(const String &name, const LoopCounter::Stack &counterStack, const effect::Pass *pass)
{
    if (!counterStack.empty() && !name.empty()) {
        const Vector4 index(static_cast<nanoem_f32_t>(counterStack.back().m_offset));
        setParameterUniform(name, index);
        if (pass) {
            // The pass is already executing. Refresh its registers as well as
            // the parameter used by the next pass.
            writeUniformBuffer(name, pass, index);
        }
    }
    else {
        m_logger->log("LoopGetIndex \"%s\" in \"%s\" cannot execute due to underflow", name.c_str(), nameConstString());
    }
}

void
Effect::popLoopCounter(LoopCounter::Stack &counterStack, size_t &scriptIndex)
{
    if (!counterStack.empty()) {
        LoopCounter &counter = counterStack.back();
        if (++counter.m_offset < counter.m_last) {
            scriptIndex = counter.m_gotoScriptIndex;
        }
        else {
            counterStack.pop_back();
            SG_POP_GROUP();
        }
    }
    else {
        m_logger->log("LoopEnd at %d in \"%s\" cannot execute due to underflow", scriptIndex, nameConstString());
    }
}

void
Effect::setRenderTargetColorImageDescription(const IDrawable *drawable, size_t renderTargetIndex, const String &value)
{
    sg_image_desc &destColorImageDescription = m_currentNamedPrimaryRenderTargetColorImageDescription.second;
    if (!value.empty()) {
        SG_PUSH_GROUPF(
            "Effect::setRenderTargetColorImageDescription(index=%d, name=%s)", renderTargetIndex, value.c_str());
        const NamedRenderTargetColorImageContainerMap *containers =
            findNamedRenderTargetColorImageContainerMap(drawable);
        NamedRenderTargetColorImageContainerMap::const_iterator it = containers->find(value);
        if (it != containers->end()) {
            const RenderTargetColorImageContainer *container = it->second;
            const sg_image_desc &sourceColorImageDescription = container->colorImageDescription();
            m_currentRenderTargetPassDescription.color_attachments[renderTargetIndex].image =
                container->colorImageHandle();
            if (renderTargetIndex == 0) {
                const String &name = m_currentNamedDepthStencilImageDescription.first;
                const sg_image_desc &dd = m_currentNamedDepthStencilImageDescription.second;
                destColorImageDescription = sourceColorImageDescription;
                m_currentNamedPrimaryRenderTargetColorImageDescription.first = value;
                if (!name.empty() &&
                    (sourceColorImageDescription.width != dd.width ||
                        sourceColorImageDescription.height != dd.height || sourceColorImageDescription.sample_count != dd.sample_count)) {
                    setRenderTargetDepthStencilImageDescription(name);
                }
            }
        }
        else {
            m_logger->log("Specified render color target \"%s\" at %d in \"%s\" cannot be found", value.c_str(),
                renderTargetIndex, nameConstString());
        }
        SG_POP_GROUP();
    }
    else {
        SG_PUSH_GROUPF("Effect::setRenderTargetColorImageDescription(index=%d, name=(null))", renderTargetIndex);
        m_currentRenderTargetPassDescription.color_attachments[renderTargetIndex].image = { SG_INVALID_ID };
        if (renderTargetIndex == 0) {
            Inline::clearZeroMemory(destColorImageDescription);
            m_currentNamedPrimaryRenderTargetColorImageDescription.first = String();
            if (!m_project->getOriginOffscreenRenderPassColorImageDescription(
                    m_currentRenderTargetPassDescription, destColorImageDescription) &&
                !m_project->getScriptExternalRenderPassColorImageDescription(
                    m_currentRenderTargetPassDescription, destColorImageDescription)) {
                if (m_scriptOrder == kScriptOrderTypePostProcess && m_project->isEffectResolveChainActive()) {
                    /* the resolve chain moved the post process viewport to the 1x image;
                       keep the whole effect chain single sampled to avoid mixed passes */
                    m_project->getViewportRenderPassResolvedColorImageDescription(
                        m_currentRenderTargetPassDescription, destColorImageDescription);
                }
                else {
                    m_project->getViewportRenderPassColorImageDescription(
                        m_currentRenderTargetPassDescription, destColorImageDescription);
                }
            }
        }
        SG_POP_GROUP();
    }
}

void
Effect::setRenderTargetDepthStencilImageDescription(const String &value)
{
    if (!value.empty()) {
        SG_PUSH_GROUPF("Effect::setRenderTargetDepthStencilImageDescription(name=%s)", value.c_str());
        RenderTargetDepthStencilImageContainerMap::iterator it = m_renderTargetDepthStencilImages.find(value);
        if (it != m_renderTargetDepthStencilImages.end()) {
            const sg_image_desc &colorImageDesc = m_currentNamedPrimaryRenderTargetColorImageDescription.second;
            RenderTargetDepthStencilImageContainer *container = it->second;
            sg_image_desc desc(container->depthStencilImageDescription());
            int width = colorImageDesc.width, height = colorImageDesc.height, sampleCount = colorImageDesc.sample_count;
            if (width > 0 && height > 0 && sampleCount > 0 &&
                (desc.width != width || desc.height != height || desc.sample_count != sampleCount)) {
                desc.width = width;
                desc.height = height;
                desc.sample_count = sampleCount;
            }
            m_currentRenderTargetPassDescription.depth_stencil_attachment.image = container->findImage(this, desc);
            m_currentNamedDepthStencilImageDescription = tinystl::make_pair(value, desc);
        }
        else {
            m_logger->log("Specified render depth stencil target \"%s\" cannot be found", value.c_str());
        }
        SG_POP_GROUP();
    }
    else {
        SG_PUSH_GROUP("Effect::setRenderTargetDepthStencilImageDescription(name=(null))");
        sg_image_desc &colorImageDesc = m_currentNamedDepthStencilImageDescription.second;
        Inline::clearZeroMemory(colorImageDesc);
        if (!m_project->getOriginOffscreenRenderPassDepthImageDescription(
                m_currentRenderTargetPassDescription, colorImageDesc)) {
            if (m_scriptOrder == kScriptOrderTypePostProcess && m_project->isEffectResolveChainActive()) {
                m_project->getViewportRenderPassResolvedDepthImageDescription(
                    m_currentRenderTargetPassDescription, colorImageDesc);
            }
            else if (m_scriptOrder == kScriptOrderTypePostProcess ||
                !m_project->getCurrentRenderPassDepthImageDescription(
                    m_currentRenderTargetPassDescription, colorImageDesc)) {
                m_project->getViewportRenderPassDepthImageDescription(
                    m_currentRenderTargetPassDescription, colorImageDesc);
            }
        }
        m_currentNamedDepthStencilImageDescription.first = String();
        m_currentNamedDepthStencilImageDescription.second.pixel_format = SG_PIXELFORMAT_DEPTH_STENCIL;
        SG_POP_GROUP();
    }
}

sg_pass
Effect::resetRenderPass(const IDrawable *drawable)
{
    const sg_bindings bindings = {};
    const sg_pass active = { SG_INVALID_ID };
    RenderTargetPlan plan;
    if (!prepareRenderPass(drawable, nameConstString(), bindings, active, plan, true)) {
        return active;
    }
    return plan.m_handle;
}

sg_pass
Effect::scriptExternalScenePass(sg_pass destination) const NANOEM_DECL_NOEXCEPT
{
    // Only the first ScriptExternal receives geometry. Its private screen texture
    // remains single-sampled and receives the resolved scene in ScriptExternal::blit.
    if (m_scriptOrder != kScriptOrderTypePostProcess || sg::is_valid(m_project->scriptExternalRenderPass()) ||
        !m_project->isEffectResolveChainActive() || isMetalEffectResourceConstrained()) {
        return destination;
    }
    const auto &target = m_currentNamedPrimaryRenderTargetColorImageDescription;
    const auto it = m_parameters.find(target.first);
    if (it == m_parameters.end() || it->second.m_shared ||
        !it->second.m_annotations.triBooleanAnnotation(kAntiAliasKeyLiteral, 1) ||
        m_project->findSharedRenderTargetImageContainer(target.first, nullptr)) {
        return destination;
    }
    const sg_image_desc &desc = target.second;
    const Vector2UI16 size(m_project->deviceScaleViewportPrimaryImageSize());
    const sg_pixel_format format = m_project->viewportPixelFormat();
    const bool compatible = desc.pixel_format == format ||
        (desc.pixel_format == SG_PIXELFORMAT_RGBA8 && format == SG_PIXELFORMAT_BGRA8) ||
        (desc.pixel_format == SG_PIXELFORMAT_BGRA8 && format == SG_PIXELFORMAT_RGBA8);
    return compatible && desc.width == size.x && desc.height == size.y && desc.sample_count == 1
        ? m_project->viewportPrimaryPass()
        : destination;
}

void
Effect::drawSceneRenderPass(const IDrawable *drawable, Pass *pass, sg_pipeline_desc &pd, sg_bindings &bindings)
{
    if (internalDrawRenderPass(drawable, pass, 0, 4, pd, bindings, kScriptClassTypeScene)) {
        generateRenderTargetMipmapImagesChain(drawable, m_currentNamedPrimaryRenderTargetColorImageDescription.first,
            m_currentNamedPrimaryRenderTargetColorImageDescription.second);
    }
}

void
Effect::drawGeometryRenderPass(
    const IDrawable *drawable, Pass *pass, int offset, int numIndices, sg_pipeline_desc &pd, sg_bindings &bindings)
{
    internalDrawRenderPass(drawable, pass, offset, numIndices, pd, bindings, kScriptClassTypeObject);
}

void
Effect::clearRenderPass(const IDrawable *drawable, const char *name, const String &target, effect::Pass *nextPass)
{
    const bool color = StringUtils::equalsIgnoreCase(target.c_str(), "Color");
    const bool depth = StringUtils::equalsIgnoreCase(target.c_str(), "Depth");
    if (!color && !depth) {
        m_logger->log("Unknown Clear target %s in %s", target.c_str(), name);
        return;
    }
    const sg_pass active = { SG_INVALID_ID };
    const sg_bindings bindings = {};
    RenderTargetPlan plan;
    if (!prepareRenderPass(drawable, name, bindings, active, plan, false)) {
        return;
    }
    if (color && nextPass && !m_textureValueTargets.empty()) {
        setTextureValues(*findNamedRenderTargetColorImageContainerMap(drawable), nextPass, true);
    }
    sg_pass_action pa = {};
    for (int i = 0; i < plan.m_format.numColorAttachments(); ++i) {
        sg_color_attachment_action &action = pa.colors[i];
        action.action = color ? SG_ACTION_CLEAR : SG_ACTION_LOAD;
        if (color) {
            memcpy(&action.value, glm::value_ptr(m_clearColor), sizeof(action.value));
        }
    }
    pa.depth.action = pa.stencil.action = depth ? SG_ACTION_CLEAR : SG_ACTION_LOAD;
    pa.depth.value = m_clearDepth;
    m_project->clearRenderPass(m_project->sharedSerialDrawQueue(), plan.m_handle, pa, plan.m_format);
    if (color) {
        plan.write();
    }
}

void
Effect::attachEffectIncludePathSet(FileEntityMap &allAttachments) const
{
    const StringList &includePaths = allIncludePaths();
    const URI &fileURI = this->fileURI();
    const String &effectBasePath = URI::stringByDeletingLastPathComponent(filename());
    for (StringList::const_iterator it = includePaths.begin(), end = includePaths.end(); it != end; ++it) {
        const String &includedFilePath = *it,
                     &canonicalizedIncludedFilePath = FileUtils::canonicalizePath(effectBasePath, includedFilePath);
        const URI &resolvedIncludedFileURI = Project::resolveArchiveURI(fileURI, includedFilePath);
        allAttachments.insert(tinystl::make_pair(canonicalizedIncludedFilePath, resolvedIncludedFileURI));
    }
}

void
Effect::attachEffectImageResource(FileEntityMap &allAttachments) const
{
    const Effect::ImageResourceList &allTextureResources = this->allImageResources();
    for (Effect::ImageResourceList::const_iterator it = allTextureResources.begin(), end = allTextureResources.end();
         it != end; ++it) {
        const Effect::ImageResourceParameter &parameter = *it;
        allAttachments.insert(tinystl::make_pair(parameter.m_filename, parameter.m_fileURI));
    }
}

void
Effect::addSemanticParameterHandler(const char *const name, SemanticParameterHandler value)
{
    m_semanticParameterHandlers.insert(tinystl::make_pair(String(name), value));
}

void
Effect::addImageFormat(const char *const name, sg_pixel_format value)
{
    static const char *kPrefixes[] = { "", "FMT_", "D3DFMT_" };
    for (size_t i = 0; i < BX_COUNTOF(kPrefixes); i++) {
        m_imageFormats.insert(tinystl::make_pair(PrivateEffectUtils::concatPrefix(name, kPrefixes[i]), value));
    }
}

} /* namespace nanoem */
