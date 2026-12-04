#pragma once

#include "SunStudy/SunStudyPlantingClimate.hpp"
#include <filesystem>

namespace geomsrv::archviz {
void WriteWeatherCsv (const evp::sunstudy::PlantingClimate& run, const std::filesystem::path& path);
} // namespace geomsrv::archviz
