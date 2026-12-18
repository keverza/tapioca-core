// OVERLAY-INVARIANTS.md: prepare viewer-owned geometry on the host side; no injected camera.
#include "NativeCommands/VilniusContextCommands.hpp"
#include "ArchViz/VilniusContext.hpp"
#include "NativeCommands/CommandUtils.hpp"
#include "NativeCommands/OverlayLayerReading.hpp"
#include "NativeCommands/VilniusContextBake.hpp"
#include "NativeCommands/VilniusTerrainCommands.hpp"
#include "Python/CommandControlDispatch.hpp"
#include "Python/RunCancel.hpp"
#include <algorithm>

namespace geomsrv {
namespace {
namespace city = tapioca::vilnius;
bool ReadMorphContours (const GS::ObjectState& item, const archviz::overlaylayers::Mesh& mesh,
                        city::MorphContours& contours)
{
    GS::Array<GS::Int32> sizes, indices;
    if (!item.Get ("sizes", sizes) || !item.Get ("indices", indices) || indices.GetSize () > mesh.indices.size ())
        return false;
    size_t offset = 0;
    for (const auto size : sizes) {
        if (size < 3 || size > 128 || size_t (size) > indices.GetSize () - offset)
            return false;
        contours.sizes.push_back (size);
        offset += size;
    }
    if (offset != indices.GetSize ())
        return false;
    for (const auto index : indices) {
        if (index < 0 || size_t (index) >= mesh.points.size () / 3)
            return false;
        contours.indices.push_back (index);
    }
    return true;
}

std::vector<std::string> BakeLayers ()
{
    GS::Array<API_Attribute> attributes;
    if (ACAPI_Attribute_GetAttributesByType (API_LayerID, attributes) != NoError)
        return {};
    std::vector<std::string> layers;
    std::string application;
    for (const auto& attribute : attributes) {
        if ((attribute.header.flags & (APILay_Hidden | APILay_Locked)) != 0)
            continue;
        const GS::UniString name (attribute.header.name);
        if (name.IsEmpty ())
            continue;
        const std::string label = name.ToCStr (0, MaxUSize, CC_UTF8).Get ();
        if (attribute.header.index == APIApplicationLayerAttributeIndex)
            application = label;
        else
            layers.push_back (label);
    }
    std::sort (layers.begin (), layers.end ());
    if (!application.empty ())
        layers.insert (layers.begin (), application);
    return layers;
}

class Site : public MainThreadCommand {
    NativeCommandResult ExecuteNative (const GS::ObjectState&, GS::ProcessControl&) const override
    {
        API_GeoLocation geo {};
        API_Tranmat matrix {};
        if (ACAPI_GeoLocation_GetGeoLocation (&geo) != NoError ||
            ACAPI_SurveyPoint_GetSurveyPointTransformation (&matrix) != NoError)
            return NativeCommandResult::Failure ("Cannot read project location and survey transformation.");
        short floor = 0;
        double offset = 0;
        GS::UniString error;
        if (!ResolveStory (0, true, 0, floor, offset, error))
            return NativeCommandResult::Failure (error);
        GS::Array<double> transform;
        for (auto v : matrix.tmx)
            transform.Push (v);
        GS::ObjectState result;
        result.Add ("survey", transform);
        result.Add ("crs", geo.geoReferenceData.name);
        result.Add ("lon", geo.placeInfo.longitude);
        result.Add ("lat", geo.placeInfo.latitude);
        result.Add ("north", geo.placeInfo.north);
        result.Add ("altitude", geo.placeInfo.altitude);
        result.Add ("floorZ", -offset);
        {
            std::lock_guard lock (city::mutex);
            city::floorZ = -offset;
        }
        return result;
    }
};

class Publish : public MainThreadCommand {
    NativeCommandResult ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const override
    {
        auto value = std::make_shared<city::Preview> ();
        params.Get ("ticket", value->ticket);
        {
            std::lock_guard lock (city::mutex);
            if (value->ticket != city::ticket)
                return NativeCommandResult::Failure ("The project or requested import changed.");
            if (value->ticket == city::pendingTerrainTicket)
                value->terrain = city::pendingTerrain;
        }
        std::string error;
        if (!overlayreading::ReadLayer (params, value->layer, error))
            return NativeCommandResult::Failure (GS::UniString (error.c_str (), CC_UTF8));
        GS::Array<GS::UniString> meshes, rings;
        GS::Array<GS::Int32> eligible;
        GS::Array<GS::ObjectState> bakeFaces;
        params.Get ("meshKeys", meshes);
        params.Get ("ringKeys", rings);
        params.Get ("eligible", eligible);
        if (meshes.GetSize () != value->layer.meshes.size () || rings.GetSize () != value->layer.polylines.size () ||
            eligible.GetSize () != meshes.GetSize ())
            return NativeCommandResult::Failure ("Incomplete source identities.");
        const bool hasBakeFaces = params.Contains ("bakeFaces");
        if (hasBakeFaces && (!params.Get ("bakeFaces", bakeFaces) || bakeFaces.GetSize () != meshes.GetSize ()))
            return NativeCommandResult::Failure ("Bake contours must correspond to the preview meshes.");
        auto allMeshes = std::move (value->layer.meshes);
        auto allLines = std::move (value->layer.polylines);
        for (UIndex i = 0; i < meshes.GetSize (); ++i) {
            const auto& mesh = allMeshes[i];
            if (mesh.indices.empty () || mesh.indices.size () % 3 != 0 || mesh.points.size () % 3 != 0 ||
                std::any_of (mesh.indices.begin (), mesh.indices.end (),
                             [&mesh] (auto index) { return index >= mesh.points.size () / 3; }))
                return NativeCommandResult::Failure ("Invalid triangle mesh for Vilnius context.");
            city::MorphContours contours;
            if (hasBakeFaces && !ReadMorphContours (bakeFaces[i], mesh, contours))
                return NativeCommandResult::Failure ("Invalid bake contours for Vilnius context.");
            std::string key = meshes[i].ToCStr (0, MaxUSize, CC_UTF8).Get ();
            if (!VilniusElementExists (key)) {
                value->meshKeys.push_back (std::move (key));
                value->bakeMesh.push_back (eligible[i] == 1);
                value->bakeContours.push_back (std::move (contours));
                value->layer.meshes.push_back (std::move (allMeshes[i]));
            }
        }
        for (UIndex i = 0; i < rings.GetSize (); ++i) {
            std::string key = rings[i].ToCStr (0, MaxUSize, CC_UTF8).Get ();
            if (!VilniusElementExists (key)) {
                value->ringKeys.push_back (std::move (key));
                value->layer.polylines.push_back (std::move (allLines[i]));
            }
        }
        const bool terrainPlaced = value->terrain && VilniusElementExists (value->terrain->sourceKey);
        if (terrainPlaced)
            value->terrain.reset ();
        if (!PrepareVilniusScene (*value))
            return NativeCommandResult::Failure (
                "Preview exceeds the renderer budget. Reduce the rectangle or layers.");
        value->targetLayers = BakeLayers ();
        std::lock_guard lock (city::mutex);
        if (value->ticket != city::ticket)
            return NativeCommandResult::Failure ("Import superseded.");
        city::pendingTerrain.reset ();
        city::pendingTerrainTicket = 0;
        const auto& layers = value->targetLayers;
        if (std::find (layers.begin (), layers.end (), city::selectedLayer) == layers.end ())
            city::selectedLayer = layers.empty () ? "" : layers.front ();
        value->contextSummary = overlayreading::StringOf (params, "summary");
        const auto alreadyPlaced =
            meshes.GetSize () + rings.GetSize () - value->meshKeys.size () - value->ringKeys.size () + terrainPlaced;
        if (alreadyPlaced)
            value->contextSummary += " Already placed in Archicad: " + std::to_string (alreadyPlaced) + ".";
        city::status = value->contextSummary;
        if (value->terrain)
            city::status += value->terrain->summary;
        city::preview.store (value);
        return GS::ObjectState {};
    }
};

class Report : public MainThreadCommand {
    NativeCommandResult ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const override
    {
        int id = 0;
        params.Get ("ticket", id);
        std::lock_guard lock (city::mutex);
        if (id == city::ticket)
            city::status = overlayreading::StringOf (params, "message");
        return GS::ObjectState {};
    }
};

constexpr const char empty[] = R"json({"type":"object","properties":{},"additionalProperties":false})json";
const NativeCommandRegistration
    commands
        [] = { { "GetVilniusProjectSite", &MakeRegisteredNativeCommand<Site>, false, empty,
                 R"json({"type":"object","properties":{"survey":{"type":"array","items":{"type":"number"},"minItems":12,"maxItems":12},"crs":{"type":"string"},"lon":{"type":"number"},"lat":{"type":"number"},"north":{"type":"number"},"altitude":{"type":"number"},"floorZ":{"type":"number"}},"additionalProperties":false,"required":["survey","crs","lon","lat","north","altitude","floorZ"]})json" },
               { "PublishVilniusContext", &MakeRegisteredNativeCommand<Publish>, false,
                 R"json({"type":"object","properties":{"ticket":{"type":"integer","minimum":1},"layer":{"type":"string","enum":["Vilnius context"]},"solid":{"type":"boolean"},"meshes":{"type":"array","maxItems":4000,"items":{"type":"object","properties":{"points":{"type":"array","items":{"type":"number"}},"indices":{"type":"array","items":{"type":"integer","minimum":0}},"color":{"$ref":"#Color"},"style":{"type":"object","properties":{"shading":{"type":"string","enum":["lit"]}},"required":["shading"],"additionalProperties":false}},"required":["points","indices","color","style"],"additionalProperties":false}},"polylines":{"type":"array","maxItems":10000,"items":{"type":"object","properties":{"points":{"type":"array","items":{"type":"number"}},"closed":{"type":"boolean"},"color":{"$ref":"#Color"},"occlusion":{"type":"string","enum":["hide"]}},"required":["points","closed","color","occlusion"],"additionalProperties":false}},"meshKeys":{"type":"array","items":{"type":"string"}},"ringKeys":{"type":"array","items":{"type":"string"}},"eligible":{"type":"array","items":{"type":"integer","minimum":0,"maximum":1}},"bakeFaces":{"type":"array","maxItems":4000,"items":{"type":"object","properties":{"sizes":{"type":"array","items":{"type":"integer","minimum":3,"maximum":128}},"indices":{"type":"array","items":{"type":"integer","minimum":0}}},"required":["sizes","indices"],"additionalProperties":false}},"summary":{"type":"string"}},"additionalProperties":false,"required":["ticket","layer","solid","meshes","polylines","meshKeys","ringKeys","eligible","summary"]})json",
                 empty },
               { "ReportVilniusContext", &MakeRegisteredNativeCommand<Report>, false,
                 R"json({"type":"object","properties":{"ticket":{"type":"integer"},"message":{"type":"string"}},"additionalProperties":false,"required":["ticket","message"]})json",
                 empty },
               { "BakeVilniusContext", &MakeRegisteredNativeCommand<VilniusContextBake>,
                 false, R"json({"type":"object","properties":{"ticket":{"type":"integer","minimum":1},"layer":{"type":"string","minLength":1}},"required":["ticket","layer"],"additionalProperties":false})json", R"json({"type":"object","properties":{"created":{"type":"integer","minimum":0},"triangleFallbacks":{"type":"integer","minimum":0}},"required":["created"],"additionalProperties":false})json" } };
} // namespace

NativeCommandRegistrations GetVilniusContextCommandRegistrations ()
{
    return MakeRegistrationView (commands);
}

void FollowVilniusContextRequest ()
{
    std::optional<city::Request> item;
    {
        std::lock_guard lock (city::mutex);
        // A slider release can replace an unstarted update. Keep the latest
        // request queued until the existing palette worker has fully exited.
        if (city::request && city::request->replan && evp::RunCancel::Get ().IsRunning ())
            return;
        item = std::exchange (city::request, std::nullopt);
    }
    if (!item)
        return;
    GS::ObjectState args, params, data, error;
    args.Add ("ticket", item->ticket);
    args.Add ("mask", item->mask);
    args.Add ("parcels", item->parcels);
    args.Add ("height_offset", item->heightOffset);
    args.Add ("bake", item->bake);
    args.Add ("min_x", item->bounds[0]);
    args.Add ("min_y", item->bounds[1]);
    args.Add ("max_x", item->bounds[2]);
    args.Add ("max_y", item->bounds[3]);
    args.Add ("topography", item->topography);
    args.Add ("replan", item->replan);
    args.Add ("contour_interval", item->contourInterval);
    args.Add ("contour_tolerance", item->contourTolerance);
    args.Add ("terrain_smoothing", item->terrainSmoothing);
    args.Add ("layer", GS::UniString (item->layer.c_str (), CC_UTF8));
    params.Add ("folder", GS::UniString ("VilniusContext"));
    params.Add ("params", args);
    bool ok = false;
    evp::DispatchCommandControlVerb ("EvP", "RunCommand", "Vilnius context", params, data, error, ok);
    if (!ok) {
        std::lock_guard lock (city::mutex);
        if (item->ticket == city::ticket)
            city::status = overlayreading::StringOf (error, "message");
    }
}
} // namespace geomsrv
