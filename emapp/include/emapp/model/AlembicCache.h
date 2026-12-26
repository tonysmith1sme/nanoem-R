/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#pragma once
#ifndef NANOEM_EMAPP_MODEL_ALEMBIC_CACHE_H_
#define NANOEM_EMAPP_MODEL_ALEMBIC_CACHE_H_

#if defined(NANOEM_ENABLE_ALEMBIC)
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nanoem {
namespace model {

// The file stays on disk. Only topology, attribute mappings, adjacent samples and
// the current (optionally also the next) upload buffer are kept in memory.
class AlembicCache final {
public:
    struct Vertex {
        float position[3];
        float normal[3];
        float uv[2];
        uint32_t extraUV;
        uint32_t info;
    };
    struct Part {
        std::string name;
        std::string path;
        uint32_t numIndices;
        uint32_t numPoints;
        double uvMoments[4];
        bool hasUVs;
        bool matches(const Part &other) const;
    };
    struct Settings {
        float scale = 1;
        float translation[3] = {};
        int startFrame = 0;
        bool flipZ = true;
        bool flipV = true;
        bool recomputeNormals = false;
        bool operator==(const Settings &other) const;
    };
    struct Frame {
        std::vector<Vertex> vertices;
        std::vector<uint8_t> visible;
    };
    AlembicCache();
    ~AlembicCache();
    AlembicCache(const AlembicCache &) = delete;
    AlembicCache &operator=(const AlembicCache &) = delete;
    bool open(const std::string &path, std::string &error);
    // Read the requested time exactly. A positive step enables speculative I/O.
    // The returned frame is valid until the next read or destruction.
    const Frame *read(double seconds, double step, std::string &error);
    double duration() const;
    double firstSampleTime() const;
    size_t numPoints() const;
    size_t numVertices() const;
    bool isHDF5() const;
    const std::vector<uint32_t> &indices() const;
    const std::vector<Part> &parts() const;
    Settings &settings();
    const Settings &settings() const;

private:
    struct State;
    std::unique_ptr<State> m_state;
    Settings m_settings;
};

} /* namespace model */
} /* namespace nanoem */
#endif /* NANOEM_ENABLE_ALEMBIC */
#endif /* NANOEM_EMAPP_MODEL_ALEMBIC_CACHE_H_ */
