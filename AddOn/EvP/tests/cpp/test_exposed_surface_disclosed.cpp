// Exposed surfaces over imperfect geometry (issue #193): a whole-scope takeoff measures past
// it and lists it. The strict calculation next door (test_exposed_surface.cpp) is unchanged.
#include "ArchViz/SurfaceTakeoffLayer.hpp"
#include "Geometry/ExposedSurface.hpp"
#include "Geometry/ExteriorSurfaceRegion.hpp"
#include "Geometry/SurfaceTakeoffController.hpp"
#include "MeshFixtures.hpp"
#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <vector>

namespace {
using namespace geomsrv;
namespace ex = geomsrv::exposed;

Mesh Box (const std::string& guid, double x, double y, double z, double sx, double sy, double sz, int32_t material = 10)
{
    Mesh mesh = evptest::MakeBox (guid, x, y, z, sx, sy, sz);
    mesh.triMaterial.assign (12, material);
    mesh.triSourceBody.assign (12, 1);
    for (int32_t i = 1; i <= 6; ++i)
        mesh.triSourcePgon.insert (mesh.triSourcePgon.end (), { i, i });
    return mesh;
}
// One triangle more, on `polygon`.
void Add (Mesh& mesh, std::vector<double> points, int32_t polygon, int32_t material = 10)
{
    const uint32_t base = static_cast<uint32_t> (mesh.VertexCount ());
    mesh.vertices.insert (mesh.vertices.end (), points.begin (), points.end ());
    mesh.triangles.insert (mesh.triangles.end (), { base, base + 1, base + 2 });
    mesh.triSourceBody.push_back (1);
    mesh.triSourcePgon.push_back (polygon);
    mesh.triMaterial.push_back (material);
}
// Takes out both triangles of `polygon`: the box is no longer closed.
void Open (Mesh& mesh, int32_t polygon)
{
    for (size_t i = mesh.TriangleCount (); i-- > 0;)
        if (mesh.triSourcePgon[i] == polygon) {
            mesh.triangles.erase (mesh.triangles.begin () + i * 3, mesh.triangles.begin () + i * 3 + 3);
            mesh.triSourceBody.erase (mesh.triSourceBody.begin () + i);
            mesh.triSourcePgon.erase (mesh.triSourcePgon.begin () + i);
            mesh.triMaterial.erase (mesh.triMaterial.begin () + i);
        }
}
Snapshot Capture (std::vector<Mesh> meshes)
{
    Snapshot snapshot;
    snapshot.id = 19;
    snapshot.captureStamp = 7;
    snapshot.meshes = std::move (meshes);
    return snapshot;
}
ex::Request Front (std::vector<ex::BodyKey> covers = {})
{
    ex::Request request;
    request.snapshotId = 19;
    request.captureStamp = 7;
    request.coverScopeId = "test";
    request.faces = { { { 0, 1 }, 3 } }; // the 5 by 3 m face at y = 0
    request.covers = std::move (covers);
    request.contactToleranceM = .001;
    request.discloseImperfect = true;
    return request;
}
ex::Result Measure (const Snapshot& snapshot, const ex::Request& request)
{
    ex::Result result;
    std::string error;
    EXPECT_TRUE (ex::Calculate (snapshot, request, result, error, ex::WholeModelLimits ())) << error;
    return result;
}
void StrictRefuses (const Snapshot& snapshot, ex::Request request)
{
    request.discloseImperfect = false;
    ex::Result result;
    std::string error;
    EXPECT_FALSE (ex::Calculate (snapshot, request, result, error, ex::WholeModelLimits ()));
    EXPECT_FALSE (error.empty ());
    EXPECT_TRUE (result.fragments.empty ());
}
} // namespace

TEST (ExposedSurfaceDisclosed, SoundInputMeasuresExactlyAsTheStrictCalculationAndListsNothing)
{
    const auto snapshot = Capture (
        { Box ("wall", 0, 0, 0, 5, .2, 3), Box ("cover", 1, -.1, 0, 2, .1, 3), Box ("far", 9, 9, 9, 1, 1, 1) });
    auto request = Front ({ { 1, 1 }, { 2, 1 } });
    const auto disclosed = Measure (snapshot, request);
    request.discloseImperfect = false;
    const auto strict = Measure (snapshot, request);
    EXPECT_TRUE (disclosed.issues.empty ());
    EXPECT_EQ (disclosed.areas.exposedArea, strict.areas.exposedArea);
    EXPECT_NEAR (disclosed.areas.exposedArea, 9, 1e-6);
    EXPECT_EQ (disclosed.fragments.size (), strict.fragments.size ());
}

TEST (ExposedSurfaceDisclosed, ACoverThatIsNotWatertightStillCoversWhereItTouches)
{
    auto cover = Box ("casing", 1, -.1, 0, 2, .1, 3);
    Open (cover, 1); // no bottom; the side against the wall is still there
    const auto snapshot = Capture ({ Box ("wall", 0, 0, 0, 5, .2, 3), cover });
    const auto request = Front ({ { 1, 1 } });
    StrictRefuses (snapshot, request);
    const auto result = Measure (snapshot, request);
    EXPECT_NEAR (result.areas.exposedArea, 9, 1e-6);
    ASSERT_EQ (result.issues.size (), 1u);
    EXPECT_EQ (result.issues[0].kind, ex::IssueKind::OpenCover);
    EXPECT_EQ (result.issues[0].elementGuid, "casing");
    EXPECT_EQ (result.issues[0].sourceBody, 1);
}

TEST (ExposedSurfaceDisclosed, ACoverWithAZeroAreaTriangleStillCutsTheFaceItPassesThrough)
{
    auto cover = Box ("beam", 1, -1, 0, 2, 2, 3); // through the wall, touching it nowhere
    Add (cover, { 1, -1, 0, 2, -1, 0, 3, -1, 0 }, 7);
    const auto snapshot = Capture ({ Box ("wall", 0, 0, 0, 5, .2, 3), cover });
    const auto request = Front ({ { 1, 1 } });
    StrictRefuses (snapshot, request);
    const auto result = Measure (snapshot, request);
    EXPECT_NEAR (result.areas.exposedArea, 9, 1e-6);
    ASSERT_EQ (result.issues.size (), 1u);
    EXPECT_EQ (result.issues[0].kind, ex::IssueKind::OpenCover);
}

TEST (ExposedSurfaceDisclosed, AFaceWithZeroAreaOrOverlappingPiecesIsMeasuredByItsOutline)
{
    auto wall = Box ("wall", 0, 0, 0, 5, .2, 3);
    Add (wall, { 0, 0, 0, 1, 0, 0, 5, 0, 0 }, 3); // no area
    Add (wall, { 0, 0, 0, 1, 0, 0, 1, 0, 1 }, 3); // half a square metre already there
    const auto snapshot = Capture ({ wall });
    StrictRefuses (snapshot, Front ());
    const auto result = Measure (snapshot, Front ());
    EXPECT_NEAR (result.areas.grossGeometricArea, 15, 1e-6);
    EXPECT_NEAR (result.areas.exposedArea, 15, 1e-6);
    EXPECT_TRUE (result.issues.empty ()); // fully measured: nothing to disclose
}

TEST (ExposedSurfaceDisclosed, AFaceThatCannotBeMeasuredIsLeftOutAndListedWithItsArea)
{
    auto wall = Box ("wall", 0, 0, 0, 5, .2, 3);
    Add (wall, { 5, 0, 0, 6, 1, 0, 6, 1, 1 }, 3); // off the face's plane
    const auto snapshot = Capture ({ wall });
    auto request = Front ();
    request.faces.push_back ({ { 0, 1 }, 4 });
    StrictRefuses (snapshot, request);
    const auto result = Measure (snapshot, request);
    ASSERT_EQ (result.issues.size (), 1u);
    EXPECT_EQ (result.issues[0].kind, ex::IssueKind::UnmeasuredFace);
    EXPECT_EQ (result.issues[0].sourcePgon, 3);
    EXPECT_NEAR (result.issues[0].areaM2, 15 + std::sqrt (2.0) / 2, 1e-6);
    ASSERT_EQ (result.faces.size (), 1u); // the other face is there, this one is in no total
    EXPECT_EQ (result.faces[0].source.sourcePgon, 4);
}

TEST (ExposedSurfaceDisclosed, CoincidentFacesOfTwoSurfacesCountTheSharedPartOnceAndSaySo)
{
    const auto snapshot = Capture ({ Box ("a", 0, 0, 0, 5, .2, 3, 10), Box ("b", 4, 0, 0, 5, .2, 3, 20) });
    auto request = Front ();
    request.faces.push_back ({ { 1, 1 }, 3 });
    StrictRefuses (snapshot, request);
    const auto result = Measure (snapshot, request);
    EXPECT_NEAR (result.areas.exposedArea, 27, 1e-6); // 15 + 15 - 3 shared
    ASSERT_EQ (result.issues.size (), 1u);
    EXPECT_EQ (result.issues[0].kind, ex::IssueKind::SharedSurface);
    EXPECT_NEAR (result.issues[0].areaM2, 3, 1e-6);
}

TEST (ExposedSurfaceDisclosed, CancelAndBudgetsStillEndTheWholeRunWithNothingPublished)
{
    auto cover = Box ("casing", 1, -.1, 0, 2, .1, 3);
    Open (cover, 1);
    const auto snapshot = Capture ({ Box ("wall", 0, 0, 0, 5, .2, 3), cover });
    ex::Result result;
    std::string error;
    EXPECT_FALSE (
        ex::Calculate (snapshot, Front ({ { 1, 1 } }), result, error, ex::WholeModelLimits (), [] { return true; }));
    EXPECT_TRUE (result.fragments.empty () && result.issues.empty ());
    auto limits = ex::WholeModelLimits ();
    limits.maxWork = 5;
    EXPECT_FALSE (ex::Calculate (snapshot, Front ({ { 1, 1 } }), result, error, limits));
    EXPECT_TRUE (result.fragments.empty () && result.issues.empty ());
}

TEST (ExposedSurfaceDisclosed, AWholeScopeHoldsMoreElementsThanThePickedFacadeLimit)
{
    std::vector<Mesh> walls;
    for (int i = 0; i < 80; ++i) {
        walls.push_back (Box ("w" + std::to_string (i), i * 10, 0, 0, 5, .2, 3));
        walls.back ().elemType = 1;
    }
    auto snapshot = Capture (walls);
    snapshot.completeModel = true;
    snapshot.surfaceAttributes = { { 100, { "Red", "" } } };
    std::string error;
    const auto whole = surfacetakeoff::PrepareRequest (snapshot, "allWallFaces", "construction", {}, {}, error);
    ASSERT_TRUE (whole) << error;
    EXPECT_EQ (whole->targetGuids.size (), 80u);
    EXPECT_FALSE (surfacetakeoff::PrepareRequest (snapshot, "seededFacade", "construction", {}, {}, error));
    EXPECT_NE (error.find ("80 to measure (64 allowed)"), std::string::npos) << error;

    std::vector<size_t> targets (80);
    for (size_t i = 0; i < targets.size (); ++i)
        targets[i] = i;
    std::vector<ex::FaceKey> faces;
    EXPECT_FALSE (ex::ResolveAllTargetFaces (snapshot, targets, faces, error));
    ASSERT_TRUE (ex::ResolveAllTargetFaces (snapshot, targets, faces, error, ex::WholeModelLimits (), {}, true));
    EXPECT_EQ (faces.size (), 480u);
}

TEST (ExposedSurfaceDisclosed, TheSummarySaysWhatIsNotInTheTotalFirst)
{
    surfacetakeoff::Result result;
    EXPECT_TRUE (surfacetakeoff::IssueSummary (result).empty ());
    result.issues = { { ex::IssueKind::OpenCover, "a", 1, 0, 0, "" },
                      { ex::IssueKind::OpenCover, "b", 1, 0, 0, "" },
                      { ex::IssueKind::UnmeasuredFace, "c", 1, 2, 1.25, "" } };
    const auto lines = surfacetakeoff::IssueSummary (result);
    ASSERT_EQ (lines.size (), 2u);
    EXPECT_EQ (lines[0], "1 face (1.250 m2) could not be measured and is not in the total.");
    EXPECT_EQ (lines[1], "2 covering bodies are not watertight. They still cover where the geometry touches or cuts a "
                         "face.");
}

TEST (ExposedSurfaceDisclosed, AHairlineTriangleDoesNotCostTheOutline)
{
    // Clipping leaves one first in the list; its normal is noise.
    namespace view = geomsrv::archviz::surfacetakeoff;
    view::Presentation presentation;
    geomsrv::archviz::overlaylayers::Mesh mesh;
    mesh.points = { 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0.5, 1e-13, 0 };
    mesh.indices = { 0, 4, 1, 0, 1, 2, 0, 2, 3 };
    presentation.layer.meshes = { mesh };
    presentation.meshSurfaces = { 1 };
    std::vector<geomsrv::archviz::overlaylayers::Polyline> lines;
    std::string error;
    ASSERT_TRUE (view::BoundaryLines (presentation, { 0 }, lines, error)) << error;
    ASSERT_EQ (lines.size (), 1u);
    EXPECT_EQ (lines[0].points.size (), 12u); // the square's four corners
}
