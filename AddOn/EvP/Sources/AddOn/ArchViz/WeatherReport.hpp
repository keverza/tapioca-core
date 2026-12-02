#pragma once

#include "SunStudy/SunStudyPlantingClimate.hpp"
#include <filesystem>

namespace geomsrv::archviz {
// Publish both files together in a fresh directory. An export failure does not invalidate the analysis.
std::filesystem::path WriteWeatherReport (const evp::sunstudy::PlantingClimate& run, const std::filesystem::path& root);
} // namespace geomsrv::archviz
