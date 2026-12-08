#pragma once

// OVERLAY-INVARIANTS.md: standalone viewer geometry, published as one immutable scene.
#include "ArchViz/OverlayScene.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

namespace tapioca::vilnius {
namespace viz = geomsrv::archviz;
struct MorphContours {
    std::vector<uint32_t> sizes, indices;
};
struct Preview {
    viz::overlayscene::Scene scene;
    viz::overlaylayers::Layer layer;
    std::vector<std::string> meshKeys, ringKeys;
    std::vector<std::string> targetLayers; // writable project layers, application layer first
    std::vector<bool> bakeMesh;
    std::vector<MorphContours> bakeContours; // one entry per mesh, empty uses triangles
    int ticket = 0;
};
struct Request {
    bool bake = false;
    int radius = 250, mask = 1, ticket = 0;
    double heightOffset = 0;
    bool parcels = true;
    std::string layer;
};
inline std::atomic<std::shared_ptr<const Preview>> preview;
inline std::mutex mutex;
inline std::optional<Request> request;
inline int ticket = 0;
inline std::string status;
inline std::string selectedLayer;
inline void Reset ()
{
    std::lock_guard lock (mutex);
    ++ticket;
    request.reset ();
    preview.store (nullptr);
    status.clear ();
    selectedLayer.clear ();
}
} // namespace tapioca::vilnius

namespace geomsrv {
// Main-thread consumer for the render-thread HUD's queued request.
void FollowVilniusContextRequest ();
} // namespace geomsrv
