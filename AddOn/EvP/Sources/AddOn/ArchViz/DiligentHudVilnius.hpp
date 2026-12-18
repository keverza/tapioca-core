#pragma once

#include <cstdint>

namespace geomsrv::archviz {
struct HudState;
struct InputSnapshot;

namespace viewerhud {
void DrawVilniusSection ();
void BeginVilniusRegionFrame ();
void DrawVilniusRegion (const float viewProj[16], uint32_t width, uint32_t height);
bool ServiceVilniusRegion (HudState& state, const InputSnapshot& input, const float viewProj[16], uint32_t width,
                           uint32_t height, const float origin[3], const float direction[3]);
} // namespace viewerhud
} // namespace geomsrv::archviz
