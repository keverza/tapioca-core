#pragma once

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace geomsrv::edit {
namespace detail {
inline void SmoothGridAxis (std::span<const double> source, std::span<double> result, int samples, int runs,
                            int sampleStride, int runStride, double sigma)
{
    const int radius = int (std::min (std::ceil (3 * sigma), double (samples - 1)));
    std::vector<double> weights (radius + 1);
    double total = 1.0; // the centre sample
    for (int step = 1; step <= radius; ++step) {
        const double distance = step / sigma;
        weights[step] = std::exp (-0.5 * distance * distance);
        total += 2 * weights[step];
    }
    for (int run = 0; run < runs; ++run) {
        const auto z = [&] (int i) { return source[run * runStride + i * sampleStride + 2]; };
        // Reflect the elevation difference about the boundary sample. Unlike
        // clamping or mirroring heights, this leaves a planar grade unchanged.
        const auto sample = [&] (int i) {
            if (i < 0)
                return 2 * z (0) - z (-i);
            if (i >= samples)
                return 2 * z (samples - 1) - z (2 * (samples - 1) - i);
            return z (i);
        };
        for (int i = 0; i < samples; ++i) {
            double height = z (i);
            for (int step = 1; step <= radius; ++step)
                height += weights[step] * (sample (i - step) + sample (i + step));
            result[run * runStride + i * sampleStride + 2] = height / total;
        }
    }
}
} // namespace detail

// Gaussian smoothing of the elevations on a row-major, axis-aligned survey grid.
// Sigma is in model metres. The original XYZ samples and all XY positions stay intact.
inline std::vector<double> SmoothTerrainGrid (std::span<const double> xyz, int columns, int rows, double metres)
{
    std::vector<double> result (xyz.begin (), xyz.end ());
    if (metres <= 0 || !std::isfinite (metres) || columns < 2 || rows < 2 || xyz.size () != size_t (columns) * rows * 3)
        return result;
    const int rowStride = columns * 3;
    const double dx = (xyz[rowStride - 3] - xyz[0]) / (columns - 1);
    const double dy = (xyz[xyz.size () - 2] - xyz[1]) / (rows - 1);
    if (!(dx > 0) || !(dy > 0))
        return result;
    auto horizontal = result;
    detail::SmoothGridAxis (xyz, horizontal, columns, rows, 3, rowStride, metres / dx);
    detail::SmoothGridAxis (horizontal, result, rows, columns, rowStride, 3, metres / dy);
    return result;
}
} // namespace geomsrv::edit
