#include "NativeCommands/VilniusContextBake.hpp"
#include "AddOnCommands.hpp"
#include "ArchViz/VilniusContext.hpp"
#include "NativeCommands/CommandUtils.hpp"
#include "NativeCommands/DraftingDatabaseTarget.hpp"
#include "Preview/PublicationAdmission.hpp"
#include <algorithm>
#include <map>
#include <span>

namespace geomsrv {
namespace {
namespace city = tapioca::vilnius;
// Session-owned source associations. Undo/deletion makes the GUID eligible again.
std::map<std::string, API_Guid> s_created;
uint64_t s_epoch = 0;

} // namespace
bool VilniusElementExists (const std::string& key)
{
    const auto epoch = tapioca::preview::PublicationState ().Epoch ();
    if (epoch != s_epoch) {
        s_created.clear ();
        s_epoch = epoch;
    }
    const auto it = s_created.find (key);
    if (it == s_created.end ())
        return false;
    API_Elem_Head head {};
    head.guid = it->second;
    return ACAPI_Element_GetHeader (&head) == NoError;
}

namespace {
NativeCommandResult BakeTerrain (const geomsrv::edit::BakePayload& mesh, const GS::UniString& layer, API_Guid& guid)
{
    const auto copy = [] (const auto& values) {
        GS::Array<typename std::decay_t<decltype (values)>::value_type> array;
        for (auto v : values)
            array.Push (v);
        return array;
    };
    GS::ObjectState params;
    params.Add ("outline", copy (mesh.outline));
    params.Add ("polyZ", copy (mesh.polyZ));
    if (!mesh.ridgeCounts.empty ()) {
        params.Add ("ridgeCounts", copy (mesh.ridgeCounts));
        params.Add ("ridgeCoords", copy (mesh.ridgeCoords));
    }
    params.Add ("baseLevel", mesh.baseLevel);
    params.Add ("absoluteBase", true);
    params.Add ("floorInd", GS::Int32 (0));
    params.Add ("layer", layer);
    params.Add ("skirt", GS::UniString ("SurfaceOnlyWithoutSkirt"));
    params.Add ("skirtLevel", 0.0);
    auto result = ExecuteNativeCommand ("CreateMesh", params); // joined to the current bake undo scope
    if (!result.ok)
        return result;
    GS::ObjectState element;
    GS::UniString text;
    if (!result.data.Get ("elementId", element) || !element.Get ("guid", text))
        return NativeCommandResult::Failure ("Terrain mesh creation returned no element ID.");
    guid = APIGuidFromString (text.ToCStr ());
    return result;
}

GSErrCode Morph (const archviz::overlaylayers::Mesh& mesh, const city::MorphContours& contours,
                 API_AttributeIndex layer, API_Guid& guid)
{
    API_Element element {};
    element.header.type = API_MorphID;
    GSErrCode err = ACAPI_Element_GetDefaults (&element, nullptr);
    if (err != NoError)
        return err;
    element.header.floorInd = 0;
    element.header.layer = layer;
    auto& t = element.morph.tranmat.tmx;
    std::fill_n (t, 12, 0.0);
    t[0] = t[5] = t[10] = 1;
    void* body = nullptr;
    err = ACAPI_Body_Create (nullptr, nullptr, &body);
    if (err != NoError)
        return err;
    std::vector<std::optional<UInt32>> vertices (mesh.points.size () / 3);
    const auto vertex = [&] (uint32_t i) {
        if (!vertices[i]) {
            const API_Coord3D point { mesh.points[3 * i], mesh.points[3 * i + 1], mesh.points[3 * i + 2] };
            const auto code = ACAPI_Body_AddVertex (body, point, vertices[i].emplace ());
            if (code != NoError)
                err = code;
        }
        return *vertices[i];
    };
    // The SDK allows only two opposing uses per edge. A non-manifold source
    // seam may need another edge instead of losing the entire surface.
    std::map<std::pair<uint32_t, uint32_t>, Int32> unmatched;
    const bool triangles = contours.sizes.empty ();
    const std::span<const uint32_t> indices = triangles ? mesh.indices : contours.indices;
    for (size_t offset = 0, i = 0; offset < indices.size () && err == NoError; ++i) {
        const auto size = triangles ? 3 : contours.sizes[i];
        GS::Array<Int32> face;
        for (size_t j = 0; j < size && err == NoError; ++j) {
            const auto a = indices[offset + j], b = indices[offset + (j + 1) % size];
            const auto reverse = unmatched.find ({ b, a });
            if (reverse != unmatched.end ()) {
                face.Push (-reverse->second);
                unmatched.erase (reverse);
            }
            else {
                const auto from = vertex (a), to = vertex (b);
                Int32 edge = 0;
                if (err == NoError)
                    err = ACAPI_Body_AddEdge (body, from, to, edge);
                if (err == NoError) {
                    unmatched.try_emplace ({ a, b }, edge);
                    face.Push (edge);
                }
            }
        }
        UInt32 polygon = 0;
        API_OverriddenAttribute surface {};
        if (err == NoError)
            err = ACAPI_Body_AddPolygon (body, face, 0, surface, polygon);
        offset += size;
    }
    API_ElementMemo memo {};
    if (err == NoError)
        err = ACAPI_Body_Finish (body, &memo.morphBody, &memo.morphMaterialMapTable);
    ACAPI_Body_Dispose (&body);
    if (err == NoError)
        err = ACAPI_Element_Create (&element, &memo);
    ACAPI_DisposeElemMemoHdls (&memo);
    guid = element.header.guid;
    return err;
}

GSErrCode Parcel (const archviz::overlaylayers::Polyline& line, API_AttributeIndex layer, API_Guid& guid)
{
    API_Element element {};
    element.header.type = API_PolyLineID;
    auto err = ACAPI_Element_GetDefaults (&element, nullptr);
    if (err != NoError)
        return err;
    element.header.floorInd = 0;
    element.header.layer = layer;
    auto& poly = element.polyLine.poly;
    const auto n = Int32 (line.points.size () / 3);
    poly.nCoords = n + 1;
    poly.nSubPolys = 1;
    poly.nArcs = 0;
    API_ElementMemo memo {};
    memo.coords = reinterpret_cast<API_Coord**> (BMAllocateHandle ((n + 2) * sizeof (API_Coord), ALLOCATE_CLEAR, 0));
    memo.pends = reinterpret_cast<Int32**> (BMAllocateHandle (2 * sizeof (Int32), ALLOCATE_CLEAR, 0));
    if (memo.coords && memo.pends) {
        (*memo.pends)[1] = n + 1;
        for (int i = 0; i < n; ++i)
            (*memo.coords)[i + 1] = { line.points[3 * i], line.points[3 * i + 1] };
        (*memo.coords)[n + 1] = (*memo.coords)[1];
        err = ACAPI_Element_Create (&element, &memo);
    }
    else
        err = APIERR_MEMFULL;
    ACAPI_DisposeElemMemoHdls (&memo);
    guid = element.header.guid;
    return err;
}
} // namespace

NativeCommandResult VilniusContextBake::ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const
{
    int id = 0;
    params.Get ("ticket", id);
    std::shared_ptr<const city::Preview> preview;
    {
        std::lock_guard lock (city::mutex);
        preview = city::preview.load ();
        if (!preview || preview->ticket != id || city::ticket != id)
            return NativeCommandResult::Failure ("Preview changed; review the new geometry before baking.");
    }
    GS::ObjectState target;
    target.Add ("floorPlan", true);
    AnchoredWorksheetDatabase database;
    GS::UniString databaseId, error;
    API_Elem_Head head {};
    if (!database.Activate (target, databaseId, error) || !ResolveLayerParam (params, head, error))
        return NativeCommandResult::Failure (error);
    std::map<std::string, API_Guid> created;
    if (preview->terrain && !VilniusElementExists (preview->terrain->sourceKey)) {
        GS::UniString layer;
        params.Get ("layer", layer);
        auto result = BakeTerrain (preview->terrain->mesh, layer, created[preview->terrain->sourceKey]);
        if (!result.ok)
            return result;
    }
    GS::Int32 triangleFallbacks = 0;
    for (size_t i = 0; i < preview->meshKeys.size (); ++i) {
        const auto& key = preview->meshKeys[i];
        if (preview->bakeMesh[i] && !VilniusElementExists (key)) {
            const auto& mesh = preview->layer.meshes[i];
            const auto& contours = preview->bakeContours[i];
            auto err = Morph (mesh, contours, head.layer, created[key]);
            if (err != NoError && !contours.sizes.empty ()) {
                err = Morph (mesh, {}, head.layer, created[key]);
                triangleFallbacks += err == NoError;
            }
            if (err != NoError)
                return NativeCommandResult::Failure (EVP_ACAPI_FAIL ("Creating Vilnius Morph", err, key.c_str ()));
        }
    }
    for (size_t i = 0; i < preview->ringKeys.size (); ++i) {
        const auto& key = preview->ringKeys[i];
        if (!VilniusElementExists (key)) {
            const auto err = Parcel (preview->layer.polylines[i], head.layer, created[key]);
            if (err != NoError)
                return NativeCommandResult::Failure (EVP_ACAPI_FAIL ("Creating parcel polyline", err, key.c_str ()));
        }
    }
    for (const auto& [key, guid] : created)
        s_created[key] = guid;
    {
        std::lock_guard lock (city::mutex);
        if (city::preview.load () == preview)
            city::preview.store (nullptr);
    }
    GS::ObjectState result;
    result.Add ("created", GS::Int32 (created.size ()));
    result.Add ("triangleFallbacks", triangleFallbacks);
    return result;
}
} // namespace geomsrv
