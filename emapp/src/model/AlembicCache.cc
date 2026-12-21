/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/model/AlembicCache.h"

#if defined(NANOEM_ENABLE_ALEMBIC)
#include <Alembic/AbcCoreHDF5/All.h>
#include <Alembic/AbcCoreOgawa/All.h>
#include <Alembic/AbcGeom/All.h>
#include <Imath/ImathMatrixAlgo.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#if defined(_WIN32)
#include <windows.h>
#endif
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#if defined(NANOEM_ENABLE_TBB)
#include <tbb/parallel_for.h>
#endif

namespace nanoem {
namespace model {
namespace {

namespace Abc = Alembic::AbcGeom;
typedef Abc::index_t Index;
typedef Abc::ISampleSelector Selector;
using Imath::M44d;
using Imath::V2f;
using Imath::V3f;

const size_t kMaxVertices = INT32_MAX / sizeof(AlembicCache::Vertex);
const size_t kMaxIndices = INT32_MAX / sizeof(uint32_t);
const size_t kPrefetchBytes = 64 * 1024 * 1024;
const double kTimeEpsilon = 1e-7;

// Static HDF5 on Windows does not provide a thread-safe build. Include opening
// (which probes the file type) and closing the last SDK handles in this lock.
std::mutex g_hdf5Mutex;

void
require(bool condition, const std::string &reason)
{
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

struct Range {
    double first = std::numeric_limits<double>::max();
    double last = std::numeric_limits<double>::lowest();

    template <typename T>
    void
    include(const T &property)
    {
        const size_t count = property.getNumSamples();
        if (count > 1) {
            const auto sampling = property.getTimeSampling();
            const double begin = sampling->getSampleTime(0), end = sampling->getSampleTime(count - 1);
            require(std::isfinite(begin) && std::isfinite(end) && begin <= end, "Invalid Alembic sample times");
            first = std::min(first, begin);
            last = std::max(last, end);
        }
    }
};

struct SampleTime {
    Index a = 0, b = 0;
    float fraction = 0;
    template <typename T> SampleTime(const T &property, double seconds)
    {
        const size_t count = property.getNumSamples();
        if (count > 1 && !property.isConstant()) {
            const auto ts = property.getTimeSampling();
            const auto lo = ts->getFloorIndex(seconds, count);
            a = b = lo.first;
            if (seconds > lo.second + kTimeEpsilon && size_t(a + 1) < count) {
                const double next = ts->getSampleTime(a + 1);
                if (seconds >= next - kTimeEpsilon) {
                    a = ++b;
                }
                else {
                    ++b;
                    fraction = float((seconds - lo.second) / (next - lo.second));
                }
            }
        }
    }
};

// Reuse the higher sample across successive subframes. Do not enable the
// SDK's unbounded archive-wide sample cache.
template <typename Property> struct Channel {
    typedef typename Property::sample_ptr_type Sample;
    Property property;
    Sample lo, hi;
    Index lower = -1, upper = -1;
    float fraction = 0;
    size_t count = 0;

    void
    init(Property p, Range &range)
    {
        property = p;
        require(property && property.getNumSamples(), "Missing Alembic attribute samples");
        range.include(property);
        lo = property.getValue();
        lower = 0;
        require(lo && lo->size() > 0, "Empty Alembic attribute sample");
        count = lo->size();
    }
    void
    read(double seconds)
    {
        const SampleTime key(property, seconds);
        if (lower != key.a) {
            if (upper == key.a) {
                lo.swap(hi);
                std::swap(lower, upper);
            }
            else {
                hi.reset();
                upper = -1;
                lo = get(key.a);
                lower = key.a;
            }
        }
        if (key.b != key.a && upper != key.b) {
            hi = get(key.b);
            upper = key.b;
        }
        fraction = key.fraction;
    }
    Sample
    get(Index index)
    {
        Sample sample = property.getValue(Selector(index));
        require(sample && sample->size() == count, "Animated Alembic attribute changed size");
        return sample;
    }
    typename Property::value_type
    value(uint32_t index) const
    {
        const auto &a = (*lo)[index];
        return fraction > 0 ? a + ((*hi)[index] - a) * fraction : a;
    }
};

struct AttributeMap {
    Abc::UInt32ArraySamplePtr indices;
    Abc::GeometryScope scope = Abc::kUnknownScope;
    size_t size = 0;

    template <typename Param>
    void
    init(Param param, size_t n, size_t points, size_t faces, size_t corners)
    {
        scope = param.getScope();
        if (param.isIndexed()) {
            auto property = param.getIndexProperty();
            require(property.isConstant(), "Animated Alembic attribute indices are unsupported");
            indices = property.getValue();
            require(bool(indices), "Missing Alembic attribute indices");
        }
        size = n;
        const size_t length = indices ? indices->size() : n;
        // Some MMD bridge versions write vertex scope on a per-corner UV array.
        if (scope == Abc::kUniformScope && length == faces) {
            return;
        }
        if (length == corners && (length != points || scope == Abc::kFacevaryingScope)) {
            scope = Abc::kFacevaryingScope;
        }
        else if (length == points) {
            scope = Abc::kVertexScope;
        }
        else if (length == 1) {
            scope = Abc::kConstantScope;
        }
        else if (length == faces) {
            scope = Abc::kUniformScope;
        }
        else {
            throw std::runtime_error("Invalid Alembic attribute layout");
        }
    }
    uint32_t
    resolve(uint32_t vertex, uint32_t face, uint32_t corner) const
    {
        if (!size) {
            return 0;
        }
        const uint32_t index = scope == Abc::kFacevaryingScope ? corner
            : scope == Abc::kVertexScope                       ? vertex
            : scope == Abc::kUniformScope                      ? face
                                                               : 0;
        const uint32_t result = indices ? (*indices)[index] : index;
        if (result >= size) {
            throw std::runtime_error("Alembic attribute index out of bounds");
        }
        return result;
    }
};

struct Corner {
    uint32_t point, uv, normal;
    bool
    operator==(const Corner &other) const
    {
        return point == other.point && uv == other.uv && normal == other.normal;
    }
};
struct HashCorner {
    size_t
    operator()(const Corner &v) const
    {
        return (size_t(v.point) * 73856093) ^ (size_t(v.uv) * 19349663) ^ (size_t(v.normal) * 83492791);
    }
};

struct Node {
    Abc::IXformSchema transform;
    Abc::IVisibilityProperty visibility;
    int parent;
    M44d world;
    bool visible = true;
    void
    update(double time, const std::vector<Node> &nodes)
    {
        visible = parent < 0 || nodes[parent].visible;
        if (visibility && visibility.getNumSamples()) {
            const int value = visibility.getValue(Selector(time, Selector::kFloorIndex));
            if (value != Abc::kVisibilityDeferred) {
                visible = value != Abc::kVisibilityHidden;
            }
        }
        world = parent < 0 ? M44d() : nodes[parent].world;
        if (transform && transform.getNumSamples()) {
            const SampleTime key(transform, time);
            const auto sample = transform.getValue(Selector(key.a));
            M44d matrix = sample.getMatrix();
            if (key.fraction > 0) {
                const M44d next = transform.getValue(Selector(key.b)).getMatrix();
                const double t = key.fraction;
                M44d a(matrix), b(next);
                Imath::V3d sa, sb, ha, hb;
                if (Imath::extractAndRemoveScalingAndShear(a, sa, ha, false) &&
                    Imath::extractAndRemoveScalingAndShear(b, sb, hb, false)) {
                    matrix = Imath::slerpShortestArc(Imath::extractQuat(a), Imath::extractQuat(b), t).toMatrix44();
                    matrix[3][0] = a[3][0] + (b[3][0] - a[3][0]) * t;
                    matrix[3][1] = a[3][1] + (b[3][1] - a[3][1]) * t;
                    matrix[3][2] = a[3][2] + (b[3][2] - a[3][2]) * t;
                    matrix.shear(ha + (hb - ha) * t);
                    matrix.scale(sa + (sb - sa) * t);
                }
                else {
                    matrix += (next - matrix) * t;
                }
            }
            world = sample.getInheritsXforms() ? matrix * world : matrix;
        }
    }
};

struct Mesh {
    size_t node = 0, firstVertex = 0, firstPart = 0, numParts = 0, firstIndex = 0, numIndices = 0;
    Channel<Abc::IP3fArrayProperty> positions;
    Channel<Abc::IN3fArrayProperty> normals;
    Channel<Abc::IV2fArrayProperty> uvs;
    std::vector<Corner> corners;
    std::vector<uint32_t> normalTriangles;
    std::vector<V3f> smoothNormals;
    std::vector<V3f> interpolated;

    void
    reconstructNormals(const std::vector<uint32_t> &indices, const V3f *points)
    {
        if (normalTriangles.empty()) {
            smoothNormals.resize(positions.count);
            normalTriangles.reserve(numIndices);
            for (size_t i = 0; i < numIndices; ++i) {
                normalTriangles.push_back(corners[indices[firstIndex + i] - firstVertex].point);
            }
        }
        std::fill(smoothNormals.begin(), smoothNormals.end(), V3f(0));
        for (size_t i = 0; i < normalTriangles.size(); i += 3) {
            const uint32_t a = normalTriangles[i], b = normalTriangles[i + 1], c = normalTriangles[i + 2];
            const V3f &p = points[a];
            // Alembic faces wind clockwise. Smooth the original points before
            // splitting the surface at texture seams.
            const V3f n = (points[c] - p) % (points[b] - p);
            smoothNormals[a] += n;
            smoothNormals[b] += n;
            smoothNormals[c] += n;
        }
    }
    void
    read(double time, const Node &parent, const std::vector<uint32_t> &indices, AlembicCache::Frame &frame,
        const AlembicCache::Settings &settings)
    {
        std::fill_n(frame.visible.begin() + firstPart, numParts, uint8_t(parent.visible));
        if (!parent.visible) {
            return;
        }
        positions.read(time);
        if (uvs.count) {
            uvs.read(time);
        }
        const bool useNormals = normals.count && !settings.recomputeNormals;
        const V3f *points = positions.lo->get();
        if (useNormals) {
            normals.read(time);
        }
        else {
            // The same cloth point usually occurs in six triangle corners.
            // Interpolate it once per subframe before accumulating normals.
            if (positions.fraction > 0) {
                interpolated.resize(positions.count);
                const V3f *next = positions.hi->get();
                for (size_t i = 0; i < positions.count; ++i) {
                    interpolated[i] = points[i] + (next[i] - points[i]) * positions.fraction;
                }
                points = interpolated.data();
            }
            reconstructNormals(indices, points);
        }
        const Imath::M44f world(parent.world), normalMatrix(parent.world.inverse().transposed());
        const bool identity = world == Imath::M44f();
        const float sign = settings.flipZ ? -1.0f : 1.0f;
        AlembicCache::Vertex *vertices = frame.vertices.data() + firstVertex;
        const auto fill = [&](size_t first, size_t last) {
            for (size_t i = first; i < last; ++i) {
                const Corner &corner = corners[i];
                AlembicCache::Vertex *out = vertices + i;
                V3f p = useNormals && positions.fraction > 0 ? positions.value(corner.point) : points[corner.point];
                V3f n = useNormals ? normals.value(corner.normal) : smoothNormals[corner.point];
                if (!identity) {
                    world.multVecMatrix(p, p);
                    normalMatrix.multDirMatrix(n, n);
                }
                const float length = n.length2();
                n = length > 1e-20f && std::isfinite(length) ? n * (1.0f / std::sqrt(length)) : V3f(0, 1, 0);
                const auto &t = settings.translation;
                out->position[0] = p.x * settings.scale + t[0];
                out->position[1] = p.y * settings.scale + t[1];
                out->position[2] = p.z * settings.scale * sign + t[2];
                out->normal[0] = n.x;
                out->normal[1] = n.y;
                out->normal[2] = n.z * sign;
                const V2f uv = uvs.count ? uvs.value(corner.uv) : V2f(0);
                out->uv[0] = uv.x;
                out->uv[1] = settings.flipV ? 1.0f - uv.y : uv.y;
                if (!std::isfinite(out->position[0]) || !std::isfinite(out->position[1]) ||
                    !std::isfinite(out->position[2]) || !std::isfinite(out->uv[0]) || !std::isfinite(out->uv[1])) {
                    throw std::runtime_error("Non-finite Alembic position or texture coordinate");
                }
                out->extraUV = 0;
                out->info = 0xff000000;
            }
        };
#if defined(NANOEM_ENABLE_TBB)
        if (corners.size() >= 65536) {
            tbb::parallel_for(tbb::blocked_range<size_t>(0, corners.size(), 16384),
                [&](const tbb::blocked_range<size_t> &r) { fill(r.begin(), r.end()); });
            return;
        }
#endif
        fill(0, corners.size());
    }
};

struct Archive {
    // Ogawa borrows the stream, so it must outlive all SDK handles.
    std::ifstream stream;
    Abc::IArchive file;
    std::vector<Node> nodes;
    std::vector<Mesh> meshes;
    std::vector<uint32_t> indices;
    std::vector<AlembicCache::Part> parts;
    Range range;
    size_t numPoints = 0, numVertices = 0;

    template <typename Schema>
    void
    addMesh(Schema &schema, const Abc::IN3fGeomParam &normalParam, Abc::IObject &object, size_t node)
    {
        const auto countsProperty = schema.getFaceCountsProperty(), indicesProperty = schema.getFaceIndicesProperty();
        if (!countsProperty.getNumSamples() || !indicesProperty.getNumSamples()) {
            return;
        }
        require(countsProperty.isConstant() && indicesProperty.isConstant(),
            "Alembic mesh changes topology: " + object.getFullName());
        const auto counts = countsProperty.getValue(), points = indicesProperty.getValue();
        if (!counts || !counts->size() || !points || !points->size()) {
            return;
        }
        require(
            points->size() <= kMaxIndices && counts->size() <= kMaxIndices, "Alembic mesh is too large for the GPU");
        Mesh mesh;
        mesh.node = node;
        mesh.firstVertex = numVertices;
        mesh.firstPart = parts.size();
        mesh.positions.init(schema.getPositionsProperty(), range);
        const size_t pointCount = mesh.positions.count;
        require(pointCount <= kMaxVertices, "Alembic point count exceeds the GPU buffer limit");
        auto uvParam = schema.getUVsParam();
        auto normal = normalParam;
        AttributeMap uvMap, normalMap;
        if (uvParam && uvParam.getNumSamples()) {
            mesh.uvs.init(uvParam.getValueProperty(), range);
            uvMap.init(uvParam, mesh.uvs.count, pointCount, counts->size(), points->size());
        }
        if (normal && normal.getNumSamples()) {
            mesh.normals.init(normal.getValueProperty(), range);
            normalMap.init(normal, mesh.normals.count, pointCount, counts->size(), points->size());
        }
        std::vector<std::string> groups;
        schema.getFaceSetNames(groups);
        std::vector<uint32_t> faceGroups;
        if (!groups.empty()) {
            faceGroups.resize(counts->size(), 0);
            for (size_t i = 0; i < groups.size(); ++i) {
                auto set = schema.getFaceSet(groups[i]);
                const auto &faces = set.getSchema();
                require(faces.isConstant(), "Animated Alembic face sets are unsupported");
                const auto ids = faces.getFacesProperty().getValue();
                for (size_t j = 0; ids && j < ids->size(); ++j) {
                    const uint32_t id = (*ids)[j];
                    if (id >= faceGroups.size()) {
                        throw std::runtime_error("Alembic face set index out of bounds");
                    }
                    if (!faceGroups[id]) {
                        faceGroups[id] = uint32_t(i + 1);
                    }
                }
            }
        }
        std::vector<std::vector<uint32_t>> triangles(groups.size() + 1);
        std::unordered_map<Corner, uint32_t, HashCorner> unique;
        const bool perCorner = (uvMap.scope == Abc::kFacevaryingScope && !uvMap.indices) ||
            (normalMap.scope == Abc::kFacevaryingScope && !normalMap.indices);
        mesh.corners.reserve(perCorner ? points->size() : pointCount);
        if (!perCorner) {
            unique.reserve(pointCount);
        }
        size_t offset = 0;
        for (uint32_t face = 0; face < counts->size(); ++face) {
            const size_t n = (*counts)[face];
            if (n > points->size() - offset) {
                throw std::runtime_error("Alembic face count exceeds its index array");
            }
            if (n >= 3) {
                auto &dest = triangles[faceGroups.empty() ? 0 : faceGroups[face]];
                uint32_t first = 0, prev = 0;
                for (size_t j = 0; j < n; ++j) {
                    const uint32_t index = uint32_t(offset + j), point = (*points)[index];
                    if (point >= pointCount) {
                        throw std::runtime_error("Alembic point index out of bounds");
                    }
                    const Corner key = { point, uvMap.resolve(point, face, index),
                        normalMap.resolve(point, face, index) };
                    uint32_t id = uint32_t(mesh.corners.size());
                    if (!perCorner) {
                        id = unique.emplace(key, id).first->second;
                    }
                    if (id == mesh.corners.size()) {
                        if (numVertices + id >= kMaxVertices) {
                            throw std::runtime_error("Alembic mesh exceeds the GPU vertex buffer limit");
                        }
                        mesh.corners.push_back(key);
                    }
                    if (j == 0) {
                        first = id;
                    }
                    else if (j > 1) {
                        dest.push_back(uint32_t(numVertices + first));
                        dest.push_back(uint32_t(numVertices + prev));
                        dest.push_back(uint32_t(numVertices + id));
                    }
                    prev = id;
                }
            }
            offset += n;
        }
        require(offset == points->size(), "Inconsistent Alembic face counts");
        mesh.firstIndex = indices.size();
        for (size_t i = 0; i < triangles.size(); ++i) {
            const auto &src = triangles[i];
            if (!src.empty()) {
                require(indices.size() + src.size() <= kMaxIndices, "Alembic mesh exceeds the GPU index buffer limit");
                const auto &name = i ? groups[i - 1] : object.getName();
                AlembicCache::Part part = { name, object.getFullName(), uint32_t(src.size()), uint32_t(pointCount), {},
                    mesh.uvs.count != 0 };
                // C4D can rename, reorder and split the corners of meshes. Compute
                // order-independent UV statistics from the original first sample.
                if (part.hasUVs) {
                    for (uint32_t id : src) {
                        const auto uv = mesh.uvs.value(mesh.corners[id - numVertices].uv);
                        part.uvMoments[0] += uv.x;
                        part.uvMoments[1] += uv.y;
                        part.uvMoments[2] += double(uv.x) * uv.x;
                        part.uvMoments[3] += double(uv.y) * uv.y;
                    }
                    for (double &value : part.uvMoments) {
                        value /= src.size();
                    }
                }
                parts.push_back(std::move(part));
                indices.insert(indices.end(), src.begin(), src.end());
            }
        }
        if (!mesh.corners.empty()) {
            mesh.numIndices = indices.size() - mesh.firstIndex;
            mesh.numParts = parts.size() - mesh.firstPart;
            numVertices += mesh.corners.size();
            numPoints += pointCount;
            meshes.push_back(std::move(mesh));
        }
    }

    void
    visit(Abc::IObject object, int parent, unsigned depth)
    {
        require(depth < 256, "Alembic object hierarchy is too deep");
        const int id = int(nodes.size());
        const size_t begin = meshes.size();
        Node node;
        node.parent = parent;
        node.visibility = Abc::GetVisibilityProperty(object);
        if (Abc::IXform::matches(object.getHeader())) {
            Abc::IXform xform(object, Abc::kWrapExisting);
            node.transform = xform.getSchema();
        }
        else if (Abc::IPolyMesh::matches(object.getHeader())) {
            Abc::IPolyMesh polygon(object, Abc::kWrapExisting);
            auto &schema = polygon.getSchema();
            addMesh(schema, schema.getNormalsParam(), object, id);
        }
        else if (Abc::ISubD::matches(object.getHeader())) {
            Abc::ISubD subd(object, Abc::kWrapExisting);
            addMesh(subd.getSchema(), Abc::IN3fGeomParam(), object, id);
        }
        nodes.push_back(node);
        for (size_t i = 0, n = object.getNumChildren(); i < n; ++i) {
            visit(object.getChild(i), id, depth + 1);
        }
        // Camera-only branches must not extend the mesh animation range.
        if (begin != meshes.size()) {
            if (node.transform) {
                range.include(node.transform);
            }
            if (node.visibility) {
                range.include(node.visibility);
            }
        }
        else {
            nodes.resize(id);
        }
    }
    float
    initialScale()
    {
        // The first pose may be hidden. Measure its original points in scene
        // space before expanding UV seams or uploading a scaled frame.
        for (Node &node : nodes) {
            node.update(range.first, nodes);
        }
        float height = 0;
        for (const auto &mesh : meshes) {
            const Imath::M44f world(nodes[mesh.node].world);
            const auto *points = mesh.positions.lo->get();
            for (size_t i = 0; i < mesh.positions.count; ++i) {
                V3f position;
                world.multVecMatrix(points[i], position);
                height = std::max(height, std::abs(position.y));
            }
        }
        // Some cloth exporters use millimetres while MMD units are close to 0.1 m.
        return height > 500 && height < 5000 ? 0.01f : 1.0f;
    }
    void
    read(double seconds, const AlembicCache::Settings &settings, AlembicCache::Frame &frame)
    {
        frame.vertices.resize(numVertices);
        frame.visible.resize(parts.size());
        const double time = range.first + seconds;
        for (Node &node : nodes) {
            node.update(time, nodes);
        }
        for (auto &mesh : meshes) {
            mesh.read(time, nodes[mesh.node], indices, frame, settings);
        }
    }
};

} /* namespace anonymous */

struct AlembicCache::State {
    std::unique_ptr<Archive> archive;
    bool hdf5 = false;
    Frame current, pending;
    Settings currentSettings, pendingSettings;
    double currentTime = -1, pendingTime = -1;
    std::string pendingError;
    std::thread worker;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false, busy = false;

    ~State()
    {
        if (worker.joinable()) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                stop = true;
            }
            wake.notify_one();
            worker.join();
        }
        std::lock_guard<std::mutex> lock(g_hdf5Mutex);
        archive.reset();
    }

    void
    decode(double time, const Settings &settings, Frame &frame, std::string &error)
    {
        error.clear();
        try {
            std::unique_lock<std::mutex> lock(g_hdf5Mutex, std::defer_lock);
            if (hdf5) {
                lock.lock();
            }
            archive->read(time, settings, frame);
        } catch (const std::exception &e) {
            error = e.what();
        } catch (...) {
            error = "Cannot decode Alembic sample";
        }
    }

    void
    run()
    {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            wake.wait(lock, [this] { return stop || busy; });
            if (stop) {
                break;
            }
            lock.unlock();
            decode(pendingTime, pendingSettings, pending, pendingError);
            lock.lock();
            busy = false;
            wake.notify_one();
        }
    }

    void
    prefetch(double time, const Settings &settings)
    {
        if (!worker.joinable()) {
            worker = std::thread(&State::run, this);
        }
        pendingTime = time;
        pendingSettings = settings;
        busy = true;
        wake.notify_one();
    }

    const Frame *
    read(double time, double step, const Settings &settings, std::string &error)
    {
        const double duration = archive->range.last - archive->range.first;
        time = std::min(std::max(0.0, time), duration);
        const bool changed = std::abs(currentTime - time) > kTimeEpsilon || !(currentSettings == settings);
        std::unique_lock<std::mutex> lock(mutex);
        if (changed) {
            // There is only one outstanding read. A seek drops the speculative
            // result instead of walking through intermediate frames.
            wake.wait(lock, [this] { return !busy; });
            if (std::abs(pendingTime - time) < kTimeEpsilon && pendingSettings == settings) {
                std::swap(current, pending);
                error = pendingError;
            }
            else {
                decode(time, settings, current, error);
            }
            pendingTime = -1;
            if (!error.empty()) {
                currentTime = -1;
                return nullptr;
            }
            currentTime = time;
            currentSettings = settings;
        }
        if (step > 0 && !busy && pendingTime < 0 && time < duration &&
            current.vertices.size() <= kPrefetchBytes / sizeof(Vertex)) {
            prefetch(std::min(time + step, duration), settings);
        }
        return &current;
    }
};

bool
AlembicCache::Part::matches(const Part &other) const
{
    if (numIndices != other.numIndices || numPoints != other.numPoints || !hasUVs || !other.hasUVs) {
        return false;
    }
    for (size_t i = 0; i < 4; ++i) {
        if (!(std::abs(uvMoments[i] - other.uvMoments[i]) <= 1e-5)) {
            return false;
        }
    }
    return true;
}

bool
AlembicCache::Settings::operator==(const Settings &other) const
{
    return scale == other.scale && flipV == other.flipV && flipZ == other.flipZ && startFrame == other.startFrame &&
        recomputeNormals == other.recomputeNormals && std::equal(translation, translation + 3, other.translation);
}

AlembicCache::AlembicCache() = default;
AlembicCache::~AlembicCache() = default;

bool
AlembicCache::open(const std::string &path, std::string &error)
{
    m_state.reset();
    error.clear();
    try {
        std::unique_ptr<State> state(new State);
        std::lock_guard<std::mutex> lock(g_hdf5Mutex);
        state->archive.reset(new Archive);
        Archive &reader = *state->archive;
#if defined(_WIN32)
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0);
        require(length > 0, "Invalid Alembic file path");
        std::wstring wide(length, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, &wide[0], length);
        reader.stream.open(wide.c_str(), std::ios::binary);
#else
        reader.stream.open(path.c_str(), std::ios::binary);
#endif
        char header[16];
        require(bool(reader.stream.read(header, sizeof(header))), "Cannot read Alembic file: " + path);
        if (std::memcmp(header, "Ogawa", 5) == 0) {
            require(uint8_t(header[5]) == 0xff, "Alembic file has not finished writing");
            reader.stream.seekg(0);
            std::vector<std::istream *> streams { &reader.stream };
            reader.file = Abc::IArchive(Alembic::AbcCoreOgawa::ReadArchive(streams), path);
        }
        else if (std::memcmp(header, "\211HDF\r\n\032\n", 8) == 0) {
            reader.stream.close();
            state->hdf5 = true;
            reader.file = Abc::IArchive(Alembic::AbcCoreHDF5::ReadArchive(false), path, Abc::ErrorHandler::kThrowPolicy,
                Abc::ReadArraySampleCachePtr());
        }
        else {
            throw std::runtime_error("Invalid Alembic archive (expected Ogawa or HDF5)");
        }
        reader.visit(reader.file.getTop(), -1, 0);
        require(!reader.meshes.empty(), "Alembic archive contains no polygon meshes");
        if (reader.range.last < reader.range.first) {
            reader.range.first = reader.range.last = 0;
        }
        m_settings = Settings();
        m_settings.scale = reader.initialScale();
        reader.read(0, m_settings, state->current);
        state->currentSettings = m_settings;
        state->currentTime = 0;
        m_state = std::move(state);
        return true;
    } catch (const std::exception &e) {
        error = e.what();
    } catch (...) {
        error = "Cannot read Alembic archive";
    }
    return false;
}

const AlembicCache::Frame *
AlembicCache::read(double seconds, double step, std::string &error)
{
    error.clear();
    if (!m_state || !std::isfinite(seconds) || !std::isfinite(step)) {
        error = "Invalid Alembic sample request";
        return nullptr;
    }
    try {
        return m_state->read(seconds, step, m_settings, error);
    } catch (const std::exception &e) {
        error = e.what();
        return nullptr;
    }
}

double
AlembicCache::duration() const
{
    return m_state->archive->range.last - m_state->archive->range.first;
}

double
AlembicCache::firstSampleTime() const
{
    return m_state->archive->range.first;
}

size_t
AlembicCache::numPoints() const
{
    return m_state->archive->numPoints;
}

size_t
AlembicCache::numVertices() const
{
    return m_state->archive->numVertices;
}

bool
AlembicCache::isHDF5() const
{
    return m_state->hdf5;
}

const std::vector<uint32_t> &
AlembicCache::indices() const
{
    return m_state->archive->indices;
}

const std::vector<AlembicCache::Part> &
AlembicCache::parts() const
{
    return m_state->archive->parts;
}

AlembicCache::Settings &
AlembicCache::settings()
{
    return m_settings;
}

const AlembicCache::Settings &
AlembicCache::settings() const
{
    return m_settings;
}

} /* namespace model */
} /* namespace nanoem */
#endif /* NANOEM_ENABLE_ALEMBIC */
