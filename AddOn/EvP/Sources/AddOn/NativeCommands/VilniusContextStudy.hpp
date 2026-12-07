#pragma once

#include "ArchViz/VilniusContext.hpp"
#include "SunStudy/SunStudyOccluders.hpp"

namespace tapioca::vilnius {
// The receiver snapshot and its atlas indices stay exactly those of Archicad.
// Only the context partition passed to the existing CPU/GPU traversal is extended.
inline std::shared_ptr<const evp::sunstudy::SunStudyOccluders>
WithCityCasters (std::shared_ptr<const evp::sunstudy::SunStudyOccluders> parts,
                 const std::shared_ptr<const Preview>& city, uint64_t snapshotId,
                 const std::function<bool ()>& cancelled)
{
    if (!parts || !city || city->layer.meshes.empty ())
        return parts;
    auto combined = std::make_shared<geomsrv::Snapshot> ();
    combined->id = snapshotId;
    if (parts->contextSnapshot)
        combined->meshes = parts->contextSnapshot->meshes;
    for (size_t i = 0; i < city->layer.meshes.size (); ++i) {
        if (cancelled ())
            return nullptr;
        const auto& object = city->layer.meshes[i];
        auto& mesh = combined->meshes.emplace_back ();
        mesh.guid = "vilnius:" + city->meshKeys[i];
        mesh.vertices = object.points;
        mesh.triangles = object.indices;
        for (size_t v = 0; v < mesh.vertices.size (); v += 3)
            mesh.bounds.Expand (mesh.vertices[v], mesh.vertices[v + 1], mesh.vertices[v + 2]);
    }
    auto result = std::make_shared<evp::sunstudy::SunStudyOccluders> (*parts);
    result->contextSnapshot = combined;
    result->context = std::make_shared<const geomsrv::QueryEngine> (combined);
    result->contextReused = false;
    return result;
}
} // namespace tapioca::vilnius
