#pragma once

// OVERLAY-INVARIANTS.md: standalone viewer geometry, published as one immutable scene.
#include "ArchViz/OverlayScene.hpp"
#include "Edit/EditTerrainBake.hpp"
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

namespace tapioca::vilnius {
namespace viz = geomsrv::archviz;
inline constexpr double kDefaultTerrainSmoothing = 6.0; // metres
inline constexpr double kMaxTerrainSmoothing = 24.0;
struct MorphContours {
    std::vector<uint32_t> sizes, indices;
};
struct TerrainGrid {
    std::vector<double> points;
    uint32_t columns = 0, rows = 0;
};
struct Terrain {
    std::shared_ptr<const TerrainGrid> grid;
    viz::overlaylayers::Layer layer;
    geomsrv::edit::BakePayload mesh;
    std::string sourceKey, summary;
};
struct Preview {
    viz::overlayscene::Scene scene;
    viz::overlaylayers::Layer layer;
    std::vector<std::string> meshKeys, ringKeys;
    std::vector<std::string> targetLayers; // writable project layers, application layer first
    std::vector<bool> bakeMesh;
    std::vector<MorphContours> bakeContours; // one entry per mesh, empty uses triangles
    std::shared_ptr<const Terrain> terrain;
    std::string contextSummary;
    int ticket = 0;
};
struct Request {
    bool bake = false;
    int mask = 1, ticket = 0;
    double heightOffset = 0;
    bool parcels = true;
    std::string layer;
    std::array<double, 4> bounds { -250, -250, 250, 250 }; // min XY, max XY in model metres
    bool topography = false, replan = false;
    double contourInterval = 1.0, contourTolerance = 0.15;
    double terrainSmoothing = kDefaultTerrainSmoothing;
};
inline std::atomic<std::shared_ptr<const Preview>> preview;
inline std::mutex mutex;
inline std::optional<Request> request;
inline int ticket = 0;
inline std::string status;
inline std::string selectedLayer;
inline std::shared_ptr<const Terrain> pendingTerrain;
inline int pendingTerrainTicket = 0;
inline double floorZ = 0.0;
inline unsigned projectGeneration = 0;
inline void Reset ()
{
    std::lock_guard lock (mutex);
    ++ticket;
    request.reset ();
    preview.store (nullptr);
    status.clear ();
    selectedLayer.clear ();
    pendingTerrain.reset ();
    pendingTerrainTicket = 0;
    floorZ = 0.0;
    ++projectGeneration;
}
} // namespace tapioca::vilnius

namespace geomsrv {
// Main-thread consumer for the render-thread HUD's queued request.
void FollowVilniusContextRequest ();
} // namespace geomsrv
