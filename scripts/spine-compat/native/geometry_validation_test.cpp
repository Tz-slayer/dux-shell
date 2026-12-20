#include "geometry_validation.h"
#include <functional>
#include <iostream>
#include <limits>

static void rejects(const std::function<void()> &action) {
    try { action(); } catch (const std::runtime_error &) { return; }
    throw std::runtime_error("invalid geometry was accepted");
}
int main() {
    try {
        float points[] = {0, 0, 1, 0, 0, 1};
        float uv[] = {0, 0, 1, 0, 0, 1};
        uint16_t indices[] = {0, 1, 2};
        validateGeometry(points, uv, 3, indices, 3);
        points[0] = std::numeric_limits<float>::quiet_NaN();
        rejects([&] { validateGeometry(points, uv, 3, indices, 3); });
        points[0] = 0;
        uv[1] = std::numeric_limits<float>::infinity();
        rejects([&] { validateGeometry(points, uv, 3, indices, 3); });
        uv[1] = 0;
        indices[2] = 3;
        rejects([&] { validateGeometry(points, uv, 3, indices, 3); });
        indices[2] = 2;
        rejects([&] { validateGeometry(points, uv, 3, indices, 2); });
        rejects([&] { validateGeometry(nullptr, uv, 3, indices, 3); });
        rejects([&] { validateGeometry(points, uv, -1, indices, 3); });
        validateGeometry(nullptr, nullptr, 0, nullptr, 0);
        std::cout << "geometry validation passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
