#pragma once

#include "SunStudy/SunStudyRustClimate.hpp"
#include <map>

namespace evp::sunstudy {

struct ClimateRunResult;

struct ElementClimate {
    rust::Monthly energyKwh {}, luxHours {}, comfortableHours {}, comfortValidHours {}, comfortClampedHours {};
};

// Planting groups index meshes, not necessarily distinct elements. Merge by
// GUID and keep each quantity's own valid area and weather coverage.
std::map<std::string, ElementClimate> ClimateByElement (const ClimateRunResult& result,
                                                        const std::vector<double>& areas,
                                                        const std::vector<uint32_t>& groups,
                                                        const std::vector<std::string>& guids);
} // namespace evp::sunstudy
