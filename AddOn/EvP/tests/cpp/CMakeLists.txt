cmake_minimum_required (VERSION 3.16)

# ============================================================================
# EvPGeomTests â€” L2 offline unit tests for Sources/AddOn/Geometry/
# (see docs/guides/testing.md Â§2)
#
# STANDALONE ON PURPOSE. This is its own CMake project, NOT a target inside the
# add-on's CMakeLists, because:
#   * the add-on's CMakeLists hard-fails without the Archicad DevKit, and the
#     whole point of L2 is that it needs no DevKit or Archicad. The default Rust
#     bridge requires Python and the pinned Rust toolchain (OFF is explicit);
#   * that makes this buildable on Linux/WSL and in hosted CI, where the .apx
#     cannot be built at all (docs/guides/testing.md Â§8.7).
#
# It compiles the REAL engine sources â€” never a copy â€” so a test can only pass
# against the code that ships.
#
#   cmake -S . -B build && cmake --build build && ctest --test-dir build
#
# Sanitizers (docs/guides/testing.md Â§5): -DEVP_SANITIZE=ON.
# ============================================================================

# C as well as CXX: quickjs-ng is a C library. That was previously enabled as a
# SIDE EFFECT of the vendored font libraries adding their own C subdirectories,
# so making the text stack optional turned it off and quickjs lost its linker
# language. The suite states its own languages instead of inheriting them from
# a third-party subdirectory it may or may not include.
# Match the aggregate release Rust archive in all configurations, including
# every vendored C/C++ test library. Debug keeps its compiler debug/stack-check
# flags, but uses the same release CRT/STL ABI as the add-on.
set (CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
project (EvPGeomTests C CXX)

option (TAPIOCA_LINK_RUST_GEOMETRY "Link/test the Rust geometry validation bridge (OFF needs no Cargo)" ON)

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

set (EVP_ROOT   "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set (GEOM_DIR   "${EVP_ROOT}/Sources/AddOn/Geometry")
set (REF_DIR    "${EVP_ROOT}/../reference")
set (GTEST_DIR  "${REF_DIR}/googletest")
set (NANORT_INC "${REF_DIR}/nanort-release")
set (GLM_INC "${REF_DIR}/glm-master")
set (CLIPPER2_DIR "${REF_DIR}/Clipper2-main/CPP")
set (EARSTRIP_INC "${REF_DIR}/earstrip-main")
set (QUICKJS_DIR "${REF_DIR}/quickjs-ng")
# Scene text is shipped production code, so its pinned dependencies and tests
# belong to the default offline gate rather than an optional coverage tier.
set (TAPIOCA_TEXT_FORCE_HOST_RUNTIME ON)
include ("${EVP_ROOT}/cmake/TextRendering.cmake")
# No msgpack include on purpose: the serializer hand-rolls its writer, and
# test_serializer.cpp hand-rolls an INDEPENDENT reader from the msgpack spec.
# Round-tripping through the same library the writer used would prove less.

option (EVP_SANITIZE "Build the tests with ASan/UBSan" OFF)

# ---- the engines under test ------------------------------------------------
# GeometryExtractor.cpp is deliberately ABSENT: it is the only file in Geometry/
# that pulls the DevKit (Model.hpp, ACAPinc.h). It stays thin glue and is covered
# at L5, not here. Adding it would break the no-DevKit promise above.
set (EVP_GEOM_SOURCES
    "${GEOM_DIR}/SliceEngine.cpp"
    "${GEOM_DIR}/ClashEngine.cpp"
    "${GEOM_DIR}/QueryEngine.cpp"
    "${GEOM_DIR}/BvhBuild.cpp"
    "${GEOM_DIR}/MeshSerializer.cpp"
    "${GEOM_DIR}/RenderEngine.cpp"
    "${GEOM_DIR}/SpatialQueries.cpp"
    "${GEOM_DIR}/VertexWeld.cpp"
    "${GEOM_DIR}/MeshExtraction.cpp"
    "${GEOM_DIR}/ExtractionCapture.cpp"
    "${GEOM_DIR}/SnapshotAssembly.cpp"
    "${GEOM_DIR}/GeometryEngine.cpp"
    # Primitives.cpp builds the solids the node catalog offers. Pure maths with
    # no ACAPI, and every way of getting it wrong is a PICTURE - a rounded box, a
    # black pole, a solid half-missing under back-face culling - so it belongs
    # under an offline gate rather than in front of someone in Archicad.
    "${GEOM_DIR}/Primitives.cpp"
    "${GEOM_DIR}/PlanarTriangulation.cpp"
    # Curves.cpp and Transforms.cpp are the other two halves of the modelling
    # catalog, and both fail as PICTURES rather than as errors - an arc that
    # collapses because its plane normal was crossed with a parallel axis, a
    # mirrored mesh that is inside-out, a normal transformed as a direction under
    # a non-uniform scale. None of those logs anything.
    "${GEOM_DIR}/Curves.cpp"
    "${GEOM_DIR}/Fillet2D.cpp"
    "${GEOM_DIR}/Transforms.cpp"
    # SurfaceSourceMap is the one place a face pick is correlated with extracted
    # provenance (Mesh::triSourceBody / triSourcePgon) by geometry. Pure by
    # construction -- no ACAPI, no ModelerAPI -- so the failure that matters, a
    # confident wrong face, is asserted offline rather than seen on screen.
    "${GEOM_DIR}/SurfaceSourceMap.cpp"
    "${GEOM_DIR}/SurfaceSourceBoundary.cpp"
    "${GEOM_DIR}/SurfaceCoverage.cpp"
    "${GEOM_DIR}/ExposedSurfaceInputs.cpp"
    "${GEOM_DIR}/ExposedSurfaceContact.cpp"
    "${GEOM_DIR}/ExposedSurface.cpp"
    "${GEOM_DIR}/SurfaceTakeoffController.cpp"
    "${GEOM_DIR}/SurfaceAttributeMap.cpp"
    "${GEOM_DIR}/ExteriorSurfaceRegion.cpp"
    "${GEOM_DIR}/SurfaceCriteria.cpp"
    "${EVP_ROOT}/Sources/AddOn/NativeCommands/PolygonPickState.cpp"
    "${EVP_ROOT}/Sources/AddOn/NativeCommands/SurfaceTakeoffSeedInput.cpp"
    "${EVP_ROOT}/Sources/AddOn/NativeCommands/VirtualEditorProjection.cpp")
list (APPEND EVP_GEOM_SOURCES "${GEOM_DIR}/WireframeEdges.cpp")

# Not an engine, but it makes the same promise: Palette/CommandFilter.cpp is pure
# string work with no DevKit and no DG, and a search ranking is exactly what cannot
# be judged by eye in Archicad â€” "did my change make the right command come first"
# is a question only a test answers.
# Palette/ParamVisibility.cpp joins it on the same terms (F3): show_when decides
# which parameter rows exist, and a row that wrongly vanishes reports nothing at
# all in Archicad â€” it just looks like a command with fewer settings.
set (EVP_PALETTE_SOURCES
    "${EVP_ROOT}/Sources/AddOn/Palette/AutomaticPreviewState.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/CommandFilter.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/ParamLayout.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/InputModel.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/WorkflowRows.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/WorkflowLog.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/ParamVisibility.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/PreviewPlanCamera.cpp"
    "${EVP_ROOT}/Sources/AddOn/Palette/PreviewPanelState.cpp")

set (EVP_COMMAND_SOURCES
    "${EVP_ROOT}/Sources/AddOn/Python/ForcedParamMerge.cpp")

# Grasshopper/HostState.cpp is the Grasshopper worker's lifecycle rules with
# nothing else in them -- no DevKit, no Win32, no CLR, so it qualifies here on
# the same terms as everything above. It earns its place for the ArchViz reason
# turned up one notch: every way of getting these transitions wrong produces a
# SECOND worker process, a host that claims to be running after a failed start,
# or a worker message served by an .apx that is already unloading, and none of
# the three reports itself. A live run cannot exercise them either -- there is no
# way to click a menu item twice fast enough to test the concurrent-start rule.
#
# Grasshopper/GhProtocol.cpp is the Archicad<->worker wire format, and it belongs
# here for a sharper version of the same argument. Framing is where a transport
# fails SILENTLY: a length read as a type, a payload cap checked after the
# allocation, a version accepted because nobody compared it. None of those
# produces an error at the boundary -- they produce a worker that reads one
# message as another, and a live Archicad tells you only that "Grasshopper did
# not work".
# WARNING: KEEP BOTH DevKit-FREE AND Win32-FREE. The moment either needs
# ACAPinc.h or <windows.h> it must leave this list, and the only offline gate on
# the worker's lifecycle and transport goes with it.
#
# Grasshopper/GhPreviewProtocol.cpp is the PREVIEW half of that wire, and it is
# the sharpest case in this whole file. On every other path in here the .apx is
# the producer; on this one the producer is a separate process running
# third-party Grasshopper components, and its declared counts, offsets and
# lengths end up indexing into memory inside Archicad.exe. An unvalidated
# segment offset is not a message read as another message -- it is an
# out-of-bounds read in the host, reachable from any definition a user opens.
# A malformed producer cannot be exercised live either: the producer Tapioca
# ships is the one that behaves.
#
# Grasshopper/GhSessionProtocol.cpp is the SESSION half of that wire: load a
# definition, set its inputs, solve it, publish the result. Its failures are the
# quiet kind too, and one of them is worse than a misread message -- the routing
# envelope is what decides whether a result may be PUBLISHED, so a generation or
# a revision read wrongly puts stale geometry on screen and makes it Applyable.
# Nothing about that looks like an error live; it looks like the wrong answer.
set (EVP_GRASSHOPPER_SOURCES
    "${EVP_ROOT}/Sources/AddOn/Grasshopper/GhProtocol.cpp"
    "${EVP_ROOT}/Sources/AddOn/Grasshopper/GhPreviewProtocol.cpp"
    "${EVP_ROOT}/Sources/AddOn/Grasshopper/GhSessionProtocol.cpp"
    "${EVP_ROOT}/Sources/AddOn/Grasshopper/GhWorkflowController.cpp"
    "${EVP_ROOT}/Sources/AddOn/Grasshopper/GhUndoBudget.cpp"
    "${EVP_ROOT}/Sources/AddOn/Grasshopper/HostState.cpp")

# SunStudy is the renderer-agnostic sun/shadow analysis core. It deliberately
# includes no Diligent header and calls no ACAPI, which is what lets the Diligent
# viewport, the WebGL study page and a headless run share one engine -- and what
# puts the whole of it under this offline gate rather than behind a live Archicad
# run. SunStudyRaster.cpp is the shadow camera's arithmetic, transcribed from
# together.
set (EVP_SUNSTUDY_SOURCES
    "${EVP_ROOT}/Sources/AddOn/SunStudy/CpuTraversal.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyOccluders.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyPointProfile.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunPathStudyData.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyObstruction.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyLiftedPoint.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyCrownClearance.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudySolarCut.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudySolarExposure.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudySolarCutCells.cpp"
    "${EVP_ROOT}/Sources/AddOn/NativeCommands/SunStudySeasonal.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudySampler.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/VisibilityStudy.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/ViewpointStudy.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyBackend.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyWinding.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyKernels.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyDisplayData.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunStudyDisplayAssembler.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/VisibilityStudyDisplay.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/VisibilityStudyController.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewpointStudyController.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PointGumball.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewpointProjection.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudViewpoint.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudViewpointService.cpp"
    # The shared point's Polyline path: the pure curve here, its ACAPI read stubbed
    # as "nothing imported" (AnalysisPathSourceStub.cpp).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/AnalysisPath.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/AnalysisProfile.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/AnalysisPathSourceStub.cpp"
    # The viewpoint's Bake button makes an Archicad Fill; stubbed as "nothing baked".
    "${CMAKE_CURRENT_SOURCE_DIR}/ViewpointBakeStub.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/AnalysisTabs.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantingHudModel.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantCatalogue.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantCatalogueCsv.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantTraits.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantingScheme.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantHardiness.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantingSizeFit.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantingSchemeScene.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantingZones.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlantingFiles.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/AnalysisLiveRerun.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudControls.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewpointOverlayGeometry.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunStudyObstructionGeometry.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunStudySolarCutPreview.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunStudyObstructionController.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudGumball.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyStore.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRecordCore.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyFollowerPolicy.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyReuse.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyAdvanceWorker.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyTaskWorker.cpp"
    # RayWorker is the GPU ray worker's platform-free half: wire, packets,
    # supervisor, and the worker service over a CPU reference backend, so the
    # crash lifecycle and the bit-exact contract run without a GPU.
    "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerReason.cpp"
    "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerProtocol.cpp"
    "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerPacket.cpp"
    "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerSupervisor.cpp"
    "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerService.cpp"
    "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerBatch.cpp"
    "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerClient.cpp"
    # The patch atlas's value holder: what the Rust fit produced, and its lookups.
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyPatchAtlas.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRoles.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyBounds.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewerFramePacing.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewerStatus.cpp"
    "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyLimits.cpp")

# NodeGraph is the owned graph document and evaluator with no host dependencies.
# WARNING: KEEP IT DevKit-FREE, DG-FREE AND Win32-FREE. If that changes, these
# real production sources can no longer be covered by the offline gate.
#
# ONE file in that directory is deliberately excluded and must stay excluded:
# ArchicadHostImpl.cpp is the ACAPI implementation of IArchicadHost. Everything
# else - including the Archicad NODES themselves - is written against that
# interface and is therefore listed below and covered here with a stub host.
# Adding ArchicadHostImpl.cpp to this list will not link; adding anything that
# includes ACAPinc.h has the same effect and means the boundary has been broken.
set (EVP_NODEGRAPH_SOURCES
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Data/AnyTree.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Data/AtomicValue.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Data/DataPath.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Data/Metadata.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Data/TreeIteration.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Data/TreeSerialization.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Data/ValueTypeAssistant.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ArchicadHost.cpp"
    # The seam between the graph runtime and the RENDERER, and the reason the
    # capture node is testable offline at all: the interface is here, the one
    # implementation is on the far side of the features boundary, and a suite
    # with no renderer installed exercises the "no renderer" path honestly.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/CaptureService.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ArchicadNodes.cpp"
    # The element type table. ElementReaderImpl.cpp - the ACAPI half that
    # fills it in - is deliberately ABSENT for the same reason
    # ArchicadHostImpl.cpp is: it includes the DevKit. The table itself is
    # pure, so what an element type IS and how a selection groups by it are
    # covered offline.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ElementClassification.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/BuiltinNodes.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/EvaluationPlan.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Evaluator.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/FaultBarrier.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Graph.cpp"
    # GeometryNodes is the geometry and transform FAMILY, split out of
    # BuiltinNodes the way ArchicadNodes already is: a family is the unit of
    # ownership, and one file carrying inputs, inspection, flow AND every solid,
    # curve and transform had grown past the point where anyone could find the
    # one they came for.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/GeometryNodes.cpp"
    # The portable half of code intelligence: LSP framing, request routing, URI
    # encoding and completion parsing. ScriptIntelligenceWin32.cpp - the half
    # that starts a process - is deliberately ABSENT for the same reason
    # ScriptWatcherWin32.cpp is, and the factory hook is what lets these tests
    # drive the protocol against a scripted fake server instead.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptIntelligence.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ParameterDescriptors.cpp"
    # NodeInputs is the one place that states "a wired input wins over the
    # typed-in one", so no family can implement that precedence backwards.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/NodeInputs.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/NodeLifting.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/GraphAlgorithms.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/GraphEdit.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/GraphReports.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/GraphRuntimeState.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/GraphSerializer.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/GraphStore.cpp"
    # Metadata/TapiocaMetadata.cpp is the typed property graph Tapioca keeps on an element and
    # the project's schema: pure, over the graph runtime's JSON beside it.
    "${EVP_ROOT}/Sources/AddOn/Metadata/TapiocaMetadata.cpp"
    "${EVP_ROOT}/Sources/AddOn/Metadata/TapiocaMetadataJson.cpp"
    "${EVP_ROOT}/Sources/AddOn/Metadata/TapiocaSchema.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Json.cpp"
    # The rhino.compute wire. DevKit-free and socket-free by construction, so the
    # half that fails silently - request shaping and response parsing - is proved
    # here. Process supervision is not, and lives in RhinoComputeManager.
    "${EVP_ROOT}/Sources/AddOn/RhinoCompute/RhinoComputeProtocol.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/NodeExecution.cpp"
    # The render family: what a headless capture is TOLD. Renderer-free by
    # construction - it names no ArchViz type and includes no Diligent header,
    # producing only a string in the capture command's own field names - so
    # unlike the renderer it configures, it is covered offline.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/RenderNodes.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/NodeRegistry.cpp"
    # PreviewProjection turns a graph's RESULTS into preview primitives. It is
    # here, in the node-graph suite rather than the preview one, because what it
    # has to get right is a graph question: which nodes preview, whether a
    # disabled one still does, and what a list of mixed values becomes.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/PreviewProjection.cpp"
    # The store it publishes into is Preview/GraphPreviewStore.cpp, listed with
    # the other preview sources below - one binary, so listing it twice would be
    # deduplicated rather than an error, which is exactly why it is worth not
    # doing.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ProjectGenerations.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ReferenceResolver.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/RunEvents.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/RunHistory.cpp"
    # The script node family. All of it is admitted EXCEPT ScriptWatcherWin32.cpp,
    # which includes <windows.h> - the same line ArchicadHostImpl.cpp sits on the
    # far side of. What that costs is the watcher's debounce; what it preserves is
    # that everything the watcher TRIGGERS - reading the file, parsing the header,
    # reshaping the node, dropping the edges that no longer fit - is covered here
    # with no Archicad and no APX rebuild.
    #
    # âš ï¸ ScriptRuntimeJs.cpp IS IN THIS LIST, and that is the point of embedding a
    # JS engine rather than borrowing the WebView's: a script node's evaluation,
    # its value marshalling and its time budget are all exercised offline. The
    # moment this file needs anything but quickjs and the standard library, it
    # must leave - and the offline gate for the riskiest code in the catalog,
    # which is code the USER wrote, goes with it.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptManifest.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptNodes.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptReload.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptRuntime.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptRuntimeJs.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptSource.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptValueJson.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ScriptWorkspace.cpp"
    # tree.* - the node family whose job is the shape of the data rather than
    # its content, so it opts out of NodeLifting via NodeType::treeBody. See
    # TreeNodes.hpp.
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/TreeNodes.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ListNodes.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/InputGathering.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/Value.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/ValueText.cpp"
    "${EVP_ROOT}/Sources/AddOn/NodeGraph/WorkerPool.cpp")

# ArchViz/MeshGroups.cpp qualifies on the same terms: no DevKit, no bgfx, no bx,
# nothing but <vector> and <algorithm>. It earns its place because getting it
# wrong does not FAIL -- every surface of an element renders in the first
# material's colour, which reads as a styling choice (plan Â§6.3, and the three.js
# side hit it once). That is invisible from inside Archicad unless you already
# know what the model should look like.
# âš ï¸ KEEP IT DevKit-FREE. The moment MeshGroups.cpp includes <bgfx/bgfx.h> it
# must leave this list, and the offline gate for Phase 6's riskiest algorithm
# goes with it.
# ArchViz/MaterialTable.cpp joins them on the same terms and for the same
# reason: a wrong material lookup does not fail, it renders the building in
# another surface's colours, and from inside Archicad that is indistinguishable
# from a design decision.
# ArchViz/DiligentClearCheck.cpp is here for the Diligent migration: it is the
# verdict half of the PLAT-RE22 clear A/B, deliberately kept free of D3D11 and
# Diligent so the sRGB/channel-order reasoning can be checked without a GPU.
# Getting it wrong reports a rendering fault that is not there (or hides one
# that is), and it took three live Archicad runs to notice that the last time.
# âš ï¸ KEEP IT <d3d11.h>-FREE â€” the DXGI format numbers are spelled out on purpose.
# The three scene-text engines and their tests. They are the only sources here
# that need FreeType/HarfBuzz headers.
set (EVP_SCENE_TEXT_SOURCES
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SceneTextAtlas.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SceneTextAtlasCache.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SceneTextLayout.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SceneTextLayoutCache.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SceneTextPlacement.cpp")
set (EVP_SCENE_TEXT_TESTS
    test_scenetextatlas.cpp
    test_scenetextatlascache.cpp
    test_scenetextlayout.cpp
    test_scenetextlayoutcache.cpp
    test_scenetextplacement.cpp)
set (EVP_ARCHVIZ_SOURCES
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MeshGroups.cpp"
    # ArchViz/SunStudyOverlay.cpp is the whole of the sun study's DISPLAY
    # correspondence: which atlas tile a rendered triangle reads, and through
    # which permutation. It includes no Diligent header for exactly that reason
    # -- the mapping is what cannot be judged from the picture (a wrong tile
    # renders as a plausible study), and it is therefore the part that has to be
    # checked numerically here rather than by looking at a viewport.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunStudyOverlay.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MaterialTable.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MaterialTexture.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewerMemory.cpp"
    # ArchViz/SurfaceClassifier.cpp decides what a surface IS from its numeric
    # channels alone. It is here for the strongest version of the ArchViz
    # argument: every wrong threshold renders a complete, correct building in
    # which one material is confidently the wrong substance, and the only way to
    # catch that is to run the real 219-surface template through it offline --
    # which needs no DevKit, because the classifier deliberately takes a plain
    # SurfaceMaterial and reads no name.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SurfaceClassifier.cpp"
    # ArchViz/BuildingMaterialSignal.cpp answers what a surface IS from the
    # building material behind the element, which is the only place that
    # information exists -- an Archicad surface describes appearance, not
    # substance. It is here because its whole design rests on two measured
    # facts (a standard priority scale, non-transferable fill guids) that can
    # only be checked by running it over two real projects offline.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingMaterialSignal.cpp"
    # ArchViz/SubstanceJoin.cpp is what finally gives that classifier a caller:
    # it folds the many-to-many body->surface join into one verdict per surface.
    # âš ï¸ IT IS HERE FOR THE SHARPEST VERSION OF THE ARCHVIZ REASON. Every way of
    # getting the join wrong renders a complete, plausible building in the wrong
    # materials -- no crash, no warning, and nothing on screen that says the
    # timber studs are being drawn as concrete. Pure by construction: no ACAPI,
    # no ModelerAPI, no Diligent, so the vote can be exercised offline against
    # exactly the ambiguous cases a real project produces.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SubstanceJoin.cpp"
    # ArchViz/AutoExposure.cpp is RE51.B9's exposure estimate and its white
    # balance. It is here because BOTH halves fail silently and plausibly: an
    # exposure that is wrong by a stop reads as a styling choice, and a white
    # balance applied in the wrong SENSE warms the image when asked to cool it
    # and looks entirely deliberate. Pure by construction -- which is the whole
    # reason the Kelvin arithmetic lives in C++ rather than in HLSL.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/AutoExposure.cpp"
    # ArchViz/ColourSpace.cpp is the sRGB transfer function. It is here because
    # a colour-space error is invisible in isolation and poisons every later
    # calibration: the RAL measurements that prove Archicad's colours are
    # display-referred are arithmetic, so they can be pinned exactly, offline.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ColourSpace.cpp"
    # ArchViz/ClayLook.cpp is the clay material override (issue #14 P2): pure, and its
    # wrong answers (a solid pane left in the blended pass, a clay chrome) look plausible.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ClayLook.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PointCloudPly.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PointCloudHierarchy.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PointCloudLod.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SceneCmdQueue.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ElementPacket.cpp"
    # ArchViz/ProjectSceneCache.cpp: the viewer's per-project scene on disk -- format, pool remap,
    # fingerprint rule, reconciliation and store (#14). Pure; the ACAPI readings live elsewhere.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ProjectSceneCache.cpp"
    # ElementPacket packs the selection's shape-defining edges (issue #118).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SelectionEdges.cpp"
    # ArchViz/TechnicalEdges.cpp: the model-wide technical edges' angle tiers and HUD style (#14 P2).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TechnicalEdges.cpp"
    # ArchViz/SectionPlane.cpp: the movable section plane's keep/cut side (#14 P2).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SectionPlane.cpp"
    # ArchViz/SectionCaps.cpp: the section caps' cut, fill and line, judged by area (#14 P2).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SectionCaps.cpp"
    # ArchViz/TemporalConvergence.cpp: the still-camera mean and when it restarts (#14 P1, #247, #248).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TemporalConvergence.cpp"
    # ArchViz/RayTracedView.cpp: the ray-traced style's scene flattening and accumulation rule (#231).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RayTracedView.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ScenePacketTrace.cpp"
    # SceneCmdQueue feeds ArchViz/Dxgi/HostOccluders at every batch boundary,
    # and that file is Direct3D 11. The stub answers the production "no room"
    # reply so the queue stops feeding; see the file for what it must not grow.
    "${CMAKE_CURRENT_SOURCE_DIR}/HostOcclusionLinkStub.cpp"
    # The occluder's per-element store: pure, so an element replaced or removed is pinned here.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Dxgi/OccluderStore.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentClearCheck.cpp"
    # RE51.D2: which API the viewport runs on. Pure, so WARP, unknown adapters and
    # half-capable GPUs are pinned here rather than on a machine that has none.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RenderBackend.cpp"
    # ArchViz/MatrixMath.cpp is the camera's two bx calls, rewritten bx-free for
    # the Diligent port. It belongs here more than almost anything else in
    # ArchViz: a left-handed view matrix over Archicad's right-handed world
    # renders the building MIRRORED, and a debug cube survives that looking
    # perfectly fine. It shipped once and was found by measuring which way pan
    # went, not by looking.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MatrixMath.cpp"
    # ArchViz/ShadowDepthFit.cpp: the depth range the sun's shadow cascades split (#234).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ShadowDepthFit.cpp"
    # ArchViz/Camera.cpp: CursorRay must agree with the view-projection the
    # frame is drawn with -- a mirrored axis is right at the centre and wrong
    # everywhere else, so it is pinned by a round trip, offline.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Camera.cpp"
    # ArchViz/ViewPresets.cpp: the named axonometric views over that camera (issue #88).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewPresets.cpp"
    # ArchViz/PickVote.cpp is the rule that decides WHICH element a click selects.
    # It has been wrong three times (PLAT-RE44 and the accuracy reports after it),
    # every time found by a human clicking on a building and reporting that the
    # wrong thing lit up -- a build, a sync and a restart per correction. The rule
    # is arithmetic over 64 integers, so it belongs here.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PickVote.cpp"
    # ArchViz/DebugCubeMesh.cpp is the instrument the renderer is calibrated
    # with. A reversed winding here and a mirrored view matrix produce the SAME
    # picture, so the cube has to be known-good before looking at it proves
    # anything about the renderer.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DebugCubeMesh.cpp"
    # ArchViz/AxisGnomonMesh.cpp is the instrument that answers "is the image
    # mirrored". Each arrow is one local geometry through a different axis
    # frame, and a frame whose (u x v) is not d is a REFLECTION -- the arrow
    # still points the right way while every triangle winds inside out.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/AxisGnomonMesh.cpp"
    # ArchViz/SunShadowMath.cpp decides where the sun's shadow camera goes, and
    # every way of getting it wrong produces a PICTURE rather than an error: a
    # frustum too small clips the shadow at a straight edge, too large blurs it,
    # inverted in depth shadows everything except what should be shadowed. The
    # test transforms the AABB's own corners through the matrix it returns and
    # checks they land inside the clip volume -- which is the property, not a
    # restatement of the arithmetic.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunShadowMath.cpp"
    # ArchViz/EnvironmentLighting.cpp reduces an HDR sky to nine SH
    # coefficients. It is here for the sharpest version of the usual ArchViz
    # reason: a stray factor of pi lights the whole building three times too
    # brightly, which reads as an EXPOSURE problem and gets tuned out
    # elsewhere in the shader -- after which the error is permanent and
    # invisible. A constant sky has an exactly known answer; nothing in
    # Archicad does.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/EnvironmentLighting.cpp"
    # ArchViz/PlanCameraMath.cpp turns a floor-plan window's measured
    # pixel-to-model mapping into a top-down orthographic camera. It belongs
    # here for the usual ArchViz reason -- every way of getting it wrong draws a
    # PICTURE -- and for one more: the two mappings it must REFUSE (sheared, and
    # mirrored) cannot be produced in Archicad on demand, so the only place they
    # can be exercised at all is a test that builds them by hand.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlanCameraMath.cpp"
    # ArchViz/PlanFrameRegistration.cpp measures how far one presented floor-plan
    # frame moved from the last, from the pixels alone: the ground truth the plan
    # frame record scores ACAPI's transform against. Rendered frames whose pan or
    # zoom is known exactly are the only way to know the instrument reads what it
    # claims before a live run depends on it.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlanFrameRegistration.cpp"
    # ArchViz/PlanOverlayContent.cpp turns the plan's own wall rings into the segments
    # the floor-plan overlay draws, relative to a double-precision origin. A wrong
    # segment is a picture, and a georeferenced project is the case no test file
    # in Archicad exercises by default.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlanOverlayContent.cpp"
    # ArchViz/OverlayLayers.cpp is the arbitrary geometry callers put on both overlays,
    # prepared for each; a wrong vertex is a picture in someone else's view.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayLayers.cpp"
    # ArchViz/GradientLibrary.cpp is the named colour ramps every ramp above resolves (#102).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/GradientLibrary.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayRampChoices.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SurfaceTakeoffLayer.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SurfaceTakeoffUi.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SurfaceTakeoffPage.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SurfaceTakeoffShot.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SurfaceTakeoffBoundaries.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SurfaceTakeoffCriteria.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/EditLayers.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/EditLayersPlacement.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/EditLandscapeLayers.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/VolumetricOverlay.cpp"
    # ArchViz/OverlayText.cpp and OverlayScene.cpp are what the Diligent guest draws on
    # the overlays -- labels laid out around their anchors, dimensions, styled meshes,
    # heatmaps and legends -- prepared without a device, so the placement is tested
    # against the real font and the real dimension geometry.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayText.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayScene.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlaySceneDimensions.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlaySceneScreen.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlaySceneCells.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlaySceneSolid.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlaySceneMath.cpp"
    # The HUD panels: laid out by the vendored Dear ImGui into triangles over its own
    # font atlas, the same library the add-on links (TapiocaImGui below). Every HUD's
    # look, dock and floating panel are HudShell's.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudShell.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudShellStyle.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudShellTabs.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudShellDock.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudShellNavigation.cpp"
    # TapiocaUI: the one HUD component library both surfaces draw through, and its gallery.
    # Every translation unit under ArchViz/TapiocaUI is listed here; check_cpp.py fails
    # the build gate when one is not, so a new widget cannot go untested by omission.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TapiocaUI/Foundation/ScopedStyle.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TapiocaUI/Foundation/AnalysisRunControl.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TapiocaUI/Foundation/Units.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TapiocaUI/Foundation/Icons.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TapiocaUI/Foundation/Iconoir.gen.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TapiocaUI/Demo/WidgetGallery.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/GraphicsSettings.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/GraphicsSettingsUi.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunControls.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunChartInfo.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunStudy.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudCaptureFrame.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlanting.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlantingResults.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlantingCatalogue.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlantingClimate.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/WindSolverAvailability.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudClimateFigures.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlantingScheme.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlantingFit.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlantingSchemeScene.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudPlantingZones.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/LayoutReportPage.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewerScreenshotGeometry.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunRun.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunPath.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunPathScene.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunStudyCylinderContour.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunPathLabels.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunPeriod.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunPeriodLegend.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunPoint.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunObstruction.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentHudSunSeasons.cpp"
    "${EVP_ROOT}/Sources/AddOn/NativeCommands/SunStudyHudStatus.cpp"
    # A triangle cut to its clip rectangle: the overlays draw ImGui's triangles without a scissor.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudClip.cpp"
    # The Debug tab's console: what to check when something fails, said from any thread.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudConsole.cpp"
    # The Selection page's Tapioca metadata: the schema's fields, their controls, an edit.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudMetadata.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudMassing.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingRules.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingSegmentMap.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingCalculation.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingMetrics.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingUsage.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingHeadroom.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingBakeGeometry.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingHeadroomDisplay.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingBuildings.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiagramLayout.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiagramSnapshot.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiagramReplay.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiagramGeometry.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/DiagramPublication.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudBuildingPlan.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudFloorPlanExport.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorProgramme.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorScheme.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeCheck.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeEdit.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeEditCount.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeEditSession.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeEditSkeleton.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeSketch.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeGather.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeEditDoor.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeDesigns.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorPlanner.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudFloorSchemeEdit.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudFloorSchemeMorph.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudFloorSchemeCanvas.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudFloorSchemeSkeleton.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudFloorSchemeOnView.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudLocked.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RoofSlope.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RoofSlopeLayer.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RoofSlopeBakePlan.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RoofSlopeDocument.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RoofSlopeHud.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RoofSlopeCanvas.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/RoofSlopeReport.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudRoof.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudVirtualEditor.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewerEditorFrame.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ViewerSceneLayers.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditor.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorArray.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorBoolean.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorDrawing.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorTrim.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorLandscape.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorEntrances.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorLandscapeCommand.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorLandscapePanel.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorRegions.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorMaterial.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorTerrain.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorFixedHeights.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudLengthField.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorDebug.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorDraft.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorRecipe.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorTerrainSetup.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorTerrainActivity.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorBake.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorTerrainPreview.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorNavigation.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorPlane.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorPanel.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorCommandBar.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorToolbar.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorInspector.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorOutliner.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorDraw.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorMap.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorMenu.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorMarquee.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorKeys.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorOrganize.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorSnap.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorSnapControls.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorCorners.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorCurves.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorEllipse.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudVirtualEditorLabels.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeSkeleton.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeAuthored.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeStages.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeRuns.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeCorners.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeDivide.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeGrid.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/FloorSchemeRooms.cpp"
    # A building's planned floors as one cell complex: rooms, walls, openings.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingTopology.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingTopologyBoundaries.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingTopologyClear.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingTopologyAccess.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingTopologyIds.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingTopologyExport.cpp"
    # The generator from a whole mass, one floor outline or one unit, into that complex.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/BuildingGenerator.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudFloorProgramme.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudFloorPlans.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingAreaCalculations.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingFacade.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingCollapseZone.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingCollapseProjection.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/TerrainProjection.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingCoverageHighlight.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudMassingStats.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingParcelCalculation.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/MassingSlices.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudMassingRules.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudMassingLabels.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudMassingDiagram.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudMassingParcels.cpp"
    # The building section: the massing slabs' floors picked and given their usage.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/HudSection.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudBuildings.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHud.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudCollect.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudKeyboard.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudHost.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudOwn.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudDisplays.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/GradientPresetChoice.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudControls.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudCriteria.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudCriteriaTable.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudItems.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHudEvents.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayClickTiming.cpp"
    # Where the HUD is on the view and whose a mouse gesture is (OverlayInput.cpp takes the messages).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHitMap.cpp"
    # Hover mode's pick in the plan: what is under the pointer, and what the HUD says of it.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayHover.cpp"
    # The hooks and the canvas themselves: plain Win32, a window of the test's own thread for the
    # canvas; its log lines go nowhere (ArchVizLogStub.cpp).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInput.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputCursor.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputHostMode.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputPointerShim.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputSnapshot.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputKeyboard.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputResidue.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayNavigationWatch.cpp"
    # Its camera samples (NAVJUMP): atomics and two Win32 calls, no device.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Dxgi/CameraFreshness.cpp"
    # Independent sun-analysis compute device; no renderer, window or ACAPI.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SunStudyGpuTraversal.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/ArchVizLogStub.cpp"
    # Which file the log writes when another Archicad writes archviz.log: plain Win32, two
    # claims of the test's own standing for two processes.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/LogClaim.cpp"
    # The experiment guard's crash-loop file, held while armed: a second Archicad's live one is
    # not a crash. Plain Win32, two holds of the test's own standing for two processes.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Breadcrumb.cpp"
    # What the 3D composition costs per Present: D3D11 timestamp queries in a ring read back
    # without waiting, driven here on a WARP device.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Dxgi/ComposeTiming.cpp"
    # Material-focus display pass: owned D3D11 copy/shader resources, no Archicad SDK or camera.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Dxgi/SurfaceFocusContext.cpp"
    # How an extraction pass tells its empty elements: ordinary, or a gap and why.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ExtractionReport.cpp"
    # Which draw is the 3D camera and how it is found again -- a resize, an edit, a view
    # change -- from context states as the census hands them over. Its commit points the
    # injection at the choice; the stub records where (InjectionCameraStub.cpp).
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Dxgi/CameraRecognizer.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/Dxgi/CameraRecognizerDiagnosis.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/InjectionCameraStub.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayFonts.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SceneTextFont.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/ImGuiContextLock.cpp"
    # The storey slices and the Watch annotations as overlay layers: which storeys, the
    # label's corner, each annotation primitive's drawn form.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/StorySliceOverlayContent.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/StorySliceSnapshot.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayAnnotationContent.cpp"
    # The massing slabs' floors: the floor rules and each slice's outline and area.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SlabSlices.cpp"
    "${EVP_ROOT}/Sources/AddOn/ArchViz/SlabBodies.cpp"
    # ArchViz/PlanAnchorRibbon.cpp turns a wall's 2D plan outline into the
    # triangles that draw it over the floor plan (PLAT-RE65). Same reason again
    # -- a wrong ribbon is a picture, not an error -- plus the arc half, which
    # carries a convention the repo CONTRADICTS ITSELF ABOUT (CommandUtils says
    # a positive arcAngle bulges right, polygon_area treats it as bulging left).
    # A test can at least pin down what this file does, so the live run only has
    # to settle which way Archicad means.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/PlanAnchorRibbon.cpp"
    # ArchViz/StorySliceUnion.cpp is the C++ port of the Python overlay's
    # sliceunion.py, and it is here for a reason the other entries do not have:
    # there are now TWO implementations of one boolean union -- this one draws in
    # the viewer, the Python one draws in Archicad -- and they are supposed to
    # produce the same outline for the same storey. test_storysliceunion.cpp is
    # deliberately the same cases as test_sliceunion.py so that "the same" is
    # checked rather than assumed. Without it the two drift, and the symptom is
    # two pictures of one building that disagree about where a wall is.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/StorySliceUnion.cpp"
    # ArchViz/StorySliceGeometry.cpp turns that union into what is actually
    # drawn. Both halves fail as PICTURES: a mirrored ribbon still outlines the
    # right walls, and an inside-out fill still covers a plausible region. The
    # tests assert the AREA the fill covers and the arc length the dash rides on
    # -- properties an incorrect implementation cannot accidentally satisfy.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/StorySliceGeometry.cpp"
    # ArchViz/OcclusionPrepass.cpp (PLAT-RE151) is the gate on the depth-only
    # pass that lets Grasshopper preview content go BEHIND Archicad's building.
    # It qualifies twice over. It is pure -- no Diligent, no DevKit, no Win32 --
    # and it is the ArchViz reason in its sharpest form: three of its four
    # answers are PICTURES with no error attached. Occluding over the PLAN hides
    # the preview behind storeys a plan does not show, which reads as the preview
    # transport failing; occluding in a shaded mode silently doubles the model's
    # vertex work for an identical frame; and refusing to occlude in wireframe is
    # the reported bug itself -- a sphere inside a room looking stuck to the
    # glass.
    # âš ï¸ THE GPU HALF IS ArchViz/DiligentSceneOcclusion.cpp AND IS DELIBERATELY
    # ABSENT, exactly as GhPreviewLayer is absent beside GhPreviewGeometry: it
    # owns a pipeline state and a draw loop and decides nothing.
    "${EVP_ROOT}/Sources/AddOn/ArchViz/OcclusionPrepass.cpp")

# The CloudCompare command builder is deliberately DevKit-free. It pins the
# external CLI contract while the runner itself remains in the ACAPI-free
# Python process-boundary source root.
set (EVP_CLOUDCOMPARE_SOURCES
     "${EVP_ROOT}/Sources/AddOn/Python/CloudCompareCommand.cpp")

set (EVP_ANNOTATION_SOURCES
     "${EVP_ROOT}/Sources/AddOn/Annotation/DimensionGeometry.cpp"
     "${EVP_ROOT}/Sources/AddOn/Annotation/DrawList.cpp"
     "${EVP_ROOT}/Sources/AddOn/ArchViz/AnnotationScreenLayout.cpp"
     "${EVP_ROOT}/Sources/AddOn/ArchViz/TraceAnnotationLayer.cpp")

set (EVP_PREVIEW_SOURCES
     "${EVP_ROOT}/Sources/AddOn/Preview/RetainedPreviewStore.cpp"
     "${EVP_ROOT}/Sources/AddOn/Preview/RetainedTraceSelection.cpp"
     "${EVP_ROOT}/Sources/AddOn/Preview/PreviewRuntimeState.cpp"
     # Preview/GhPreviewCache.cpp is the host's mirror of what Grasshopper
     # previews, and every rule in it fails SILENTLY in Archicad: a half-applied
     # batch is a picture of a building that never existed, a stale-epoch batch
     # draws geometry from a process that was killed, and a missed checksum
     # leaves the viewport permanently disagreeing with the canvas until someone
     # reopens the definition. None of the three produces an error, a log line,
     # or anything on screen a user could report as a fault.
     # âš ï¸ KEEP IT GPU-FREE, DevKit-FREE AND Win32-FREE. It is deliberately the
     # CPU half; the GPU half is ArchViz/GhPreviewLayer and the handover is
     # SceneCmdQueue. The moment this file needs any of the three it leaves this
     # list, and the offline gate on the delta protocol goes with it.
     "${EVP_ROOT}/Sources/AddOn/Preview/GhPreviewCache.cpp"
     # Preview/GhPreviewIngest.cpp is what the host DOES with a preview message
     # once the codec has decoded it: the order rules, the capability gate, the
     # shared-memory segment's lifetime, and what has to be written back down the
     # pipe. It is here for the same reason the cache is -- every failure on this
     # path is silent. A segment left mapped leaks a handle once per solve, and a
     # slider drag is hundreds of solves; an ack that is not sent leaks the
     # WORKER's segment instead; an ack sent early releases memory the worker is
     # still writing into.
     # âš ï¸ THE Win32 HALF IS Preview/GhPreviewSegmentView.cpp AND IS DELIBERATELY
     # ABSENT. It is the only file on this path that names a Win32 type, which is
     # exactly why the state machine reaches it through an interface: the tests
     # hand that interface a buffer.
     "${EVP_ROOT}/Sources/AddOn/Preview/GhPreviewIngest.cpp"
     # ArchViz/GhPreviewGeometry.cpp turns a preview snapshot into drawables, and
     # is pure for the reason every other ArchViz geometry file is: getting it
     # wrong produces a PICTURE rather than an error. A primitive routed to the
     # wrong surface draws plan linework in the model; an x-ray primitive left in
     # the depth-tested bucket is simply invisible inside the wall it exists to be
     # compared against; an unordered buffer flickers under any transparency.
     # âš ï¸ THE GPU HALF IS ArchViz/GhPreviewLayer.cpp AND IS DELIBERATELY ABSENT --
     # it owns nothing but buffers, PSOs and draws.
     "${EVP_ROOT}/Sources/AddOn/Preview/GraphPreviewStore.cpp"
     "${EVP_ROOT}/Sources/AddOn/ArchViz/GhPreviewGeometry.cpp"
     "${EVP_ROOT}/Sources/AddOn/PlanOverlay/OverlayOwnership.cpp"
     # PlanOverlay/OverlayBinding.cpp decides which Archicad window an overlay
     # belongs to and whether this tick should cost anything. Silent both ways:
     # an overlay that keeps polling while a schedule is in front looks exactly
     # like one that does not, and one that suspends when it should not simply
     # never appears.
     "${EVP_ROOT}/Sources/AddOn/PlanOverlay/OverlayBinding.cpp"
     "${EVP_ROOT}/Sources/AddOn/PlanOverlay/PlanTransformMath.cpp")

# The virtual editor's kernel: documents, gestures, snapping, numbers and handles
# with no Archicad, ImGui or Win32 header, so every editing rule is tested here.
set (EVP_EDIT_SOURCES
    "${EVP_ROOT}/Sources/AddOn/Edit/EditTypes.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditDocument.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditSession.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditRoof.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditSnap.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditSnapTargets.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditWorkingPlane.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditTracker.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditDisplayUnits.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditGizmo.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditGizmoContext.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditSelection.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPolyline.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPolylineCrossing.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPolylineOffset.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPolylineOffsetCleanup.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPolylineTrim.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPolylineActions.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditArrange.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditOrganize.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPrimitives.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditEllipse.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditImport.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditCompound.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditBoolean.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditDraft.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditShape.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPlanar.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPlanarBuild.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPlanarFlatten.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPlanarFaces.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscape.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditGradeToControls.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeDomain.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeFieldPlan.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeRecipe.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditRegionSurface.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditRegionTerrainQueries.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditMaterial.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeEntrance.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeEdge.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeEval.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeGeometry.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapePreview.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeSerialization.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeDeserialize.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeJson.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathNetwork.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathContours.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainBake.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainBakeDivide.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathCrossing.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathAlignment.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathProfile.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathSection.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathModel.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathEdit.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathTopology.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathSurface.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPathOutlineCache.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditProfileView.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditPublishedMesh.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditVolumetricDetail.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeVolumetric.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditMeshTopology.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditMeshStats.cpp"
    "${EVP_ROOT}/Sources/AddOn/Edit/EditMeshClean.cpp")
# The kernel without the Rust terrain bridge, for the editor benchmark.
set (EVP_EDIT_CORE_SOURCES ${EVP_EDIT_SOURCES})

if (TAPIOCA_LINK_RUST_GEOMETRY)
    list (APPEND EVP_EDIT_SOURCES
        # Region/unified terrain evaluation and its job dispatcher cannot enable
        # terrain consumers in the explicit legacy/no-Cargo configuration (#197).
        "${EVP_ROOT}/Sources/AddOn/Edit/EditRegionTerrain.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeTerrainJob.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainAdapter.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeTerrain.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeTerrainSplit.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeTerrainSolve.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditLandscapeUnifiedBuild.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditPublishedTerrain.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainDetail.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainBakeSurface.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainTriangulation.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainDesign.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainControls.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainDesignJob.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainOutline.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditTerrainCapture.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditSparseSolve.cpp")
endif ()

set (EVP_TEST_SOURCES
    test_extractioncapture.cpp
    test_mesh_extraction.cpp
    test_editdocument.cpp
    test_editcompound.cpp
    test_editboolean.cpp
    test_hudvirtualeditorboolean.cpp
    test_editsession.cpp
    test_editsnap.cpp
    test_editworkingplane.cpp
    test_editshape.cpp
    test_editplanar.cpp
    test_editplanaridentity.cpp
    test_editplanarrobustbuild.cpp
    test_editplanarrobustfaces.cpp
    test_editlandscape.cpp
    test_editlandscapedomain.cpp
    test_editlandscapefieldplan.cpp
    test_editmeshsnapshot.cpp
    test_editmeshstats.cpp
    test_editmeshclean.cpp
    test_editvolumetricdetail.cpp
    test_volumetricoverlay.cpp
    test_editregionsurface.cpp
    test_editregioncontourslope.cpp
    test_editmaterial.cpp
    test_editlandscapepreview.cpp
    test_editlandscapeentrance.cpp
    test_editlandscapeedge.cpp
    test_editgesturereplay.cpp
    test_editpathoutlinecache.cpp
    test_editsnaptargets.cpp
    test_editlandscapeconstraints.cpp
    test_editlandscapefillet.cpp
    test_editlandscapegenerated.cpp
    test_editlandscapestroke.cpp
    test_hudlandscapesets.cpp
    test_editlandscapeserialization.cpp
    test_virtualeditordebug.cpp
    test_editpathnetwork.cpp
    test_fillet2d.cpp
    test_editpathcontours.cpp
    test_editterrainbake.cpp
    test_editterrainbakedivide.cpp
    test_editpathcrossing.cpp
    test_edittracker.cpp
    test_editdisplayunits.cpp
    test_editgradetocontrols.cpp
    test_hudlengthfield.cpp
    test_editgizmo.cpp
    test_editselection.cpp
    test_editprimitives.cpp
    test_editimport.cpp
    test_editarrange.cpp
    test_editarraypolar.cpp
    test_editorganize.cpp
    test_editpolyline.cpp
    test_editpolylineoffset.cpp
    test_editpolylineoffsetcleanup.cpp
    test_editpolylinetrim.cpp
    test_editlayers.cpp
    test_editpathalignment.cpp
    test_editpathprofile.cpp
    test_editpathsection.cpp
    test_editpathcutunits.cpp
    test_editpathfillunits.cpp
    test_editpathcrossfallcontract.cpp
    test_editpath.cpp
    test_editprofileview.cpp
    test_hudvirtualeditor.cpp
    test_hudvirtualeditorfixtures.cpp
    test_hudvirtualeditorcommandbar.cpp
    test_hudvirtualeditorinspector.cpp
    test_hudvirtualeditorpolar.cpp
    test_hudvirtualeditorresize.cpp
    test_hudvirtualeditoroutliner.cpp
    test_hudvirtualeditorellipse.cpp
    test_viewereditor.cpp
    test_viewerscenelayers.cpp
    test_hudlandscape.cpp
    test_hudterrainsetup.cpp
    test_hudpathcutunits.cpp
    test_hudpathwidgetgesture.cpp
    test_hudvirtualeditordraft.cpp
    test_editdraft.cpp
    test_editlandscaperecipe.cpp
    test_hudvirtualeditorrecipe.cpp
    test_hudvirtualeditorsnap.cpp
    test_hudvirtualeditorsnapcontrols.cpp
    test_hudvirtualeditormap.cpp
    test_dimensiongeometry.cpp
    test_drawlist.cpp
    test_traceannotationlayer.cpp
    test_retainedpreviewstore.cpp
    test_watchdrawlist.cpp
    test_overlayownership.cpp
    test_overlaybinding.cpp
    test_planoverlaytransform.cpp
    test_previewplancamera.cpp
    test_previewpanelstate.cpp
    test_storysliceunion.cpp
    test_storyslicegeometry.cpp
    test_indexedslicecallers.cpp
    test_indexedsliceupload.cpp
    test_automaticpreview.cpp
    test_command_filter.cpp
    test_param_layout.cpp
    test_param_visibility.cpp
    test_slice.cpp
    test_clash.cpp
    test_query.cpp
    test_spatial.cpp
    test_serializer.cpp
    test_render.cpp
    test_normals.cpp
    test_geometryengine.cpp
    test_curves.cpp
    test_primitives.cpp
    test_planartriangulation.cpp
    test_meshgroups.cpp
    test_surfacesourcemap.cpp
    test_exposed_surface.cpp
    test_exposed_surface_disclosed.cpp
    test_surfacetakeoffcontroller.cpp
    test_exterior_surface.cpp
    test_surfacecriteria.cpp
    test_triangledegeneracy.cpp
    test_surfaceattributemap.cpp
    test_polygonpickstate.cpp
    test_elementpacket.cpp
    test_snapshotassembly.cpp
    test_wireframeedges.cpp
    test_scenecmdqueue.cpp
    ${EVP_SCENE_TEXT_TESTS}
    test_materialtable.cpp
    test_surfaceclassifier.cpp
    test_claylook.cpp
    test_buildingmaterialsignal.cpp
    test_substancejoin.cpp
    test_autoexposure.cpp
    test_diligentclear.cpp
    test_renderbackend.cpp
    test_matrixmath.cpp
    test_debugcubemesh.cpp
    test_axisgnomonmesh.cpp
    test_sunshadowmath.cpp
    test_environmentlighting.cpp
    test_plancameramath.cpp
    test_planframeregistration.cpp
    test_planoverlaycontent.cpp
    test_overlaylayers.cpp
    test_overlaytext.cpp
    test_overlayscene.cpp
    test_overlayscenecells.cpp
    test_gradientlibrary.cpp
    test_gradientpresetchoice.cpp
    test_overlayhud.cpp
    test_overlayhudcontrols.cpp
    test_overlayhudevents.cpp
    test_overlayhudwidgets.cpp
    test_overlayhudcriteriatable.cpp
    test_overlayhudown.cpp
    test_overlayhuddisplays.cpp
    test_hudshell.cpp
    test_hudhierarchy.cpp
    test_tapiocaui.cpp
    test_graphicssettings.cpp
    test_hudclip.cpp
    test_hudconsole.cpp
    test_hudmetadata.cpp
    test_hudmassing.cpp
    test_massingrules.cpp
    test_hudmassinglabels.cpp
    test_hudmassingdiagram.cpp
    test_massingparcels.cpp
    test_massingstats.cpp
    test_massingcollapse.cpp
    test_massingbuildings.cpp
    test_diagramlayout.cpp
    test_diagramsnapshot.cpp
    test_diagramreplay.cpp
    test_diagramplans.cpp
    test_hudbuildingplan.cpp
    test_floorscheme.cpp
    test_floorscheme_edit.cpp
    test_floorscheme_designs.cpp
    test_floorscheme_skeleton.cpp
    test_floorscheme_sketch.cpp
    test_floorscheme_gather.cpp
    test_floorscheme_door.cpp
    test_floorplanner.cpp
    test_buildingtopology.cpp
    test_buildinggenerator.cpp
    test_roofslope.cpp
    test_roofslope_bake.cpp
    test_roofslope_replan.cpp
    test_editroof.cpp
    test_overlayfloorplans.cpp
    test_hudfloorschemeedit.cpp
    test_hudfloorschemeskeleton.cpp
    test_floorprogramme.cpp
    test_massingheadroom.cpp
    test_massingbake.cpp
    test_terrainprojection.cpp
    test_massingfacade.cpp
    test_massingslices.cpp
    massing_corpus.cpp
    test_massingcorpus.cpp
    test_hudsection.cpp
    test_tapiocametadata.cpp
    test_overlayclicktiming.cpp
    test_overlayhitmap.cpp
    test_overlayinput.cpp
    quiet_desktop.cpp
    test_overlayhover.cpp
    test_overlaycomposer.cpp
    test_composetiming.cpp
    test_extractionreport.cpp
    # When a change to what the 3D window shows is acted on: header-only.
    test_modelcontentwatch.cpp
    test_occluderstore.cpp
    test_modelwatchroute.cpp
    test_elementchangejournal.cpp
    test_extractionslicewait.cpp
    # A stoppable gate wait gives a joining main thread its thread back: header-only.
    test_gatewait.cpp
    test_gatedoorbell.cpp
    test_modelstampwalk.cpp
    test_projectscenecache.cpp
    test_sunstudyresultkey.cpp
    test_logclaim.cpp
    test_breadcrumb.cpp
    test_camerarecognizer.cpp
    test_storysliceoverlay.cpp
    test_slabslices.cpp
    test_overlayannotations.cpp
    test_overlayshaders.cpp
    test_guestdepthpull.cpp
    test_guesthalo.cpp
    test_guestdashes.cpp
    test_guesthighlight.cpp
    test_overlayfonts.cpp
    # ArchViz/Dxgi/CameraLayout.hpp and CameraShaderSource.hpp are header-only and
    # name no D3D type: what Archicad's b2 holds, pinned with captured matrices.
    test_cameralayout.cpp
    # Where the census's anchor stands while it learns: header-only, on the cameras logged
    # by the whole-site run that never locked.
    test_cameraanchor.cpp
    test_camerachoice.cpp
    test_plananchorribbon.cpp
    test_pickvote.cpp
    # ArchViz/SelectionHighlightStyle.hpp is header-only: how the outline, edges and hover
    # relate (issue #118).
    test_selectionhighlightstyle.cpp
    test_selectionedges.cpp
    test_technicaledges.cpp
    test_sectionplane.cpp
    test_sceneshaders.cpp
    test_sectioncaps.cpp
    test_temporalconvergence.cpp
    test_materialtexture.cpp
    test_viewermemory.cpp
    test_startup_antialiasing.cpp
    test_frame_flash.cpp
    test_raytracedview.cpp
    test_occlusionprepass.cpp
    test_pointcloudply.cpp
    test_pointcloudhierarchy.cpp
    test_pointcloudlod.cpp
    test_cloudcompare.cpp
    test_queryoccluded.cpp
    test_bvhbuild.cpp
    test_cputraversal.cpp
    test_sunstudy_point_profile.cpp
    test_analysistabs.cpp
    test_plantinghudmodel.cpp
    test_plantcatalogue.cpp
    test_plantcataloguecsv.cpp
    test_plantingscheme.cpp
    test_plantingfixtures.cpp
    test_layoutreportplanting.cpp
    test_analysisliverun.cpp
    test_analysispath.cpp
    test_analysisprofile.cpp
    test_viewpointoverlay.cpp
    test_sunstudysolarcut.cpp
    test_sunstudysolarexposure.cpp
    test_sunstudysolarcutcells.cpp
    test_sunstudyobstruction_geometry.cpp
    test_sunstudyseasonal.cpp
    test_sunstudypreview.cpp
    test_sunpath.cpp
    test_sunpathmoment.cpp
    test_sunpathrender.cpp
    test_sunpathband.cpp
    test_sunpathscene.cpp
    test_sunpathcharts.cpp
    test_analysisruncontrol.cpp
    test_sunstudytaskworker.cpp
    test_sunstudybackend.cpp
    test_viewerpalettestate.cpp
    test_sunstudybounds.cpp
    test_sunstudycylindercontour.cpp
    test_viewerframepacing.cpp
    test_viewerstatus.cpp
    test_sunstudy_nocore.cpp
    test_cursortotarget.cpp
    test_camera_cursorray.cpp
    test_camera_plan.cpp
    test_camera_orbitpivot.cpp
    test_shadow_depth_fit.cpp
    test_viewpresets.cpp
    test_ghprotocol.cpp
    test_gh2overlayrequest.cpp
    test_ghsessionprotocol.cpp
    test_ghworkflowcontroller.cpp
    test_ghinputmodel.cpp
    test_workflowrows.cpp
    test_workflowlog.cpp
    test_rhinocomputeprotocol.cpp
    test_ghpreviewprotocol.cpp
    test_ghpreviewcache.cpp
    test_ghpreviewingest.cpp
    test_ghpreviewgeometry.cpp
    test_ghundobudget.cpp
    test_grasshopperhoststate.cpp
    test_nodegraph.cpp
    test_nodegraph_script.cpp
    test_datatree.cpp
    test_datatreeops.cpp
    test_treeserialization.cpp
    test_treeiteration.cpp
    test_anytree.cpp
    test_nodelifting.cpp
    test_treenodes.cpp
    test_listnodes.cpp
    test_elementclassification.cpp)

# ---- googletest (vendored source drop) -------------------------------------
# reference/ is gitignored, so a fresh clone has neither dependency. Say so here
# rather than letting the compiler fail on a missing header.
if (NOT EXISTS "${GTEST_DIR}/src/gtest-all.cc")
    message (FATAL_ERROR
        "GoogleTest not found at ${GTEST_DIR}.\n"
        "reference/ is gitignored â€” provision it once with "
        "tools/build/provision-reference.ps1 -FromUpstream -Profile test. "
        "See tests/cpp/README.md.")
endif ()
if (NOT EXISTS "${NANORT_INC}/nanort.h")
    message (FATAL_ERROR "nanort not found at ${NANORT_INC} â€” see AddOn/EvP/README.md.")
endif ()
if (NOT EXISTS "${GLM_INC}/glm/glm.hpp")
    message (FATAL_ERROR "GLM not found at ${GLM_INC} â€” see AddOn/EvP/README.md.")
endif ()
if (NOT EXISTS "${QUICKJS_DIR}/quickjs.c")
    message (FATAL_ERROR "quickjs-ng not found at ${QUICKJS_DIR} â€” run tools/build/provision-reference.ps1 -FromUpstream.")
endif ()

if (NOT EXISTS "${CLIPPER2_DIR}/Clipper2Lib/src/clipper.engine.cpp")
    message (FATAL_ERROR "Clipper2 not found at ${CLIPPER2_DIR} â€” see AddOn/EvP/README.md.")
endif ()
if (NOT EXISTS "${EARSTRIP_INC}/include/earstrip.hpp")
    message (FATAL_ERROR "earstrip not found at ${EARSTRIP_INC} â€” run tools/build/provision-reference.ps1 -FromUpstream -Profile test.")
endif ()

add_library (gtest_vendored STATIC
    "${GTEST_DIR}/src/gtest-all.cc"
    "${GTEST_DIR}/src/gtest_main.cc")
target_include_directories (gtest_vendored SYSTEM PUBLIC "${GTEST_DIR}/include")
target_include_directories (gtest_vendored PRIVATE "${GTEST_DIR}")
target_compile_features (gtest_vendored PUBLIC cxx_std_20)
if (MSVC)
    target_compile_options (gtest_vendored PRIVATE /EHsc /wd4996)
endif ()
find_package (Threads REQUIRED)
target_link_libraries (gtest_vendored PUBLIC Threads::Threads)

# See the add-on's CMakeLists for why this is quickjs-ng and why it is built from
# source in both graphs.
add_library (TapiocaQuickJs STATIC
    "${QUICKJS_DIR}/quickjs.c"
    "${QUICKJS_DIR}/libregexp.c"
    "${QUICKJS_DIR}/libunicode.c"
    "${QUICKJS_DIR}/cutils.c"
    "${QUICKJS_DIR}/xsum.c")
target_include_directories (TapiocaQuickJs SYSTEM PUBLIC "${QUICKJS_DIR}")
# âš ï¸ quickjs-libc.c IS DELIBERATELY ABSENT, and it is the security boundary rather
# than an oversight. Upstream gates it behind QJS_BUILD_LIBC; it is what provides
# `std` and `os` - file reads, writes, process spawning - to scripts. A script
# node sees its inputs and nothing else, so the library that would give it a
# filesystem must never be compiled in. test_nodegraph_script.cpp asserts `std`
# and `os` are undefined, so adding it here fails a test rather than quietly
# widening what a graph can do.
target_compile_definitions (TapiocaQuickJs PRIVATE _GNU_SOURCE)
if (WIN32)
    target_compile_definitions (TapiocaQuickJs PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
endif ()
# C11 for the atomics and _Generic quickjs-ng uses; it is a C library and must
# not be dragged into the C++ compiler by a stray target_compile_features.
set_target_properties (TapiocaQuickJs PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
if (MSVC)
    # âš ï¸ /std:c11 AND /experimental:c11atomics ARE BOTH REQUIRED, and C_STANDARD 11
    # above does not supply them. quickjs.c includes <stdatomic.h>, which MSVC's
    # own vcruntime_c11_stdatomic.h refuses with `#error "C atomics require C11 or
    # later"` unless the language flag is on - and MSVC still gates the atomics
    # themselves behind the experimental switch, which is what upstream's
    # CMakeLists does too. Without them the very first file fails to compile.
    target_compile_options (TapiocaQuickJs PRIVATE /std:c11 /experimental:c11atomics)
    # Third-party C compiled at our warning level otherwise; its warnings are not
    # ours to fix and would bury our own.
    target_compile_options (TapiocaQuickJs PRIVATE /W0 -D_CRT_SECURE_NO_WARNINGS)
endif ()

add_library (TapiocaClipper2 STATIC
    "${CLIPPER2_DIR}/Clipper2Lib/src/clipper.engine.cpp"
    "${CLIPPER2_DIR}/Clipper2Lib/src/clipper.offset.cpp"
    "${CLIPPER2_DIR}/Clipper2Lib/src/clipper.rectclip.cpp"
    "${CLIPPER2_DIR}/Clipper2Lib/src/clipper.triangulation.cpp")
target_compile_features (TapiocaClipper2 PUBLIC cxx_std_20)
target_compile_definitions (TapiocaClipper2 PUBLIC CLIPPER2_MAX_DECIMAL_PRECISION=8)
target_include_directories (TapiocaClipper2 SYSTEM PUBLIC "${CLIPPER2_DIR}/Clipper2Lib/include")

# The Dear ImGui the add-on links through Diligent-Imgui (DiligentTools' vendored
# 1.92.1), compiled plain: the HUD panels' layout is tested against the real library.
set (IMGUI_DIR "${REF_DIR}/DiligentEngine-master/DiligentTools/ThirdParty/imgui")
add_library (TapiocaImGui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp")
target_include_directories (TapiocaImGui SYSTEM PUBLIC "${IMGUI_DIR}")
if (MSVC)
    target_compile_options (TapiocaImGui PRIVATE /W0)
endif ()

# ---- the test binary -------------------------------------------------------
# The HUD's input layer calls the wide Win32 API through its macros (IDC_ARROW), as the add-on
# builds it: with UNICODE.
set_source_files_properties ("${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInput.cpp"
                             "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputCursor.cpp"
                             "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputHostMode.cpp"
                             "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputPointerShim.cpp"
                             "${EVP_ROOT}/Sources/AddOn/ArchViz/OverlayInputSnapshot.cpp"
                             PROPERTIES COMPILE_DEFINITIONS "UNICODE;_UNICODE")
add_executable (EvPGeomTests ${EVP_GEOM_SOURCES} ${EVP_PALETTE_SOURCES}
                               ${EVP_ARCHVIZ_SOURCES} ${EVP_SCENE_TEXT_SOURCES} ${EVP_CLOUDCOMPARE_SOURCES}
                                ${EVP_ANNOTATION_SOURCES} ${EVP_PREVIEW_SOURCES} ${EVP_COMMAND_SOURCES}
                                ${EVP_GRASSHOPPER_SOURCES}
                                 ${EVP_NODEGRAPH_SOURCES}
                                 ${EVP_SUNSTUDY_SOURCES}
                                 ${EVP_EDIT_SOURCES}
                                 ${EVP_TEST_SOURCES})
target_include_directories (EvPGeomTests PRIVATE
    "${EVP_ROOT}/Sources/AddOn"
    "${GEOM_DIR}"
    "${EVP_ROOT}/Sources/AddOn/Python"
    "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories (EvPGeomTests SYSTEM PRIVATE "${NANORT_INC}" "${GLM_INC}" "${EARSTRIP_INC}")
target_link_libraries (EvPGeomTests PRIVATE gtest_vendored TapiocaClipper2 TapiocaQuickJs TapiocaImGui
                                           ${TAPIOCA_TEXT_LIBS})
if (TAPIOCA_LINK_RUST_GEOMETRY)
    include ("${EVP_ROOT}/cmake/RustKernel.cmake")
    target_compile_definitions (EvPGeomTests PRIVATE TAPIOCA_GEOMETRY_RUST=1)
    target_sources (EvPGeomTests PRIVATE "${GEOM_DIR}/GeometryRustTerrain.cpp"
        "${GEOM_DIR}/GeometryRustIdentity.cpp"
        "${GEOM_DIR}/GeometryRustValue.cpp"
        "${GEOM_DIR}/GeometryRustAffine.cpp"
        "${GEOM_DIR}/GeometryRustPolyline.cpp"
        "${GEOM_DIR}/GeometryRustArc.cpp"
        "${GEOM_DIR}/GeometryRustPlane.cpp"
        "${GEOM_DIR}/GeometryRustMeshPrep.cpp"
        "${GEOM_DIR}/GeometryRustSdf.cpp"
        "${EVP_ROOT}/Sources/AddOn/Edit/EditVolumetricDetailJob.cpp"
        "${GEOM_DIR}/GeometryRustGrading.cpp"
        "${GEOM_DIR}/GeometryRustTerrainField.cpp"
        "${GEOM_DIR}/GeometryRustHybridTerrain.cpp"
        "${GEOM_DIR}/GeometryRustUnifiedTerrain.cpp"
        "${GEOM_DIR}/GeometryRustOutlineTerrain.cpp"
        "${GEOM_DIR}/GeometryRustRaycast.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRust.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustSampling.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustReceptor.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustLightClass.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustWeather.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/ZipArchive.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyweather.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustClimate.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudySkyMask.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyclimate.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyClimateRun.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyComfort.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyclimaterun.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyDliMap.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudydlimap.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyPlantingAreas.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustAtlas.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustOcclusion.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustSession.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustReuse.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustSurface.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustStudy.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustAnnual.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustFollower.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustViews.cpp"
        # The ray workers' CPU oracle runs the production (Rust) accumulator,
        # so it and every test held to it need the archive (P7).
        "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerCpuReference.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_rayworker.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudy_rust_study.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudy_rust_annual.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudy_rust_flip.cpp"
        # A study runs only on the Rust core (P7a): every test that files one in
        # the store, advances it or reuses it needs the archive.
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudystore.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudystore_concurrency.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyadvanceworker.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudydisplaypreparation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyreuse.cpp"
        # The accumulator, session and follower policy are the Rust core's;
        # these are the deleted C++ classes' tests, ported onto it.
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyocclusion.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudysession.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyfollower.cpp"
        # Since P7b every sun-study kernel runs in the Rust core: the tests that
        # reach a kernel (directly, through the facade or through a study) need it.
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunpathstudydata.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunseries.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyatlas.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudygputraversal.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyhud.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_viewerscreenshot.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudylimits.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyobstruction.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyobstruction_controller.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyoccluders.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyoverlay.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudypatchatlas.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudypreset.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyreading.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyreceivers.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyreceptor.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudylightclass.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyplantingareas.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyroles.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudysampler.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudyselectionbinding.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudysolarcut_replay.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudysolarcutpreview.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudystepatlas.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudysurfacesampling.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudytextureupdates.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_sunstudywinding.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_viewpointcollisions.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_viewpointstudy.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_visibilitystudy.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_parity.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_identity.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_value.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_affine.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_polyline.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_arc.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_builders.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_plane.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_polygon.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_raycast_rust_parity.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_terrain.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_terrain_corpus.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_terrain_field.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_hybrid_terrain.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_unified_terrain.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editterrainadapter.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editlandscapeterrain.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editlandscapeterrainsolve.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editterraintriangulation.cpp"
        # These suites call the Rust-backed terrain consumers directly, including
        # debugreplay::Run. They are not legacy/no-Cargo tests (#197).
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editpublishedterrain.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editregionterrain.cpp"
        # Typed slope conversion is a Rust service too; these integration suites
        # cannot assert successful conversion in the explicit no-Rust build.
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editpathcrossfallunits.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_hudmixedpathsections.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editterraindesign.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editterraindetail.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editterrainbakesurface.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editterraincontrols.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_editsparsesolve.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_grading.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_mesh_prep.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_sdf.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_volumetricdetailjob.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_volumetricworkflow.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/test_geometry_rust_extraction.cpp")
    TapiocaLinkRustCore (EvPGeomTests)
endif ()
option (TAPIOCA_BUILD_GEOMETRY_BENCHMARKS "Build opt-in geometry measurement executables" OFF)
# The editor kernel's share of a locked editor's frame, replayed (edit_gesture_replay.hpp).
# Needs neither Rust nor Archicad: the edit kernel, Fillet2D, Json and Clipper2.
option (TAPIOCA_BUILD_EDIT_BENCHMARK "Build the opt-in editor gesture replay benchmark" OFF)
if (TAPIOCA_BUILD_EDIT_BENCHMARK)
    add_executable (TapiocaEditBench benchmark_edit.cpp ${EVP_EDIT_CORE_SOURCES}
        "${GEOM_DIR}/Fillet2D.cpp" "${EVP_ROOT}/Sources/AddOn/NodeGraph/Json.cpp")
    target_compile_features (TapiocaEditBench PRIVATE cxx_std_20)
    target_include_directories (TapiocaEditBench PRIVATE "${EVP_ROOT}/Sources/AddOn" "${GEOM_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries (TapiocaEditBench PRIVATE TapiocaClipper2)
endif ()
# The sun study's CPU traversal against triangle count, thread count and the
# analysis/context split (#97 P0). C++ only: the nanort index and RunCpuTraversal.
option (TAPIOCA_BUILD_SUNTRACE_BENCHMARK "Build the opt-in sun-trace traversal benchmark" OFF)
if (TAPIOCA_BUILD_SUNTRACE_BENCHMARK)
    add_executable (TapiocaSunTraceBench benchmark_suntrace.cpp
        "${GEOM_DIR}/QueryEngine.cpp" "${GEOM_DIR}/BvhBuild.cpp" "${GEOM_DIR}/MeshSerializer.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/CpuTraversal.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyOccluders.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRoles.cpp")
    target_compile_features (TapiocaSunTraceBench PRIVATE cxx_std_20)
    target_include_directories (TapiocaSunTraceBench PRIVATE "${EVP_ROOT}/Sources/AddOn" "${GEOM_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_include_directories (TapiocaSunTraceBench SYSTEM PRIVATE "${NANORT_INC}")
    target_compile_definitions (TapiocaSunTraceBench PRIVATE TAPIOCA_BENCH_CONFIG="$<CONFIG>")
endif ()
# S0 exposed-surface timing reuses the production C++ kernel and independent
# analytic fixtures. This target has no Rust, Archicad or test-executable link
# dependency; use TAPIOCA_LINK_RUST_GEOMETRY=OFF for a Rust-free configure.
option (TAPIOCA_BUILD_EXPOSED_SURFACE_BENCHMARK "Build the opt-in exposed-surface benchmark" OFF)
if (TAPIOCA_BUILD_EXPOSED_SURFACE_BENCHMARK)
    add_executable (TapiocaExposedSurfaceBench benchmark_exposed_surface.cpp
        "${GEOM_DIR}/ExposedSurface.cpp"
        "${GEOM_DIR}/ExposedSurfaceInputs.cpp"
        "${GEOM_DIR}/ExposedSurfaceContact.cpp"
        "${GEOM_DIR}/SurfaceCoverage.cpp"
        "${GEOM_DIR}/SurfaceSourceMap.cpp"
        "${GEOM_DIR}/SurfaceSourceBoundary.cpp"
        "${GEOM_DIR}/GeometryEngine.cpp"
        "${GEOM_DIR}/PlanarTriangulation.cpp"
        "${GEOM_DIR}/SliceEngine.cpp")
    target_compile_features (TapiocaExposedSurfaceBench PRIVATE cxx_std_20)
    target_include_directories (TapiocaExposedSurfaceBench PRIVATE
        "${EVP_ROOT}/Sources/AddOn" "${GEOM_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_include_directories (TapiocaExposedSurfaceBench SYSTEM PRIVATE "${EARSTRIP_INC}" "${GLM_INC}")
    target_compile_definitions (TapiocaExposedSurfaceBench PRIVATE TAPIOCA_BENCH_CONFIG="$<CONFIG>")
    target_link_libraries (TapiocaExposedSurfaceBench PRIVATE TapiocaClipper2)
    if (WIN32)
        target_link_libraries (TapiocaExposedSurfaceBench PRIVATE psapi)
    endif ()
endif ()
if (TAPIOCA_LINK_RUST_GEOMETRY)
    set_source_files_properties (test_geometry_rust_terrain_corpus.cpp PROPERTIES COMPILE_DEFINITIONS
        TAPIOCA_TERRAIN_CORPUS="${EVP_ROOT}/rust/tests/fixtures/landscape.terrain")
endif ()
if (TAPIOCA_BUILD_GEOMETRY_BENCHMARKS)
    if (NOT TAPIOCA_LINK_RUST_GEOMETRY OR EVP_SANITIZE)
        message (FATAL_ERROR "Geometry measurements require Rust ON and sanitizers OFF")
    endif ()
    add_executable (TapiocaCompositionBench benchmark_composition.cpp
        "${GEOM_DIR}/Transforms.cpp" "${GEOM_DIR}/GeometryEngine.cpp" "${GEOM_DIR}/GeometryRustAffine.cpp")
    target_compile_features (TapiocaCompositionBench PRIVATE cxx_std_20)
    target_include_directories (TapiocaCompositionBench PRIVATE "${EVP_ROOT}/Sources/AddOn" "${GEOM_DIR}")
    target_include_directories (TapiocaCompositionBench SYSTEM PRIVATE "${GLM_INC}")
    target_compile_definitions (TapiocaCompositionBench PRIVATE TAPIOCA_BENCH_CONFIG="$<CONFIG>")
    target_link_libraries (TapiocaCompositionBench PRIVATE TapiocaClipper2)
    if (WIN32)
        target_link_libraries (TapiocaCompositionBench PRIVATE psapi)
    endif ()
    TapiocaLinkRustCore (TapiocaCompositionBench)
    add_executable (TapiocaTerrainBench benchmark_terrain.cpp
        "${GEOM_DIR}/GeometryRustTerrain.cpp" "${GEOM_DIR}/GeometryRustIdentity.cpp")
    target_compile_features (TapiocaTerrainBench PRIVATE cxx_std_20)
    target_include_directories (TapiocaTerrainBench PRIVATE "${EVP_ROOT}/Sources/AddOn" "${GEOM_DIR}")
    target_compile_definitions (TapiocaTerrainBench PRIVATE
        TAPIOCA_BENCH_CONFIG="$<CONFIG>"
        TAPIOCA_TERRAIN_CORPUS="${EVP_ROOT}/rust/tests/fixtures/landscape.terrain")
    if (WIN32)
        target_link_libraries (TapiocaTerrainBench PRIVATE psapi)
    endif ()
    TapiocaLinkRustCore (TapiocaTerrainBench)
endif ()

# The overlays' HLSL is compiled by the test that holds it (test_overlayshaders.cpp):
# the compiler and its reflection, no GPU. The guest's depth pull is RUN, on WARP --
# the software device every Windows has, no hardware GPU (test_guestdepthpull.cpp).
if (WIN32)
    target_link_libraries (EvPGeomTests PRIVATE d3dcompiler dxguid d3d11 dxgi)
    # The DXR worker's backend, differential against the CPU reference backend
    # (test_dxrbackend.cpp). It creates its own D3D12 device and SKIPS without a
    # DXR Tier 1.0 adapter. The worker executable itself is built by the add-on.
    # Both differentials are held to the CPU reference, so both need Rust.
    if (TAPIOCA_LINK_RUST_GEOMETRY)
        target_sources (EvPGeomTests PRIVATE test_dxrbackend.cpp
            "${EVP_ROOT}/Sources/DxrWorker/DxrDevice.cpp"
            "${EVP_ROOT}/Sources/DxrWorker/DxrBackend.cpp")
        target_link_libraries (EvPGeomTests PRIVATE d3d12)
    endif ()
    target_include_directories (EvPGeomTests PRIVATE "${EVP_ROOT}/Sources")
    # The worker's Win32 transport over a real pipe and file mappings
    # (test_rayworkerwin32.cpp), and the worker executable it spawns: built
    # beside the test binary so the test finds it without an installed add-on.
    if (TAPIOCA_LINK_RUST_GEOMETRY)
        target_sources (EvPGeomTests PRIVATE test_rayworkerwin32.cpp
            "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerWin32.cpp"
            "${EVP_ROOT}/Sources/AddOn/RayWorker/RayWorkerTraversal.cpp")
    endif ()
    set (EVP_RAYWORKER "${EVP_ROOT}/Sources/AddOn/RayWorker")
    add_executable (TapiocaDxrWorker
        "${EVP_ROOT}/Sources/DxrWorker/DxrWorkerMain.cpp"
        "${EVP_ROOT}/Sources/DxrWorker/DxrDevice.cpp"
        "${EVP_ROOT}/Sources/DxrWorker/DxrBackend.cpp"
        "${EVP_RAYWORKER}/RayWorkerWin32.cpp" "${EVP_RAYWORKER}/RayWorkerService.cpp"
        "${EVP_RAYWORKER}/RayWorkerProtocol.cpp" "${EVP_RAYWORKER}/RayWorkerPacket.cpp"
        "${EVP_RAYWORKER}/RayWorkerReason.cpp" "${EVP_RAYWORKER}/RayWorkerBatch.cpp")
    target_compile_features (TapiocaDxrWorker PRIVATE cxx_std_20)
    target_include_directories (TapiocaDxrWorker PRIVATE "${EVP_ROOT}/Sources/AddOn" "${EVP_ROOT}/Sources")
    target_link_libraries (TapiocaDxrWorker PRIVATE d3d12 dxgi)
    add_dependencies (EvPGeomTests TapiocaDxrWorker)
endif ()

# The OptiX backend's strict differential (test_optixbackend.cpp), only where
# the CUDA toolkit and OptiX SDK are installed; it skips without an RT device.
if (WIN32)
    include ("${EVP_ROOT}/cmake/OptixWorker.cmake")
    tapioca_find_optix ()
    if (TAPIOCA_OPTIX_FOUND)
        if (TAPIOCA_LINK_RUST_GEOMETRY)
            target_sources (EvPGeomTests PRIVATE test_optixbackend.cpp
                "${EVP_ROOT}/Sources/OptixWorker/OptixBackend.cpp")
            tapioca_add_optix_ir (EvPGeomTests "${EVP_ROOT}/Sources")
            target_compile_definitions (EvPGeomTests PRIVATE TAPIOCA_TEST_OPTIX_WORKER=1)
        endif ()
        add_executable (TapiocaOptixWorker
            "${EVP_ROOT}/Sources/OptixWorker/OptixWorkerMain.cpp"
            "${EVP_ROOT}/Sources/OptixWorker/OptixBackend.cpp"
            "${EVP_RAYWORKER}/RayWorkerWin32.cpp" "${EVP_RAYWORKER}/RayWorkerService.cpp"
            "${EVP_RAYWORKER}/RayWorkerProtocol.cpp" "${EVP_RAYWORKER}/RayWorkerPacket.cpp"
            "${EVP_RAYWORKER}/RayWorkerReason.cpp" "${EVP_RAYWORKER}/RayWorkerBatch.cpp")
        target_compile_features (TapiocaOptixWorker PRIVATE cxx_std_20)
        target_include_directories (TapiocaOptixWorker PRIVATE "${EVP_ROOT}/Sources/AddOn" "${EVP_ROOT}/Sources")
        tapioca_add_optix_ir (TapiocaOptixWorker "${EVP_ROOT}/Sources")
        add_dependencies (EvPGeomTests TapiocaOptixWorker)
    endif ()
endif ()

# The ray workers' share of a sun study over real IPC against the CPU reference
# (raycast E5, #43): cold start, upload, build, warm p50/p95. It runs the worker
# executables built beside it; no timing assertions.
option (TAPIOCA_BUILD_RAYWORKER_BENCHMARK "Build the opt-in GPU ray worker benchmark" OFF)
if (TAPIOCA_BUILD_RAYWORKER_BENCHMARK AND WIN32)
    if (NOT TAPIOCA_LINK_RUST_GEOMETRY)
        message (FATAL_ERROR "The ray worker benchmark's CPU oracle is the Rust accumulator: Rust ON")
    endif ()
    add_executable (TapiocaRayWorkerBench benchmark_rayworker.cpp
        "${GEOM_DIR}/QueryEngine.cpp" "${GEOM_DIR}/BvhBuild.cpp" "${GEOM_DIR}/MeshSerializer.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/CpuTraversal.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRust.cpp"
        "${EVP_ROOT}/Sources/AddOn/SunStudy/SunStudyRustOcclusion.cpp"
        "${EVP_RAYWORKER}/RayWorkerReason.cpp" "${EVP_RAYWORKER}/RayWorkerProtocol.cpp"
        "${EVP_RAYWORKER}/RayWorkerPacket.cpp" "${EVP_RAYWORKER}/RayWorkerSupervisor.cpp"
        "${EVP_RAYWORKER}/RayWorkerService.cpp" "${EVP_RAYWORKER}/RayWorkerCpuReference.cpp"
        "${EVP_RAYWORKER}/RayWorkerClient.cpp" "${EVP_RAYWORKER}/RayWorkerWin32.cpp")
    target_compile_features (TapiocaRayWorkerBench PRIVATE cxx_std_20)
    target_include_directories (TapiocaRayWorkerBench PRIVATE "${EVP_ROOT}/Sources/AddOn" "${GEOM_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}")
    target_include_directories (TapiocaRayWorkerBench SYSTEM PRIVATE "${NANORT_INC}")
    target_compile_definitions (TapiocaRayWorkerBench PRIVATE TAPIOCA_BENCH_CONFIG="$<CONFIG>"
        TAPIOCA_GEOMETRY_RUST=1)
    TapiocaLinkRustCore (TapiocaRayWorkerBench)
    add_dependencies (TapiocaRayWorkerBench TapiocaDxrWorker)
    if (TARGET TapiocaOptixWorker)
        add_dependencies (TapiocaRayWorkerBench TapiocaOptixWorker)
    endif ()
endif ()

if (MSVC)
    # /W4 on OUR code (docs/guides/testing.md Â§5). The add-on ships at /W3; the host-free core
    # is where a stricter gate is affordable, so it starts here.
    target_compile_options (EvPGeomTests PRIVATE /W4 /EHsc /MP -D_CRT_SECURE_NO_WARNINGS)
else ()
    target_compile_options (EvPGeomTests PRIVATE -Wall -Wextra)
endif ()

if (EVP_SANITIZE)
    if (MSVC)
        # MSVC's ASan turns on STL container annotations, which change the ABI of
        # std::string/vector/optional. EVERY object in the link must agree, so the
        # flag goes on gtest as well â€” otherwise the link fails with LNK2038
        # "mismatch detected for 'annotate_string'".
        target_compile_options (EvPGeomTests    PRIVATE /fsanitize=address)
        target_compile_options (gtest_vendored  PRIVATE /fsanitize=address)
        target_compile_options (TapiocaClipper2 PRIVATE /fsanitize=address)
    else ()
        target_compile_options (EvPGeomTests   PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options    (EvPGeomTests   PRIVATE -fsanitize=address,undefined)
        target_compile_options (gtest_vendored PRIVATE -fsanitize=address,undefined)
        target_link_options    (gtest_vendored PRIVATE -fsanitize=address,undefined)
        target_compile_options (TapiocaClipper2 PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    endif ()
endif ()

# Where the real-dump fixtures live, so a test can find them without a hard-coded
# absolute path. Tests SKIP (not fail) when a fixture is absent, so a fresh clone
# without dumps still goes green.
# EVP_TEST_FIXTURE_DIR is the SMALL, COMMITTED fixtures beside the tests, as
# distinct from EVP_DUMP_DIR's large captures that may be absent on a fresh
# machine. The real-sky fixture lives there because an environment projection
# cannot be validated on synthetic input alone (CLAUDE.md), and a 98 KB
# downsample of a real HDR probe is small enough to track.
target_compile_definitions (EvPGeomTests PRIVATE
    EVP_DUMP_DIR="${EVP_ROOT}/../../dump"
    EVP_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    # âš ï¸ THE SHIPPED EXAMPLES ARE THE FIXTURE, RATHER THAN A COPY OF THEM. They
    # are what a user points a node at first, so their headers ARE the contract
    # this feature makes; a private copy beside the tests would let the two drift
    # and the examples are the half that would rot. An example whose header stops
    # parsing should fail the suite, because it has stopped being an example.
    EVP_TEST_SCRIPT_DIR="${EVP_ROOT}/GraphScripts")
target_compile_definitions (EvPGeomTests PRIVATE EVP_SCENE_TEXT_FONT="${TAPIOCA_TEXT_FONT}")

enable_testing ()
include (GoogleTest)
gtest_discover_tests (EvPGeomTests DISCOVERY_TIMEOUT 60)

# Compile the real indexed slice buffer/draw seam without linking an add-on or
# requiring a device/DevKit. The same pinned Diligent headers already supply ImGui.
if (WIN32)
    set (SLICE_DILIGENT "${REF_DIR}/DiligentEngine-master")
    add_library (TapiocaSliceRenderCompile OBJECT
        "${EVP_ROOT}/Sources/AddOn/ArchViz/StorySliceLayer.cpp"
        "${EVP_ROOT}/Sources/AddOn/ArchViz/DiligentSceneDraw.cpp")
    target_include_directories (TapiocaSliceRenderCompile PRIVATE "${EVP_ROOT}/Sources/AddOn")
    target_include_directories (TapiocaSliceRenderCompile SYSTEM PRIVATE
        "${SLICE_DILIGENT}/DiligentCore/Graphics/GraphicsEngine/interface"
        "${SLICE_DILIGENT}/DiligentCore/Common/interface"
        "${SLICE_DILIGENT}/DiligentCore/Primitives/interface"
        "${SLICE_DILIGENT}/DiligentCore/Platforms/interface"
        "${SLICE_DILIGENT}/DiligentFX" "${GLM_INC}")
    target_compile_definitions (TapiocaSliceRenderCompile PRIVATE PLATFORM_WIN32=1 NOMINMAX)
    add_dependencies (EvPGeomTests TapiocaSliceRenderCompile)
endif ()
