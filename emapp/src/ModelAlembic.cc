/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/Model.h"

#include "emapp/Error.h"
#include "emapp/FileUtils.h"
#include "emapp/ImageLoader.h"
#include "emapp/Progress.h"
#include "emapp/Project.h"
#include "emapp/StringUtils.h"
#include "emapp/model/AlembicCache.h"
#include "emapp/private/CommonInclude.h"

#if defined(NANOEM_ENABLE_ALEMBIC)
#include <algorithm>
#include <cmath>
#include <memory>
#include <sstream>
#include <unordered_map>
#endif

namespace nanoem {

StringList
Model::importableExtensions()
{
    StringList extensions(loadableExtensions());
#if defined(NANOEM_ENABLE_ALEMBIC)
    extensions.push_back("abc");
#endif
    return extensions;
}

bool
Model::isAlembicFile(const URI &fileURI)
{
#if defined(NANOEM_ENABLE_ALEMBIC)
    return !fileURI.hasFragment() && StringUtils::equalsIgnoreCase(fileURI.pathExtension().c_str(), "abc");
#else
    BX_UNUSED_1(fileURI);
    return false;
#endif
}

bool
Model::isAlembic() const NANOEM_DECL_NOEXCEPT
{
    return m_alembic != nullptr;
}

#if defined(NANOEM_ENABLE_ALEMBIC)
namespace {

struct MaterialData {
    Vector4 ambient = Vector4(0.35f);
    Vector4 diffuse = Vector4(0.8f);
    Vector4 specular = Vector4(0);
    float opacity = 1, power = 1, lum = 0;
    std::string texture;
};
typedef std::unordered_map<std::string, MaterialData> MaterialLibrary;

std::string
restOfLine(std::istringstream &stream)
{
    std::string value;
    std::getline(stream >> std::ws, value);
    value.erase(value.find_last_not_of(" \t\r\n") + 1);
    if (value.size() > 1 && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
    }
    return value;
}

void
readMaterialLibrary(const URI &fileURI, const Project *project, MaterialLibrary &materials)
{
    String path(fileURI.absolutePathByDeletingPathExtension());
    path.append(".mtl");
    const URI libraryURI(URI::createFromFilePath(path));
    FileReaderScope reader(project->translator());
    Error error;
    if (!FileUtils::exists(libraryURI) || !reader.open(libraryURI, error) ||
        reader.reader()->size() > 16 * 1024 * 1024) {
        return;
    }
    ByteArray bytes;
    FileUtils::read(reader, bytes, error);
    if (bytes.empty() || error.hasReason()) {
        return;
    }
    std::string text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (text.compare(0, 3, "\xef\xbb\xbf") == 0) {
        text.erase(0, 3);
    }
#if BX_PLATFORM_WINDOWS
    // MMD bridge writes its MTL using the system ANSI code page.
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1, nullptr, 0)) {
        MutableWideString wide;
        MutableString utf8;
        const UINT codePage = GetACP() == 932 ? 932 : 936;
        StringUtils::getWideCharString(text.c_str(), wide, codePage);
        StringUtils::getMultiBytesString(wide.data(), utf8);
        text = utf8.data();
    }
#endif
    std::istringstream input(text);
    std::string line;
    MaterialData *current = nullptr;
    while (std::getline(input, line)) {
        std::istringstream stream(line);
        stream.imbue(std::locale::classic());
        std::string key;
        stream >> key;
        if (key == "newmtl") {
            current = &materials[restOfLine(stream)];
        }
        else if (current) {
            if (key == "map_Kd") {
                current->texture = restOfLine(stream);
            }
            else if (key == "Ka" || key == "Kd" || key == "Ks") {
                Vector4 &c = key == "Ka" ? current->ambient : key == "Kd" ? current->diffuse : current->specular;
                stream >> c.x >> c.y >> c.z;
            }
            else if (key == "Ns") {
                stream >> current->power;
            }
            else if (key == "d") {
                stream >> current->opacity;
            }
            else if (key == "Tr") {
                float transparent;
                if (stream >> transparent) {
                    current->opacity = 1 - transparent;
                }
            }
            else if (key == "lum") {
                stream >> current->lum;
            }
        }
    }
}

MaterialData
findMaterial(const MaterialLibrary &materials, const std::string &name)
{
    auto it = materials.find(name);
    if (it == materials.end() && name.compare(0, 5, "mesh_") == 0) {
        const size_t sep = name.find("_material_", 5);
        if (sep != std::string::npos) {
            it = materials.find("material_" + name.substr(5, sep - 5) + "_" + name.substr(sep + 10));
        }
    }
    MaterialData result;
    if (it != materials.end()) {
        result = it->second;
        // Bridge mode 0 writes black colors and zero opacity as placeholders.
        if (result.lum == 1 && result.power == 0 && Vector3(result.diffuse) == Vector3(0) &&
            Vector3(result.ambient) == Vector3(0) && Vector3(result.specular) == Vector3(0)) {
            result.ambient = Vector4(0.4f);
            result.diffuse = Vector4(1);
            result.opacity = 1;
        }
    }
    return result;
}

// CLO/Marvelous Designer can export a single atlas and no MTL. Only probe
// files next to the chosen archive with the exact same basename.
String
findAtlas(const URI &uri)
{
    const String base(URI::stringByDeletingPathExtension(uri.lastPathComponent()));
    for (const char *suffix : { "_diffuse_1001.png", "_diffuse.png", "_diffuse_1001.jpg", "_diffuse.jpg" }) {
        String filename(base);
        filename.append(suffix);
        if (FileUtils::exists(Project::resolveArchiveURI(uri, filename))) {
            return filename;
        }
    }
    return String();
}

bool
isTextureFile(const URI &uri)
{
    const String extension(uri.pathExtension());
    for (const char *type : { "png", "jpg", "jpeg", "bmp", "tga", "dds", "psd", "gif", "hdr", "pic", "ppm", "pgm" }) {
        if (StringUtils::equalsIgnoreCase(extension.c_str(), type)) {
            return true;
        }
    }
    return false;
}

URI
findTexture(const URI &uri, const MaterialData &data, const String &atlas, bool keepMissing)
{
    if (data.texture.empty()) {
        return atlas.empty() ? URI() : Project::resolveArchiveURI(uri, atlas);
    }
    String texture;
    FileUtils::canonicalizePathSeparator(data.texture.c_str(), texture);
    const char *path = texture.c_str();
    const bool absolute = path[0] == '/' || (texture.size() >= 3 && path[1] == ':' && path[2] == '/');
    URI target(absolute ? URI::createFromFilePath(texture) : Project::resolveArchiveURI(uri, texture));
    if (!isTextureFile(target)) {
        return URI();
    }
    if (FileUtils::exists(target)) {
        return target;
    }
    const URI local(Project::resolveArchiveURI(uri, URI::lastPathComponent(texture)));
    return FileUtils::exists(local) ? local : keepMissing ? target : URI();
}

String
partKey(const model::AlembicCache::Part &part)
{
    return String(("alembic.part." + part.path + "/" + part.name).c_str());
}

String
layoutKey(size_t index)
{
    return String(("alembic.layout." + std::to_string(index)).c_str());
}

String
layoutValue(const model::AlembicCache::Part &part)
{
    return String(
        (std::to_string(part.numPoints) + " " + std::to_string(part.numIndices) + " " + part.path + "/" + part.name)
            .c_str());
}

void
setMaterialData(nanoem_mutable_model_material_t *material, nanoem_unicode_string_factory_t *factory,
    const std::string &name, const MaterialData &data, nanoem_status_t &status)
{
    StringUtils::UnicodeStringScope scope(factory);
    if (StringUtils::tryGetString(factory, name.c_str(), name.size(), scope)) {
        nanoemMutableModelMaterialSetName(material, scope.value(), NANOEM_LANGUAGE_TYPE_JAPANESE, &status);
        nanoemMutableModelMaterialSetName(material, scope.value(), NANOEM_LANGUAGE_TYPE_ENGLISH, &status);
    }
    nanoemMutableModelMaterialSetAmbientColor(material, glm::value_ptr(data.ambient));
    nanoemMutableModelMaterialSetDiffuseColor(material, glm::value_ptr(data.diffuse));
    nanoemMutableModelMaterialSetSpecularColor(material, glm::value_ptr(data.specular));
    nanoemMutableModelMaterialSetSpecularPower(material, data.power);
    nanoemMutableModelMaterialSetDiffuseOpacity(material, glm::clamp(data.opacity, 0.0f, 1.0f));
    nanoemMutableModelMaterialSetCullingDisabled(material, true);
    nanoemMutableModelMaterialSetCastingShadowEnabled(material, true);
    nanoemMutableModelMaterialSetCastingShadowMapEnabled(material, true);
    nanoemMutableModelMaterialSetShadowMapEnabled(material, true);
    nanoemMutableModelMaterialSetToonShared(material, true);
    nanoemMutableModelMaterialSetToonTextureIndex(material, 0);
}

void
addMaterial(nanoem_mutable_model_t *model, nanoem_unicode_string_factory_t *factory, const std::string &name,
    const MaterialData &data, nanoem_status_t &status)
{
    nanoem_model_t *origin = nanoemMutableModelGetOriginObject(model);
    nanoem_mutable_model_material_t *material = nanoemMutableModelMaterialCreate(origin, &status);
    setMaterialData(material, factory, name, data, status);
    // The PMX metadata deliberately owns no indices. Editor and physics code
    // see an empty mesh, while all rendering passes use the cache's part ranges.
    nanoemMutableModelInsertMaterialObject(model, material, -1, &status);
    nanoemMutableModelMaterialDestroy(material);
}

} /* namespace anonymous */

struct Model::AlembicState {
    model::AlembicCache cache;
    const model::AlembicCache::Frame *frame = nullptr;
    model::AlembicCache::Settings lastSettings;
    URIList textures;
    double lastTime = -1;
    bool playing = false;
    bool failed = false;
    bool missing = false;
};

bool
Model::createAlembicMetadata(const URI &fileURI, const String &comment, Error &error)
{
    NewModelDescription desc;
    desc.m_name[0] = desc.m_name[1] = URI::stringByDeletingPathExtension(fileURI.lastPathComponent());
    desc.m_comment[0] = desc.m_comment[1] = comment;
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    ByteArray metadata;
    generateNewModelData(desc, m_project->unicodeStringFactory(), metadata, status);
    if (status != NANOEM_STATUS_SUCCESS) {
        error = Error("Cannot create Alembic model.", status, Error::kDomainTypeNanoem);
        return false;
    }
    return load(metadata, error);
}

bool
Model::loadAlembic(const URI &fileURI, Error &error)
{
    std::unique_ptr<AlembicState> state(new AlembicState);
    std::string reason;
    model::AlembicCache &cache = state->cache;
    if (!cache.open(fileURI.absolutePathConstString(), reason)) {
        error =
            Error(reason.c_str(), "Choose a fixed-topology Ogawa or HDF5 Alembic mesh.", Error::kDomainTypeApplication);
        return false;
    }
    String comment;
    StringUtils::format(comment, "Alembic / %s\n%u points, %u parts\n%.3f s, scale %.4g\n%s",
        cache.isHDF5() ? "HDF5" : "Ogawa", Inline::saturateInt32U(cache.numPoints()),
        Inline::saturateInt32U(cache.parts().size()), cache.duration(), cache.settings().scale,
        fileURI.absolutePathConstString());
    if (!createAlembicMetadata(fileURI, comment, error)) {
        return false;
    }
    nanoem_unicode_string_factory_t *factory = m_project->unicodeStringFactory();
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    MaterialLibrary materials;
    readMaterialLibrary(fileURI, m_project, materials);
    const String atlas(materials.empty() ? findAtlas(fileURI) : String());
    auto *model = nanoemMutableModelCreateAsReference(m_opaque, &status);
    for (const auto &part : cache.parts()) {
        const auto data = findMaterial(materials, part.name);
        state->textures.push_back(findTexture(fileURI, data, atlas, true));
        addMaterial(model, factory, part.name, data, status);
        if (status != NANOEM_STATUS_SUCCESS) {
            break;
        }
    }
    nanoemMutableModelDestroy(model);
    if (status != NANOEM_STATUS_SUCCESS) {
        error = Error("Cannot create Alembic materials", status, Error::kDomainTypeNanoem);
        return false;
    }
    setFileURI(fileURI);
    m_alembic = state.release();
    return true;
}

bool
Model::loadMissingAlembic(const URI &fileURI, const StringMap &annotations, Error &error)
{
    // Keep bone, motion, material and effect handles alive without GPU geometry.
    // Older projects have part keys but no explicit material order.
    if (!isAlembicFile(fileURI) || !createAlembicMetadata(fileURI, fileURI.absolutePath(), error)) {
        return false;
    }
    std::unique_ptr<AlembicState> state(new AlembicState);
    auto *factory = m_project->unicodeStringFactory();
    nanoem_status_t status = NANOEM_STATUS_SUCCESS;
    auto *model = nanoemMutableModelCreateAsReference(m_opaque, &status);
    for (const auto &entry : annotations) {
        if (!StringUtils::equals(entry.first.c_str(), "alembic.part.", 13)) {
            continue;
        }
        const auto layout = annotations.find(layoutKey(state->textures.size()));
        const String name(
            layout != annotations.end() ? URI::lastPathComponent(layout->second) : URI::lastPathComponent(entry.first));
        addMaterial(model, factory, name.c_str(), MaterialData(), status);
        if (status != NANOEM_STATUS_SUCCESS) {
            break;
        }
        state->textures.push_back(URI());
    }
    nanoemMutableModelDestroy(model);
    if (status != NANOEM_STATUS_SUCCESS) {
        error = Error("Cannot restore Alembic materials.", status, Error::kDomainTypeNanoem);
        return false;
    }
    state->missing = true;
    setAnnotations(annotations);
    setFileURI(fileURI);
    m_alembic = state.release();
    return true;
}

bool
Model::relinkAlembic(const URI &fileURI, Error &error)
{
    if (!m_alembic || !m_alembic->missing || !isAlembicFile(fileURI)) {
        error = Error("Select the missing Alembic file.", 0, Error::kDomainTypeApplication);
        return false;
    }
    std::unique_ptr<AlembicState> candidate(new AlembicState);
    std::string reason;
    if (!candidate->cache.open(fileURI.absolutePathConstString(), reason)) {
        error = Error(reason.c_str(), fileURI.absolutePathConstString(), Error::kDomainTypeApplication);
        return false;
    }
    const auto &parts = candidate->cache.parts();
    nanoem_rsize_t count;
    auto materials = nanoemModelGetAllMaterialObjects(m_opaque, &count);
    bool matches = parts.size() == count;
    StringMap settings(m_annotations);
    for (size_t i = 0; matches && i < count; ++i) {
        const auto &part = parts[i];
        const auto layout = settings.find(layoutKey(i));
        const auto entry = settings.find(partKey(part));
        matches = entry != settings.end() && (layout == settings.end() || layout->second == layoutValue(part));
        if (matches && entry->second.size() > 2 && entry->second.c_str()[1] == 'R') {
            // Textures may have moved with the cache or stayed at their old locations.
            const String relative(entry->second.c_str() + 2);
            const String oldPath(FileUtils::canonicalizePath(m_fileURI.absolutePath(), relative));
            if (!FileUtils::exists(FileUtils::canonicalizePath(fileURI.absolutePath(), relative).c_str()) &&
                FileUtils::exists(oldPath.c_str())) {
                String value(entry->second.c_str(), 1);
                value.append("A");
                value.append(oldPath.c_str());
                entry->second = value;
            }
        }
    }
    if (!matches) {
        error = Error("The Alembic mesh or material layout differs from the saved project.",
            "Select the original cache or import the new file as another model.", Error::kDomainTypeApplication);
        return false;
    }
    MaterialLibrary library;
    readMaterialLibrary(fileURI, m_project, library);
    auto *factory = m_project->unicodeStringFactory();
    candidate->textures.resize(count);
    for (size_t i = 0; i < count; ++i) {
        nanoem_status_t status = NANOEM_STATUS_SUCCESS;
        auto *reference = nanoemMutableModelMaterialCreateAsReference(materials[i], &status);
        setMaterialData(reference, factory, parts[i].name, findMaterial(library, parts[i].name), status);
        nanoemMutableModelMaterialDestroy(reference);
        auto *material = model::Material::cast(materials[i]);
        material->reset(materials[i]);
        material->resetLanguage(materials[i], factory, m_project->castLanguage());
    }
    delete m_alembic;
    m_alembic = candidate.release();
    setFileURI(fileURI);
    URIList missing;
    restoreAlembicSettings(settings, missing);
    initializeAlembicBuffers();
    m_project->setBaseDuration(alembicDuration());
    setDirty(true);
    if (!missing.empty()) {
        Error("Cannot load Alembic texture.", missing.front().absolutePathConstString(), Error::kDomainTypeApplication)
            .notify(m_project->eventPublisher());
    }
    return !m_alembic->failed;
}

void
Model::loadAlembicImages(Progress &progress, Error &error)
{
    // Use the same URI keys for automatic, manual and restored assignments.
    for (size_t i = 0; i < m_alembic->textures.size(); ++i) {
        const URI uri(m_alembic->textures[i]);
        if (!uri.isEmpty()) {
            if (!progress.tryLoadingItem(uri)) {
                error = Error::cancelled();
                break;
            }
            Error inner;
            if (!setAlembicTexture(i, uri, inner) && !error.hasReason()) {
                error = inner;
            }
        }
        progress.increment();
    }
}

URI
Model::alembicTextureURI(nanoem_rsize_t index) const
{
    return m_alembic && index < m_alembic->textures.size() ? m_alembic->textures[index] : URI();
}

bool
Model::setAlembicTexture(nanoem_rsize_t index, const URI &imageURI, Error &error)
{
    nanoem_rsize_t count;
    auto materials = nanoemModelGetAllMaterialObjects(m_opaque, &count);
    if (!m_alembic || index >= count || index >= m_alembic->textures.size()) {
        return false;
    }
    auto *material = model::Material::cast(materials[index]);
    if (!material) {
        return false;
    }
    const IImageView *view = nullptr;
    if (!imageURI.isEmpty()) {
        if (!isTextureFile(imageURI)) {
            error = Error("Unsupported Alembic texture format.", imageURI.absolutePathConstString(),
                Error::kDomainTypeApplication);
            return false;
        }
        auto it = m_imageHandles.find(imageURI);
        if (it != m_imageHandles.end()) {
            view = it->second;
        }
        else {
            // The image may be on another drive. Use its full path as the
            // upload key and let the model own the image like a PMX texture.
            FileReaderScope reader(m_project->translator());
            if (!reader.open(imageURI, error)) {
                return false;
            }
            if (reader.reader()->size() > INT32_MAX) {
                error = Error("Alembic texture exceeds 2 GiB.", 0, Error::kDomainTypeApplication);
                return false;
            }
            ByteArray bytes;
            FileUtils::read(reader, bytes, error);
            if (bytes.empty() && !error.hasReason()) {
                error =
                    Error("Empty Alembic texture.", imageURI.absolutePathConstString(), Error::kDomainTypeApplication);
            }
            if (error.hasReason()) {
                return false;
            }
            const String key(imageURI.absolutePath());
            Image *image = nanoem_new(Image);
            image->setFilename(key);
            m_imageHandles[imageURI] = image;
            m_imageURIs[key] = imageURI;
            Error decodeError;
            view = m_project->sharedImageLoader()->decode(
                bytes, key, this, SG_WRAP_REPEAT, ImageLoader::kFlagsEnableMipmap, decodeError);
            if (!view || sg::query_image_state(image->handle()) != SG_RESOURCESTATE_VALID) {
                image->destroy();
                nanoem_delete(image);
                m_imageURIs.erase(m_imageURIs.find(key));
                m_imageHandles.erase(m_imageHandles.find(imageURI));
                error = decodeError.hasReason()
                    ? decodeError
                    : Error("Cannot load Alembic texture.", key.c_str(), Error::kDomainTypeApplication);
                return false;
            }
        }
    }
    const IImageView *previous = material->diffuseImage();
    material->setDiffuseImage(view);
    m_alembic->textures[index] = imageURI;
    setDirty(true);
    if (previous && previous != view) {
        // One atlas may cover several parts. Release it only on the last replacement.
        for (size_t i = 0; i < count; ++i) {
            const auto *other = model::Material::cast(materials[i]);
            if (other && other->diffuseImage() == previous) {
                return true;
            }
        }
        const auto key = m_imageURIs.find(previous->filename());
        if (key != m_imageURIs.end()) {
            const auto it = m_imageHandles.find(key->second);
            if (it != m_imageHandles.end() && it->second == previous) {
                Image *image = it->second;
                m_imageHandles.erase(it);
                m_imageURIs.erase(key);
                image->destroy();
                nanoem_delete(image);
            }
        }
    }
    return true;
}

nanoem_rsize_t
Model::bindAlembicTextures(const URI &sourceURI, Error &error)
{
    if (!alembicCache()) {
        return 0;
    }
    const bool library = StringUtils::equalsIgnoreCase(sourceURI.pathExtension().c_str(), "mtl");
    String path(sourceURI.absolutePathByDeletingPathExtension());
    path.append(".abc");
    const URI archiveURI(library ? URI::createFromFilePath(path) : sourceURI);
    MaterialLibrary materials;
    readMaterialLibrary(archiveURI, m_project, materials);
    const String atlas(materials.empty() ? findAtlas(archiveURI) : String());
    model::AlembicCache source;
    std::string reason;
    const bool same = fileURI() == archiveURI;
    const bool compare = !same && (!library || FileUtils::exists(archiveURI));
    if (compare && !source.open(archiveURI.absolutePathConstString(), reason)) {
        error = Error(reason.c_str(), 0, Error::kDomainTypeApplication);
        return 0;
    }
    nanoem_rsize_t matched = 0;
    const auto &parts = m_alembic->cache.parts();
    for (size_t index = 0; index < parts.size(); ++index) {
        const auto &part = parts[index];
        const auto *candidate = &part;
        if (compare) {
            candidate = nullptr;
            for (const auto &other : source.parts()) {
                if (part.matches(other)) {
                    if (candidate) {
                        candidate = nullptr;
                        break;
                    }
                    candidate = &other;
                }
            }
        }
        if (candidate) {
            const auto data = findMaterial(materials, candidate->name);
            const URI texture(findTexture(archiveURI, data, atlas, false));
            if (!texture.isEmpty()) {
                if (!setAlembicTexture(index, texture, error)) {
                    break;
                }
                ++matched;
            }
        }
    }
    if (!matched && !error.hasReason()) {
        error = Error("No matching textured Alembic parts.",
            "Choose a source ABC with matching geometry and UVs, a named MTL, or assign an image directly.",
            Error::kDomainTypeApplication);
    }
    return matched;
}

void
Model::saveAlembicSettings(StringMap &annotations) const
{
    if (!alembicCache()) {
        return; // Preserve the original annotations while the cache is offline.
    }
    const auto &cache = m_alembic->cache;
    const auto &s = cache.settings();
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream.precision(9);
    stream << s.scale << ' ' << s.translation[0] << ' ' << s.translation[1] << ' ' << s.translation[2] << ' '
           << s.startFrame << ' ' << s.flipZ << ' ' << s.flipV;
    annotations["alembic.transform"] = stream.str().c_str();
    annotations["alembic.recomputeNormals"] = s.recomputeNormals ? "1" : "0";
    nanoem_rsize_t count;
    auto materials = nanoemModelGetAllMaterialObjects(m_opaque, &count);
    for (size_t i = 0; i < count && i < cache.parts().size(); ++i) {
        const auto &part = cache.parts()[i];
        const String key(partKey(part));
        annotations[layoutKey(i)] = layoutValue(part);
        const auto *material = model::Material::cast(materials[i]);
        const auto &uri = m_alembic->textures[i];
        String value(material && material->isVisible() ? "1" : "0");
        if (!uri.isEmpty()) {
            const String relative(FileUtils::relativePath(uri.absolutePath(), fileURI().absolutePath()));
            value.append(relative.empty() ? "A" : "R");
            value.append(relative.empty() ? uri.absolutePathConstString() : relative.c_str());
        }
        annotations[key] = value;
    }
}

void
Model::restoreAlembicSettings(const StringMap &annotations, URIList &missingImages)
{
    if (!alembicCache()) {
        return;
    }
    auto &cache = m_alembic->cache;
    const auto normals = annotations.find("alembic.recomputeNormals");
    if (normals != annotations.end()) {
        cache.settings().recomputeNormals = normals->second == String("1");
    }
    const auto it = annotations.find("alembic.transform");
    if (it != annotations.end()) {
        std::istringstream stream(it->second.c_str());
        stream.imbue(std::locale::classic());
        auto s = cache.settings();
        if ((stream >> s.scale >> s.translation[0] >> s.translation[1] >> s.translation[2] >> s.startFrame >> s.flipZ >>
                s.flipV) &&
            std::isfinite(s.scale) && s.scale > 0 && std::isfinite(s.translation[0]) &&
            std::isfinite(s.translation[1]) && std::isfinite(s.translation[2])) {
            cache.settings() = s;
            m_project->setBaseDuration(alembicDuration());
        }
    }
    nanoem_rsize_t count;
    auto materials = nanoemModelGetAllMaterialObjects(m_opaque, &count);
    for (size_t i = 0; i < count && i < cache.parts().size(); ++i) {
        const auto &part = cache.parts()[i];
        const String key(partKey(part));
        const auto entry = annotations.find(key);
        if (entry == annotations.end() || entry->second.empty()) {
            continue;
        }
        const auto &value = entry->second;
        auto *material = model::Material::cast(materials[i]);
        if (material) {
            material->setVisible(value.c_str()[0] != '0');
        }
        URI uri;
        if (value.size() > 2) {
            const String path(value.c_str() + 2);
            uri = URI::createFromFilePath(
                value.c_str()[1] == 'R' ? FileUtils::canonicalizePath(fileURI().absolutePath(), path) : path);
        }
        if (uri == m_alembic->textures[i]) {
            // Automatic assignments record the path before decoding the file.
            if (!uri.isEmpty() && (!material || !material->diffuseImage())) {
                missingImages.push_back(uri);
            }
            continue;
        }
        Error error;
        if (!setAlembicTexture(i, uri, error)) {
            // Don't display an unrelated automatic atlas in place of a missing
            // override. Keep the saved path until the user clears or replaces it.
            Error ignored;
            setAlembicTexture(i, URI(), ignored);
            m_alembic->textures[i] = uri;
            missingImages.push_back(uri);
        }
    }
}

void
Model::destroyAlembic()
{
    delete m_alembic;
    m_alembic = nullptr;
}

model::AlembicCache *
Model::alembicCache() const NANOEM_DECL_NOEXCEPT
{
    return m_alembic && !m_alembic->missing ? &m_alembic->cache : nullptr;
}

nanoem_frame_index_t
Model::alembicDuration() const NANOEM_DECL_NOEXCEPT
{
    const auto *cache = alembicCache();
    const double end =
        cache ? cache->settings().startFrame + std::ceil(cache->duration() * m_project->baseFPS() - 1e-6) : 0;
    return nanoem_frame_index_t(glm::clamp(end, 0.0, double(Project::kMaximumBaseDuration)));
}

void
Model::setAlembicVertexLayout(sg_layout_desc &layout)
{
    typedef model::AlembicCache::Vertex Vertex;
    layout.buffers[0].stride = sizeof(Vertex);
    layout.attrs[0] = sg_vertex_attr_desc { 0, offsetof(Vertex, position), SG_VERTEXFORMAT_FLOAT3 };
    layout.attrs[1] = sg_vertex_attr_desc { 0, offsetof(Vertex, normal), SG_VERTEXFORMAT_FLOAT3 };
    layout.attrs[2] = sg_vertex_attr_desc { 0, offsetof(Vertex, uv), SG_VERTEXFORMAT_FLOAT2 };
    for (int i = 3; i < 7; ++i) {
        layout.attrs[i] = sg_vertex_attr_desc { 0, offsetof(Vertex, extraUV), SG_VERTEXFORMAT_UBYTE4N };
    }
    layout.attrs[7] = sg_vertex_attr_desc { 0, offsetof(Vertex, info), SG_VERTEXFORMAT_UBYTE4N };
}

void
Model::initializeAlembicBuffers()
{
    if (!alembicCache()) {
        return;
    }
    const auto &cache = m_alembic->cache;
    sg_buffer_desc vertices = {};
    vertices.usage = SG_USAGE_STREAM;
    vertices.size = cache.numVertices() * sizeof(model::AlembicCache::Vertex);
    m_vertexBuffers[0] = sg::make_buffer(&vertices);
    m_vertexBuffers[1] = sg::make_buffer(&vertices);
    sg_buffer_desc indices = {};
    indices.type = SG_BUFFERTYPE_INDEXBUFFER;
    indices.usage = SG_USAGE_IMMUTABLE;
    indices.data.ptr = cache.indices().data();
    indices.data.size = indices.size = cache.indices().size() * sizeof(uint32_t);
    m_indexBuffer = sg::make_buffer(&indices);
    if (sg::query_buffer_state(m_indexBuffer) != SG_RESOURCESTATE_VALID ||
        sg::query_buffer_state(m_vertexBuffers[0]) != SG_RESOURCESTATE_VALID ||
        sg::query_buffer_state(m_vertexBuffers[1]) != SG_RESOURCESTATE_VALID) {
        m_alembic->failed = true;
        Error("Cannot allocate Alembic GPU buffers.", "Reduce mesh density or free GPU memory.",
            Error::kDomainTypeApplication)
            .notify(m_project->eventPublisher());
        return;
    }
    updateAlembicBuffer();
}

void
Model::updateAlembicBuffer()
{
    auto &state = *m_alembic;
    if (state.missing) {
        return;
    }
    const auto &settings = state.cache.settings();
    const double seconds = m_project->effectTimeSeconds(true).x - double(settings.startFrame) / m_project->baseFPS();
    const double time = glm::clamp(seconds, 0.0, state.cache.duration());
    const bool playing = m_project->isPlaying() && seconds >= 0;
    const bool starting = playing && !state.playing;
    state.playing = playing;
    const bool unchanged = std::abs(time - state.lastTime) < 1e-7 && settings == state.lastSettings;
    if (state.failed || (unchanged && !starting)) {
        return;
    }
    std::string reason;
    const double step = playing ? 1.0 / m_project->preferredMotionFPS() : 0;
    const bool wasValid = state.frame != nullptr;
    state.frame = state.cache.read(time, step, reason);
    // Starting playback on the displayed sample primes the worker without
    // submitting another GPU update for the same vertices.
    if (state.frame && (!unchanged || !wasValid)) {
        const auto &vertices = state.frame->vertices;
        sg::update_buffer(m_vertexBuffers[m_stageVertexBufferIndex], vertices.data(),
            Inline::saturateInt32(vertices.size() * sizeof(vertices[0])));
        m_stageVertexBufferIndex = 1 - m_stageVertexBufferIndex;
    }
    else if (!state.frame && (wasValid || state.lastTime < 0)) {
        Error(reason.c_str(), "Check the Alembic file and sample layout.", Error::kDomainTypeApplication)
            .notify(m_project->eventPublisher());
    }
    state.lastTime = time;
    state.lastSettings = settings;
}

nanoem_rsize_t
Model::numRenderIndices(const nanoem_model_material_t *material, nanoem_rsize_t index) const
{
    if (m_alembic) {
        const auto *frame = m_alembic->frame;
        return frame && index < frame->visible.size() ? m_alembic->cache.parts()[index].numIndices : 0;
    }
    return nanoemModelMaterialGetNumVertexIndices(material);
}

bool
Model::isAlembicPartVisible(nanoem_rsize_t index) const
{
    return !m_alembic ||
        (m_alembic->frame && index < m_alembic->frame->visible.size() && m_alembic->frame->visible[index]);
}
#else

bool
Model::loadAlembic(const URI &, Error &error)
{
    error = Error("This build has no Alembic support.", 0, Error::kDomainTypeApplication);
    return false;
}

void
Model::destroyAlembic()
{
}
void
Model::setAlembicVertexLayout(sg_layout_desc &)
{
}
void
Model::initializeAlembicBuffers()
{
}
void
Model::updateAlembicBuffer()
{
}
bool
Model::isAlembicPartVisible(nanoem_rsize_t) const
{
    return true;
}
model::AlembicCache *
Model::alembicCache() const NANOEM_DECL_NOEXCEPT
{
    return nullptr;
}
nanoem_frame_index_t
Model::alembicDuration() const NANOEM_DECL_NOEXCEPT
{
    return 0;
}
nanoem_rsize_t
Model::numRenderIndices(const nanoem_model_material_t *material, nanoem_rsize_t) const
{
    return nanoemModelMaterialGetNumVertexIndices(material);
}
#endif

nanoem_rsize_t
Model::numRenderVertices() const NANOEM_DECL_NOEXCEPT
{
#if defined(NANOEM_ENABLE_ALEMBIC)
    if (m_alembic) {
        return m_alembic->missing ? 0 : m_alembic->cache.numVertices();
    }
#endif
    nanoem_rsize_t count;
    nanoemModelGetAllVertexObjects(m_opaque, &count);
    return count;
}

} /* namespace nanoem */
