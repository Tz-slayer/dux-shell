#pragma once
#include <cmath>
#include <cstdint>
#include <stdexcept>

inline void validateGeometry(const float *positions, const float *uvs, int vertices,
                             const uint16_t *indices, int count) {
    if (vertices < 0 || count < 0 || count % 3 != 0)
        throw std::runtime_error("invalid vertex or triangle count");
    if ((vertices && (!positions || !uvs)) || (count && !indices))
        throw std::runtime_error("missing geometry buffer");
    for (int i = 0; i < vertices * 2; ++i) {
        if (!std::isfinite(positions[i]))
            throw std::runtime_error("non-finite vertex coordinate");
        if (!std::isfinite(uvs[i]))
            throw std::runtime_error("non-finite UV coordinate");
    }
    for (int i = 0; i < count; ++i) {
        if (indices[i] >= vertices)
            throw std::runtime_error("triangle index exceeds vertex buffer");
    }
}
