#include "NativeCommands/VilniusContextBake.hpp"
#include "ArchViz/VilniusContext.hpp"
#include "NativeCommands/CommandUtils.hpp"
#include "NativeCommands/DraftingDatabaseTarget.hpp"
#include "Preview/PublicationAdmission.hpp"
#include <algorithm>
#include <map>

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
GSErrCode Morph (const archviz::overlaylayers::Mesh& mesh, API_AttributeIndex layer, API_Guid& guid)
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
    std::vector<UInt32> vertices (mesh.points.size () / 3);
    for (size_t i = 0; i < vertices.size () && err == NoError; ++i) {
        API_Coord3D point { mesh.points[3 * i], mesh.points[3 * i + 1], mesh.points[3 * i + 2] };
        err = ACAPI_Body_AddVertex (body, point, vertices[i]);
    }
    std::map<std::pair<uint32_t, uint32_t>, Int32> edges;
    for (size_t i = 0; i < mesh.indices.size () && err == NoError; i += 3) {
        GS::Array<Int32> face;
        for (size_t j = 0; j < 3 && err == NoError; ++j) {
            const auto a = mesh.indices[i + j], b = mesh.indices[i + (j + 1) % 3];
            const auto [it, fresh] = edges.try_emplace (std::minmax (a, b), 0);
            if (fresh)
                err = ACAPI_Body_AddEdge (body, vertices[it->first.first], vertices[it->first.second], it->second);
            face.Push (a < b ? it->second : -it->second);
        }
        UInt32 polygon = 0;
        API_OverriddenAttribute surface {};
        if (err == NoError)
            err = ACAPI_Body_AddPolygon (body, face, 0, surface, polygon);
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
    const auto preview = city::preview.load ();
    if (!preview || preview->ticket != id)
        return NativeCommandResult::Failure ("Preview changed; review the new geometry before baking.");
    GS::ObjectState target;
    target.Add ("floorPlan", true);
    AnchoredWorksheetDatabase database;
    GS::UniString databaseId, error;
    API_Elem_Head head {};
    if (!database.Activate (target, databaseId, error) || !ResolveLayerParam (params, head, error))
        return NativeCommandResult::Failure (error);
    std::map<std::string, API_Guid> created;
    for (size_t i = 0; i < preview->meshKeys.size (); ++i) {
        const auto& key = preview->meshKeys[i];
        if (preview->bakeMesh[i] && !VilniusElementExists (key)) {
            const auto err = Morph (preview->layer.meshes[i], head.layer, created[key]);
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
    city::preview.store (nullptr);
    GS::ObjectState result;
    result.Add ("created", GS::Int32 (created.size ()));
    return result;
}
} // namespace geomsrv
