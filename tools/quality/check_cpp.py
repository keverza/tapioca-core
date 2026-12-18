"""Run the C++ architecture gate and clang-format on touched files.

The architecture checks cover the whole add-on and remain the build's blocking
gate. The clang-format check is intentionally file-oriented: unconverted legacy
sources do not block an unrelated change. Missing local developer tools warn and
pass, matching the repository's incremental-adoption policy.

    check_cpp.py                       architecture gate + style of staged files
    check_cpp.py --style-only <file>   style of named files, no architecture gate
    check_cpp.py --style-only --fix <file>
                                       format those files in place
    check_cpp.py --report              tree-wide conversion progress, always 0

The style covers layout only. The identifier convention it cannot check --
PascalCase types and functions, camelCase variables, API_ reserved to
Graphisoft -- is written in AGENTS.md.
"""

from __future__ import annotations

import argparse
import contextlib
import io
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
ADDON_SRC = REPO_ROOT / "AddOn" / "EvP" / "Sources" / "AddOn"
EXCLUDED_PARTS = {"_deps", "archive", "build_29", "dist", "node_modules", "reference"}
CPP_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx"}
SOFT_CAP = 600
HARD_CAP = 1000

# path relative to Sources/AddOn -> (max lines allowed, why it is allowed)
# A file here may NOT grow. Shrink the number when you shrink the file.
OVERSIZED = {
    "ArchViz/OverlayController.cpp": (
        1005,
        "the file sat exactly at the cap when #145 needed the 3D heartbeat timed and its redraws "
        "timestamped (OverlayNavigationWatch: an include, the heartbeat's scope, a note at each of "
        "its two 3D redraws). The seam for the split is the 3D heartbeat and its redraw gate -- TickProc, "
        "HeartbeatHud3D, RefreshHud3D, Redraw3D, ReleaseHeldRedraw3D and their session state -- "
        "against the view-following controller; that split is its own structural commit "
        "(OVERLAY-INVARIANTS.md section 13) and deletes this entry",
    ),
    "ArchViz/Dxgi/InjectionRenderer.cpp": (
        1030,
        "THE SEAM IS NAMED AND THIS IS A DEBT, NOT A LICENCE. The ~22 session counters, "
        "BeginSession and GetInjectionStats are one coherent unit -- what this session has "
        "counted and how it is reported -- and belong in Dxgi/InjectionTelemetry. That is "
        "roughly 110 lines with no behavioural change and it is the NEXT structural commit. "
        "The entry exists because the alternative was worse: the camera-freshness repair is "
        "a user-visible regression fix and section 13 of OVERLAY-INVARIANTS.md forbids "
        "mixing a repair with a refactor, so the refactor waits for its own commit rather "
        "than riding in on this one. The previous entry for this file was DELETED when the "
        "OverlayComposer seam was cut; this is a new debt for a different seam and it is "
        "expected to be deleted the same way",
    ),
    "ArchViz/Dxgi/ViewMatrixCandidates.cpp": (
        995,
        "stage 3's DISCOVERY scorer and the tracked window table it reads. The census, "
        "the four single-block variants, the products of pairs and the half-tests are "
        "one question asked five ways -- what COULD these captured bytes be -- and "
        "splitting that question across files would scatter one argument. Stage 4's "
        "production resolver, which was the other half of this file, has already been "
        "extracted to Dxgi/SameFrameCamera along the seam between asking what the bytes "
        "could be and deciding which two of them describe the frame being drawn. This "
        "entry freezes what is left: the discovery scorer is evidence, not a growth "
        "area, and the next feature extracts a seam rather than adding to it",
    ),
    "ArchViz/DiligentViewport.cpp": (
        1068,
        "the single render-thread lifecycle and frame-order authority. Device and "
        "target control, support algorithms, scene storage/draw passes, and offscreen "
        "target ownership already live in separate translation units; splitting the "
        "ordered frame body would create a second description of pass ordering. This "
        "entry freezes its current size, so future work must extract rather than grow it. "
        "+3 for the storey section overlay (2026-08-24): its 48-line frame-loop body was "
        "extracted to DiligentViewportSupport.cpp::UpdateAndDrawStorySlices, leaving only "
        "the ordered call site, which is irreducible for anything that draws in the frame. "
        "-10 for the viewer's plan mode (2026-10-03): the projection toggle's body moved to "
        "ViewerPlanMode.cpp with the camera's start and navigation, three call sites left. "
        "+7 for the viewer screenshot (2026-10-31): its body is ViewerScreenshot.cpp; left "
        "here are the ordered call sites only -- which target the frame draws into, the "
        "legend in the HUD's slot, the unpresented frames, the input gate and teardown. "
        "-12 for RE51.D2 (2026-11-01): device creation moved to DiligentDeviceFactory and the "
        "native teardown to DiligentNativeInterop, leaving the D3D11 fallback call sites. "
        "-3 (2026-11-01): the cached IDXGISwapChain* is gone; the chain is fetched from the target. "
        "-3 (2026-11-01): the scene-bounds refresh moved to ViewerPlanMode.cpp::AdoptSceneBounds. "
        "-2 (2026-11-12): the analysis and obstruction channels are one ordered call, "
        "DiligentHudAnalysisView.cpp::UpdateAndDrawAnalysisOverlays. "
        "-2 (2026-11-17, #201): the preview, the analysis channels and the exploded diagram "
        "are one ordered call, DiligentHudAnalysisView.cpp::UpdateAndDrawModelOverlays",
    ),
    "Palette/ControlPalette.cpp": (
        626,
        "the palette shell - one concern; splitting it would cut the DG event "
        "routing in two (cpp-architecture-plan.md section 4 predicted ~1,100). "
        "Room has come from moving work to its own home each time, and the "
        "number here only ever goes DOWN: palette.json -> PalettePlacement, the "
        "scan -> CommandScan, the results-row click -> ResultsTable, (F3) the "
        "modeless-window callback -> PaletteRegistration.cpp, (F4) the "
        "command-list band -> CommandListPanel, the run composition -> "
        "Python/CommandLaunch, the server -> ServerBand, (PLAT-F13) Layout's "
        "band computation -> ControlPaletteLayout.cpp, and now the RUN STATE -> "
        "ControlPaletteRun.cpp, which the previous entry here named as the one "
        "owed next. That took the file from 890 to 659, and the action bar spent 16 "
        "of the 231 it freed, which is what an extraction is FOR. What remains is "
        "the DG event routing, the splitters and the command block, and CLAUDE.md "
        "names all of them as the shell's own. The GRASSHOPPER BAND then cost the "
        "shell three lines (a Create, an idle call, a routing branch), which is the "
        "irreducible price of any new band, and it paid for them by sending "
        "SavePlacement/RestorePlacement to PalettePlacement.cpp - the file that "
        "already owned the struct and the JSON, and their only caller. 677 -> 640. "
        "Nothing obvious is left to extract, so the next feature that needs a lot "
        "of lines needs a sub-object, not another shell file",
    ),
    "ArchViz/DiligentScene.cpp": (
        1172,
        "the scene's lifecycle file - shaders, pipeline states, settings. The "
        "class is already split over four TUs (DiligentSceneGeometry.cpp for the "
        "element map, DiligentSceneDraw.cpp for the passes, "
        "DiligentSceneGBuffer.cpp for the deferred prepass). This file is the "
        "PSO creation that Init owns, and the HDR scene-colour target added 233 "
        "lines of pipeline-state objects that are the same shape as the 360 "
        "lines of LDR ones above them. The natural next split is a "
        "DiligentScenePso.cpp carrying the HDR/resolve PSO creation out of Init; "
        "that is a mechanical extraction that does not change behaviour and "
        "should land when the next PSO family arrives rather than mid-feature.",
    ),
    "Palette/ControlPaletteRun.cpp": (
        320,
        "the run state, extracted from the shell. Still the shell (it defines "
        "ControlPalette methods) because CLAUDE.md assigns the run orchestration "
        "to the palette and the one Run/Cancel/Stopping button is the palette's "
        "own - see the header comment. One file so that everything about a run "
        "in flight reads in one place",
    ),
    "Palette/ControlPaletteLayout.cpp": (
        182,
        "the band layout, extracted from the shell. One top-to-bottom pass over "
        "the bands is exactly what a reader opens this file for, so it is not "
        "split further; a band that needs real logic gets its own sub-object "
        "instead, the way DescriptionPanel and ResultsTable did. The Grasshopper "
        "PAGE then needed one line here to take the whole pass over, and paid "
        "for it by sending the command combo's drawn-cell events to "
        "ControlPaletteUserItems.cpp - which is where routing belonged anyway; "
        "this file's own header had called them band geometry, and a press that "
        "CAUSES a reflow is not the same as being one",
    ),
}

# Every directory below Sources/AddOn is assigned explicitly. The empty key is the
# lifecycle root: it contains only entry-point, resource, version, and facade files.
# Nested directories inherit nothing by accident; adding one requires a deliberate
# tier entry and therefore shows up in the architecture-gate diff.
TIERS = ("lifecycle", "UI", "features", "services")
TIER_ASSIGNMENTS = {
    "": "lifecycle",
    "Annotation": "services",
    "ArchViz": "features",
    "ArchViz/Dxgi": "features",
    # Registry history lives under the ArchViz module; it is not compiled, but it
    # still needs an explicit assignment because the tier scan covers every folder.
    "ArchViz/task-history": "features",
    # TapiocaUI: the HUD component library both ImGui surfaces draw through. It sits
    # inside the ArchViz module, so its consumers there need no sideways exception,
    # and _check_tapiocaui_boundary keeps it free of everything else ArchViz holds.
    # A subfolder is declared when it gets its first file, never ahead of it.
    "ArchViz/TapiocaUI": "features",
    "ArchViz/TapiocaUI/Demo": "features",
    "ArchViz/TapiocaUI/Foundation": "features",
    "Diagnostics": "features",
    # The virtual editor's kernel: documents, gestures, snapping, typed numbers
    # and handles. Services tier for the same reason as SunStudy/: no DevKit, no
    # DG, no ImGui, and the in-view host, the panel host and every tool (path,
    # grading, roof, massing) are its clients, so it cannot live under any one.
    "Edit": "services",
    "Geometry": "services",
    # The Grasshopper worker's supervisor and transport: an external process
    # lifecycle owned on behalf of whatever UI eventually drives it, in the same
    # tier as Python/ for the same reason. It knows nothing about palettes and
    # nothing about documents.
    "Grasshopper": "services",
    "Metadata": "services",
    "NodeGraph": "services",
    # The node-graph data-tree layer: paths, lists, items and item metadata.
    # Same tier as its parent - it is pure value storage with no DevKit, no DG
    # and no document knowledge, and every other NodeGraph folder depends on
    # it rather than the other way round.
    "NodeGraph/Data": "services",
    "NativeCommands": "features",
    "Notify": "services",
    "Palette": "UI",
    "PlanOverlay": "features",
    # Project-wide environment read from the DevKit - today, which of a project's
    # two suns Archicad's 3D window actually shades with. Services tier and NOT
    # under ArchViz/ for the same reason SunStudy/ is not: the Diligent viewport
    # is one consumer and the node graph's camera capture is another, so a
    # features-tier home would put a shared answer behind one of its own clients.
    # Unlike SunStudy/ this one DOES touch the DevKit - it is a read of project
    # state, not a computation over a snapshot - which is ordinary for this tier
    # (Screenshot/ and Metadata/ do too).
    "ProjectEnv": "services",
    "Preview": "services",
    # rhino.compute's wire and worker: the SECOND Grasshopper backend, stateless
    # HTTP where Grasshopper/ is a stateful named pipe. Same tier as Grasshopper/
    # and for the same reason - it is an external process lifecycle owned on
    # behalf of whatever UI eventually drives it, and it knows nothing about
    # palettes and nothing about documents. The two backends are alternatives
    # behind one contract, so a different tier for one of them would be a lie
    # about their relationship.
    "RhinoCompute": "services",
    "Python": "services",
    "Screenshot": "services",
    "Server": "services",
    # The sun/shadow analysis core. Same tier and same reasoning as Geometry/,
    # which it is built on: pure computation over a snapshot, no DevKit, no DG,
    # no document knowledge. It is deliberately NOT under ArchViz/ - the Diligent
    # viewport is one consumer, the WebGL study page is another, and a headless
    # run is a third, so a features-tier home would put the engine behind one of
    # its own clients.
    "SunStudy": "services",
    # The GPU ray worker's host side: its wire, its supervisor and a CPU
    # reference backend. Pure computation and bookkeeping, no DevKit; the
    # platform transport and the hardware backend plug in behind interfaces.
    "RayWorker": "services",
}

# The private workspace keeps registry history beside the ArchViz sources. The
# public core intentionally exports no task history, so that optional directory
# must not become a false architecture failure there.
if not (ADDON_SRC / "ArchViz" / "task-history").is_dir():
    TIER_ASSIGNMENTS.pop("ArchViz/task-history", None)

ROOT_FILES = {
    "APIEnvir.h",
    "AddOnCommands.hpp",
    "AddOnMain.cpp",
    "AddOnVersion.hpp",
    "ResourceIds.hpp",
}

# These headers are the small lifecycle-owned foundation that every tier may use.
# They carry the SDK prelude, generated/resource IDs, product metadata, and the
# native facade; treating them as boundary headers avoids making every consumer
# depend on the lifecycle implementation itself.
FOUNDATION_HEADERS = ROOT_FILES - {"AddOnMain.cpp"}

LOCAL_INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"')

# Existing integration adapters cross a boundary to register or dispatch a domain.
# They are intentionally file-specific: a new sideways feature include must be
# added here with its reason, rather than silently weakening the tier rule.
BOUNDARY_INCLUDE_EXCEPTIONS = {
    # Read-only live-test adapter: copy explicit slab inputs through the production
    # reader, then call the same pure massing calculator as the UI. No renderer control.
    ("NativeCommands/TestCommands.cpp", "ArchViz/SlabSliceSource.hpp"),
    ("NativeCommands/TestCommands.cpp", "ArchViz/MassingSlices.hpp"),
    # The main-thread HUD owner opens the native Programme table after layout; widgets
    # queue immutable requests and never construct DG controls under the ImGui lock.
    # Bus/HUD RunCommand is the role-declaration adapter when no palette selection
    # changed: configure the scanned command's existing selection/camera stores
    # before launching Python. It owns no role storage or SDK command behavior.
    ("Python/CommandControlDispatch.cpp", "NativeCommands/SelectionSetStore.hpp"),
    ("Python/CommandControlDispatch.cpp", "NativeCommands/CameraSetStore.hpp"),
    # Moved with the drain out of OverlayControllerHud.cpp (#201); the viewer host shares it.
    ("ArchViz/OverlayHudFollow.cpp", "Palette/ProgrammeDialog.hpp"),
    # The main-thread bake facade asks one native DG modal for an immutable settings
    # value. UI construction/picker ownership stay in Palette, never in HUD layout.
    ("ArchViz/MassingBake.cpp", "Palette/MassingBakeDialog.hpp"),
    # One queued main-thread adapter shares project attribute resolution and the
    # native DG picker with both editor hosts. No SDK/UI calls occur in HUD layout;
    # duplicating either catalog or dialog in ArchViz would create a second model.
    ("ArchViz/VirtualEditorMaterialPicker.cpp", "NativeCommands/HardscapeMaterial.hpp"),
    ("ArchViz/VirtualEditorMaterialPicker.cpp", "Palette/HardscapeMaterialDialog.hpp"),
    # Strict native guard/finalization adapters share the bake facade's session token;
    # a second token store would allow stale worker writes after project close.
    ("NativeCommands/MassingBakeCommands.cpp", "ArchViz/MassingBake.hpp"),
    # The GPU-state discovery verbs (PLAT-RE153..RE155, 2026-09-13), extracted out
    # of ViewerSyncCommands.cpp when the auto-orbit verb pushed it past the size
    # cap. They inherit that file's recorded reasons unchanged: each verb is a thin
    # adapter over one ArchViz mechanism -- the build pin, the context hook, the
    # per-frame render state, the constant-buffer classifier, the camera orbit --
    # and restating any of those contracts on this side of the boundary would
    # create a second definition of it, which is worse than the sideways include.
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/ArchVizPanel.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/AutoOrbit.hpp"),
    # Stage 5's arming verb. The injected triangle draws into Archicad's own scene
    # target, so it gets an explicit switch rather than starting whenever the
    # diagnostic hooks are armed -- and that switch has to name the renderer.
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/Dxgi/ContextStateTracker.hpp"),
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/InjectionRenderer.hpp"),
    # Stage 5's numeric witness, read by Tapioca.ViewerInjectionOracle. Same
    # reason as the renderer beside it: the per-Present rows are produced on
    # Archicad's render thread and this verb only copies them out. Restating the
    # row shape on this side of the boundary would create a second definition of
    # it, which is worse than the sideways include.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/InjectionOracle.hpp"),
    # PASS_PROVENANCE rows are produced in fixed storage on the render thread;
    # its native command only copies those rows out for the diagnostic UI.
    ("NativeCommands/ViewerPassProvenanceCommands.cpp", "ArchViz/Dxgi/PassProvenance.hpp"),
    # The independent scene/camera rows share that command and the same bounded
    # render-thread-to-main-thread copy boundary; duplicating their shape here
    # would create a second definition of the measurement contract.
    ("NativeCommands/ViewerPassProvenanceCommands.cpp", "ArchViz/Dxgi/SceneCameraPairing.hpp"),
    # The image-transfer trace's events/captures share the same command and the
    # same bounded render-thread-to-main-thread copy boundary as the two rows
    # above; duplicating their shape here would create a second definition of
    # the measurement contract.
    ("NativeCommands/ViewerPassProvenanceCommands.cpp", "ArchViz/Dxgi/ImageTransferTrace.hpp"),
    # The Present profile is read by the same verb at the same drained boundary:
    # swap-chain facts and Present flag counts gathered on the Present thread
    # and only copied out here. Same reason as the three rows above.
    ("NativeCommands/ViewerPassProvenanceCommands.cpp", "ArchViz/Dxgi/PresentProfile.hpp"),
    # The camera agreement counters, read by the same verb at the same drained
    # boundary, for the same reason as the rows above.
    ("NativeCommands/ViewerPassProvenanceCommands.cpp", "ArchViz/Dxgi/CameraAgreement.hpp"),
    # Its response object, split out of that verb when Stage 74's pose table and
    # raw windows pushed the file past the size cap. Same boundary, same reason.
    ("NativeCommands/ViewerCameraAgreementOutput.cpp", "ArchViz/Dxgi/CameraAgreement.hpp"),
    # Stage 75's presented-content rows and kept frames: the same verb, the same
    # drained boundary, the same reason; the response object has its own file
    # for the size cap, as the camera agreement's does.
    ("NativeCommands/ViewerPassProvenanceCommands.cpp", "ArchViz/Dxgi/PresentedContent.hpp"),
    ("NativeCommands/ViewerPresentedContentOutput.cpp", "ArchViz/Dxgi/PresentedContent.hpp"),
    # The camera-independent draw record (2026-09-27): built in fixed storage on
    # Archicad's render thread, read back at Present, and only copied out here.
    # The hook's installed flag and the extracted model's bounds ride along so
    # the diagnostic can project known model points through every recorded
    # matrix; restating either here would be a second definition of it.
    ("NativeCommands/ViewerDrawRecorderCommands.cpp", "ArchViz/Dxgi/DrawRecorder.hpp"),
    ("NativeCommands/ViewerDrawRecorderCommands.cpp", "ArchViz/Dxgi/ContextHook.hpp"),
    ("NativeCommands/ViewerDrawRecorderCommands.cpp", "ArchViz/Dxgi/HostOccluders.hpp"),
    # The floor-plan frame record (2026-09-28): its session hooks the plan canvas
    # and Archicad's Present on the main thread and writes its raw record from a
    # worker; this verb only starts, stops and reports it. Restating its status on
    # this side of the boundary would be a second definition of it.
    ("NativeCommands/PlanFrameRecordCommands.cpp", "ArchViz/PlanFrameSession.hpp"),
    # The same record reads ACAPI's model-to-pixel map exactly as the earlier plan
    # overlay measured it: tear-checked, sheared and mirrored maps refused. A second
    # implementation of that fit would be a second definition of the measurement
    # the two plan paths are compared by.
    ("ArchViz/PlanFrameSession.cpp", "PlanOverlay/PlanTransformMath.hpp"),
    # The plan overlay's read at its Present is the record's read, measured there
    # to p95 0.50 px (finding 14): the same four samples, the same fit. Its own
    # copy of the fit would be a transform nobody has measured.
    ("ArchViz/PlanViewTransform.cpp", "PlanOverlay/PlanTransformMath.hpp"),
    # The camera census, read by Tapioca.ViewerCameraCensus. Same reason again:
    # the groups are built on Archicad's render thread and this verb only copies
    # them out. A second definition of the group shape on this side of the
    # boundary is worse than the sideways include.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/CameraCensus.hpp"),
    # The recognizer half of the census -- which measured group is the camera,
    # and the logical fingerprint that finds it again after Archicad rebuilds
    # its render target and depth views. Same reason as the census beside it:
    # `Selection`, `Fingerprint` and `Eligibility` are decided on the render
    # thread and this verb only copies them out, and a second definition of the
    # fingerprint on this side of the boundary is exactly the kind of drift that
    # let run forty-five report a selected camera the injection could not find.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/CameraRecognizer.hpp"),
    # The three-probe diagnostic, read by the same verb. Same reason as the
    # renderer and the census beside it: the probe counters are produced on
    # Archicad's render thread and this verb only copies them out.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/InjectionProbes.hpp"),
    # Stage 6's depth module, read by the same verbs: which buffer an injected
    # draw tests against is a property of the mechanism, and restating it here
    # would be a second definition of it.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/InjectionDepth.hpp"),
    # The ghost mesh, armed and reported by Tapioca.ViewerInjectTriangle. Same
    # reason as the depth module beside it: the mesh is built and uploaded on
    # Archicad's render thread and this verb only flips its switches and copies
    # its counters out. Restating the counter shape here would be a second
    # definition of it.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/GhostMesh.hpp"),
    # The depth-checkpoint diagnostic, armed and read by the same verb. Same
    # reason as the rest of this block: the checkpoints are captured on
    # Archicad's render thread and this verb only flips the switch and copies the
    # table out.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/DepthCheckpoints.hpp"),
    # The host occluder, read by the same verb. Same reason again: the building's
    # opaque depth is rendered on Archicad's render thread and this verb only
    # copies the counters out -- and whether a host snapshot exists at all is the
    # one number that says whether host occlusion was tested.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/HostOccluders.hpp"),
    # The two host overlay kinds -- edges and scalar-coloured surfaces over
    # Archicad's OWN extracted building. Same narrow boundary as HostOccluders
    # above: the verb toggles them and reports their counters, nothing more.
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/HostOverlay.hpp"),
    # The extraction worker and the occluder it feeds, reached by the verb that
    # exists precisely so host extraction does NOT share a lifecycle with camera
    # synchronisation (run fifty-four).
    ("NativeCommands/HostGeometryCommands.cpp", "ArchViz/Dxgi/HostOccluders.hpp"),
    ("NativeCommands/HostGeometryCommands.cpp", "ArchViz/ExtractionThread.hpp"),
    # The overlay runtime, driven by Tapioca.OverlayRuntime -- the product path
    # the menu uses, reachable from a command so a regression run can exercise
    # hide/show and read the health record without clicking a menu.
    ("NativeCommands/HostGeometryCommands.cpp", "ArchViz/InjectedOverlayRuntime.hpp"),
    ("NativeCommands/HostGeometryCommands.cpp", "ArchViz/OverlayController.hpp"),
    # Tapioca.Overlay3D and Tapioca.Overlay2D (2026-09-28): the two overlay intents
    # the menu items toggle, as verbs. They set the controller's intent and read
    # each session's own status; restating either here would be a second place
    # that decides whether an overlay is on.
    ("NativeCommands/OverlayCommands.cpp", "ArchViz/OverlayController.hpp"),
    ("NativeCommands/OverlayCommands.cpp", "ArchViz/InjectedOverlayRuntime.hpp"),
    ("NativeCommands/OverlayCommands.cpp", "ArchViz/PlanOverlayRuntime.hpp"),
    # Tapioca.OverlayStorySlices and Tapioca.OverlayAnnotations switch the add-on's
    # own overlay layers; each module owns its layer and its timer, and the verb is
    # only the switch.
    ("NativeCommands/OverlayCommands.cpp", "ArchViz/StorySliceOverlay.hpp"),
    ("NativeCommands/OverlayCommands.cpp", "ArchViz/OverlayAnnotations.hpp"),
    # Tapioca.SetOverlayLayer and its two siblings: the caller's own content on both
    # overlays. The verbs fill the one store both overlays read -- a second store on
    # this side would be a second answer to "what is on the overlay" -- and hand the
    # 3D overlay its prepared copy through the controller.
    ("NativeCommands/OverlayLayerCommands.cpp", "ArchViz/OverlayLayers.hpp"),
    ("NativeCommands/OverlayLayerCommands.cpp", "ArchViz/OverlayController.hpp"),
    # The source of a bake and the study's additional casters is exactly the
    # reviewed Vision preview. These adapters consume its immutable geometry.
    ("NativeCommands/VilniusContextCommands.cpp", "ArchViz/VilniusContext.hpp"),
    ("NativeCommands/VilniusContextBake.cpp", "ArchViz/VilniusContext.hpp"),
    ("NativeCommands/VilniusContextStudy.hpp", "ArchViz/VilniusContext.hpp"),
    # The terrain planner publishes the same owning Vision snapshot as city geometry.
    ("NativeCommands/VilniusTerrainCommands.cpp", "ArchViz/VilniusContext.hpp"),
    # Seeded surface takeoff publishes its verified fragments/table through one
    # main-thread adapter. It cannot reach camera, DXGI or renderer internals.
    ("NativeCommands/SurfaceTakeoffCommands.cpp", "ArchViz/SurfaceTakeoffOverlay.hpp"),
    # Bounded main-thread cheap criteria fields; the pure evaluator/UI never use SDK calls.
    ("NativeCommands/SurfaceCriteriaMetadata.cpp", "Metadata/MetadataExtractor.hpp"),
    # RoofSlopeEditor is a read-only boundary adapter: immutable slab input to the
    # native virtual editor, the shared HUD lock and its owned overlay layer. No
    # modelling, camera, rendering or native element writes live in the command.
    ("NativeCommands/RoofSlopeCommands.cpp", "ArchViz/RoofSlope.hpp"),
    ("NativeCommands/RoofSlopeCommands.cpp", "ArchViz/OverlayGuestText.hpp"),
    ("NativeCommands/RoofSlopeCommands.cpp", "ArchViz/OverlayHud.hpp"),
    ("NativeCommands/RoofSlopeCommands.cpp", "ArchViz/OverlayController.hpp"),
    ("NativeCommands/RoofSlopeCommands.cpp", "ArchViz/OverlayInput.hpp"),
    ("NativeCommands/RoofSlopeCommands.cpp", "ArchViz/SlabSliceSource.hpp"),
    # VirtualEditor and EditorState are the same kind of read-only boundary adapter:
    # seed geometry and snap context into the virtual editor, the shared HUD lock and
    # its owned overlay layer, and a report of the session. No modelling, camera,
    # rendering or native element writes live in the commands.
    ("NativeCommands/VirtualEditorCommands.cpp", "ArchViz/EditLayers.hpp"),
    ("NativeCommands/VirtualEditorCommands.cpp", "ArchViz/HudVirtualEditor.hpp"),
    ("NativeCommands/VirtualEditorCommands.cpp", "ArchViz/OverlayController.hpp"),
    ("NativeCommands/VirtualEditorCommands.cpp", "ArchViz/OverlayGuestText.hpp"),
    ("NativeCommands/VirtualEditorCommands.cpp", "ArchViz/OverlayHud.hpp"),
    ("NativeCommands/VirtualEditorCommands.cpp", "ArchViz/OverlayInput.hpp"),
    ("NativeCommands/VirtualEditorCommands.cpp", "ArchViz/SurfaceSwitch.hpp"),
    # The same editor boundary's request-shaped native Mesh capture and status,
    # kept outside command registration. No camera, renderer or model writes.
    ("NativeCommands/VirtualEditorTerrain.cpp", "ArchViz/HudVirtualEditor.hpp"),
    ("NativeCommands/VirtualEditorTerrain.cpp", "ArchViz/HudVirtualEditorTerrain.hpp"),
    # And its read of the Archicad selection's drafting into the open session (lines,
    # polylines, arcs, fills): element reads only, no model or selection writes.
    ("NativeCommands/VirtualEditorImport.cpp", "ArchViz/HudVirtualEditor.hpp"),
    # The layer verbs' parameters, read into the same store the verbs fill: split out
    # of OverlayLayerCommands.cpp so the vocabulary can grow apart from the verbs.
    ("NativeCommands/OverlayLayerReading.cpp", "ArchViz/OverlayLayers.hpp"),
    # A font a verb names is resolved as the verb reads it, so a caller hears at once
    # that a family is not installed; the layers carry the file (OverlayFonts.hpp).
    ("NativeCommands/OverlayLayerReading.cpp", "ArchViz/OverlayFonts.hpp"),
    # Tapioca.OverlayHudEvents and Tapioca.OverlayHud (2026-09-30): what the user does on
    # the HUD, for Python. The events verb reads the one ring the HUD engines push to -- a
    # second queue here would be a second answer to "what did the user press" -- and the
    # state verb asks the controller, which owns both views' HUDs.
    ("NativeCommands/OverlayHudCommands.cpp", "ArchViz/OverlayHudEvents.hpp"),
    ("NativeCommands/OverlayHudCommands.cpp", "ArchViz/OverlayController.hpp"),
    # The metadata verbs (2026-10-03): a script's write is shown by the HUDs' Selection pages
    # and building sections, which read the project only when told -- the one entry point
    # that tells them, deferred past the verb's undo scope.
    ("NativeCommands/MetadataCommands.cpp", "ArchViz/SelectionMetadata.hpp"),
    # The massing slabs' floor slices read each slab's polygon through the one walk of
    # a polygon memo. Its indexing -- 1-based coords, the closing repeat, the arc
    # lookup by begIndex -- must not exist twice, and it lives with the element reads.
    ("ArchViz/SlabSliceSource.cpp", "NativeCommands/CommandUtils.hpp"),
    # Its three ACAPI reads fail in the add-on's one vocabulary for a failed call;
    # CLAUDE.md forbids reporting a bare GSErrCode.
    ("ArchViz/SlabSliceSource.cpp", "Diagnostics/ApiError.hpp"),
    # The analysis point's path reads the selected Polyline's polygon through the
    # same one walk (polyline mode: an open polyline repeats no node), and says a
    # failed read in the add-on's vocabulary -- the main-thread half of a HUD read.
    ("ArchViz/AnalysisPathSource.cpp", "NativeCommands/CommandUtils.hpp"),
    ("ArchViz/AnalysisPathSource.cpp", "Diagnostics/ApiError.hpp"),
    # Planting zones (#278) read the selected closed Polylines' and Fills' polygons
    # through the same one walk, holes included, and say a failed read the same
    # way -- the main-thread half of the Planting tab's zone import.
    ("ArchViz/PlantingZoneSource.cpp", "NativeCommands/CommandUtils.hpp"),
    ("ArchViz/PlantingZoneSource.cpp", "Diagnostics/ApiError.hpp"),
    # The viewpoint's Bake button makes its area a Fill through the one fill polygon
    # build (closing repeat, winding) that Tapioca.CreateFills and the massing bake share.
    ("ArchViz/ViewpointBake.cpp", "NativeCommands/DraftingFillCommands.hpp"),
    ("ArchViz/ViewpointBake.cpp", "Diagnostics/ApiError.hpp"),
    # Massing's main-thread database adapter describes ACAPI failures in the HUD;
    # the pure Define widgets/model include neither Diagnostics nor the DevKit.
    ("ArchViz/MassingModel.cpp", "Diagnostics/ApiError.hpp"),
    # The model watch's element stamp walk (#97) reports a failed element listing
    # in the add-on's one vocabulary, as Notify/ModelDiff does for the generator.
    ("ArchViz/ModelStampWalk.cpp", "Diagnostics/ApiError.hpp"),
    # The follower's signature logs the study result key's cost in the viewer's
    # one log, as the driver it was moved out of does (#97).
    ("NativeCommands/SunStudyFollowerSignature.cpp", "ArchViz/ArchVizLog.hpp"),
    # The extraction worker, started by Tapioca.RequestHostGeometry. The verb
    # exists precisely so host extraction does NOT share a lifecycle with camera
    # synchronisation -- opening the Diligent overlay to force one tore down the
    # census and dropped the camera fingerprint (run fifty-four).
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/ExtractionThread.hpp"),
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/InjectionCamera.hpp"),
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/ContextStateTracker.hpp"),
    ("NativeCommands/ViewerInjectionCommands.cpp", "ArchViz/Dxgi/RenderStateCapture.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/Dxgi/ContextHook.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/Dxgi/DeviceIdentity.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/Dxgi/PresentHook.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/Dxgi/RenderStateCapture.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/Dxgi/ViewMatrixCandidates.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/PatchProfile.hpp"),
    ("NativeCommands/ViewerGpuStateCommands.cpp", "ArchViz/ViewportOverlayWindow.hpp"),
    # The orbit is armed by a verb and stopped by `CameraSyncReset`'s teardown, so
    # the camera-sync file names it too.
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/AutoOrbit.hpp"),
    # Stage 4's pairing counters are read by `CameraSyncModeState`, which is the
    # one verb that reports the whole discovery path's health. Same reason as its
    # neighbours: the command is a thin adapter over one ArchViz mechanism, and
    # restating the PairingStats contract on this side would create a second
    # definition of it.
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/SameFrameCamera.hpp"),
    # `CameraSyncModeState` reports what the last verified Archicad scene draw
    # consumed -- the binding state stage 5 will inject with. Same adapter, same
    # reason: restating the SceneDrawState contract here would be a second
    # definition of it.
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/ContextStateTracker.hpp"),
    # The sun study's DISPLAY verb, extracted out of SunStudyCommands.cpp
    # (2026-09-15) when it pushed that file past the size cap. Same reason as its
    # neighbours: the atlas and its per-element side buffers are GEOMETRY, and
    # geometry has always reached the renderer through SceneCmdQueue rather than
    # through a command's return value -- so the one verb that starts that
    # journey has to name the queue and the payload it carries. Restating
    # SunStudyAtlasUpload on this side of the boundary would create a second
    # definition of the payload contract, which is worse than the sideways
    # include. Exactly one translation unit in the domain crosses; the other five
    # sun study verbs stay renderer-free.
    # Tapioca.SunStudyOverlayState reads what the RENDER THREAD did with the
    # study -- the acknowledgement a SceneCmdQueue push cannot give, because the
    # hand-over is one-way by design. It must name the viewport to read its stats
    # snapshot, and restating that snapshot on this side would be a second
    # definition of it. Same file, same domain, same reason as the pair below.
    # The live follower driver. It is an internal COMMAND CLIENT -- it drives
    # StartSunStudy/AdvanceSunStudy/ShowSunStudy through ExecuteNativeCommand and
    # implements no analysis of its own -- but it has to know two renderer-side
    # facts to schedule at all: whether an extraction is in flight (so it does
    # not ask for a snapshot rebuild on top of one) and whether Archicad reported
    # a genuine element change (because MeshStore is republished only by
    # BuildSnapshot, so nothing else can tell it the model moved). Restating
    # either on this side would be a second change detector.
    ("NativeCommands/SunStudyFollowerDriver.cpp", "ArchViz/ExtractionThread.hpp"),
    ("NativeCommands/SunStudyFollowerDriver.cpp", "ArchViz/ModelWatch.hpp"),
    # Read the existing atomic navigation signal to defer expensive host capture;
    # the driver neither installs hooks nor controls camera synchronization.
    ("NativeCommands/SunStudyFollowerDriver.cpp", "ArchViz/CameraWake.hpp"),
    ("NativeCommands/SunStudyFollowerDriver.cpp", "ArchViz/ArchVizLog.hpp"),
    # Display preparation is pure worker work; these adapters own only enqueue
    # and viewer-lifetime acknowledgement, not GPU/device or analysis policy.
    ("NativeCommands/SunStudyFollowerDriver.cpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/SunStudyFollowerDriver.cpp", "ArchViz/SceneCmdQueue.hpp"),
    # The exposed-surface picker records bounded diagnostics in the existing host
    # log (one start/finish line, never per mouse move). It controls no renderer;
    # its capture epoch comes directly from Geometry/MeshStore, not ModelWatch.
    ("NativeCommands/SurfaceInspectorCommands.cpp", "ArchViz/ArchVizLog.hpp"),
    ("NativeCommands/SunStudyDisplayPreparation.hpp", "ArchViz/SunStudyDisplayAssembler.hpp"),
    ("NativeCommands/SunStudyDisplayPreparation.cpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/SunStudyDisplayPreparation.cpp", "ArchViz/SceneCmdQueue.hpp"),
    ("NativeCommands/SunStudyDisplayPreparation.cpp", "ArchViz/ScenePacketTrace.hpp"),
    # Viewer teardown owns the follower timer's lifetime; disarm immediately on
    # close rather than letting a fast reopen keep the previous session armed.
    ("ArchViz/ArchVizPanel.cpp", "NativeCommands/SunStudyFollowerDriver.hpp"),
    # The HUD's "Run sun study" hands a plain-value request to the runner that
    # owns the command sequence; the header carries no DevKit or command types.
    ("ArchViz/DiligentHudSunRun.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # The finished period's view (#152) is the run panel's sibling, split out for
    # the size cap: it asks the same runner, by plain value, to present another
    # quantity/month or trace the hovered point, and draws what comes back.
    ("ArchViz/DiligentHudSunPeriod.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # The Planting tab (#278) is the run panel's sibling for planting layers: it
    # hands the same runner a plain-value request per height (receptor fields
    # included) and reads its plain-value status to advance its queue.
    ("ArchViz/DiligentHudPlanting.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # Its Scheme sub-tab reads a kept layer's samples from the same runner by
    # plain value (ReadPlantingSite) to place plants on them; it submits nothing.
    ("ArchViz/DiligentHudPlantingScheme.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # Its zones (#278) read the same layer samples by plain value to give each
    # drawn zone an area table row; the zone outlines come from the selection.
    ("ArchViz/DiligentHudPlantingZones.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # Its Climate section (#278 Stage 5) asks the runner for a weather-weighted
    # run on a kept layer and reads its plain-value monthly figures; the host's
    # sun is read on the main thread by the runner, not by the HUD.
    ("ArchViz/DiligentHudPlantingClimate.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # Its Create Columns button (#278) hands the placed plants to the column
    # writer as plain values (x, y, base, height) and reads its plain-value
    # status; the write runs on the main thread through the command dispatcher.
    ("ArchViz/DiligentHudPlantingScheme.cpp", "NativeCommands/PlantingColumns.hpp"),
    # That writer logs one line per create to the existing host log.
    ("NativeCommands/PlantingColumns.cpp", "ArchViz/ArchVizLog.hpp"),
    # Seasonal small multiples are the same panel's read-only plain-value adapter.
    ("ArchViz/DiligentHudSunSeasons.cpp", "NativeCommands/SunStudySeasonal.hpp"),
    # The sun path preview (#152) asks the same runner, by plain value, for
    # Archicad's sun positions it captured on the main thread, and draws them.
    ("ArchViz/DiligentHudSunPath.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # The draggable sun's pure pick/snap reads the same plain-value lattice
    # (SunPathGridPoint) the runner captured; no DevKit or command types.
    ("ArchViz/SunPathPick.hpp", "NativeCommands/SunStudyHudRunner.hpp"),
    # The runner writes one line per run to the existing host log: the requested
    # and resolved sun backend (#54). It controls no renderer.
    ("NativeCommands/SunStudyHudRunner.cpp", "ArchViz/ArchVizLog.hpp"),
    # The viewer palette's status bar (#96) reads the runner's and the follower's
    # plain-value status (Current/State) to show study progress and freshness.
    # Read-only: it submits, cancels and arms nothing.
    ("ArchViz/ViewerStatusSources.cpp", "NativeCommands/SunStudyHudRunner.hpp"),
    ("ArchViz/ViewerStatusSources.cpp", "NativeCommands/SunStudyFollowerDriver.hpp"),
    ("NativeCommands/SunStudyDisplayCommands.cpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/SunStudyDisplayCommands.cpp", "ArchViz/SceneCmdQueue.hpp"),
    ("NativeCommands/SunStudyDisplayCommands.cpp", "ArchViz/SunStudyOverlay.hpp"),
    # Visibility is another scalar atlas producer on the existing SunStudy
    # display channel. This command adapter only assembles/enqueues the owned
    # packet and reports whether the viewer exists; analysis remains Diligent-free.
    ("NativeCommands/VisibilityStudyCommands.cpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/VisibilityStudyCommands.cpp", "ArchViz/SceneCmdQueue.hpp"),
    ("NativeCommands/VisibilityStudyCommands.cpp", "ArchViz/VisibilityStudyDisplay.hpp"),
    ("NativeCommands/VisibilityStudyCommands.cpp", "ArchViz/VisibilityStudyCapture.hpp"),
    # Viewpoint configuration is an immutable worker/render settings hand-over,
    # not a renderer dependency in the visibility arithmetic.
    ("NativeCommands/VisibilityStudyCommands.cpp", "ArchViz/ViewpointStudyController.hpp"),
    # Pipeline instrumentation must share the renderer packet byte accounting
    # and log sink, not copy them into the command/analysis engines. These narrow
    # adapters observe owned packets only; no device, UI, or SDK calls are added.
    ("NativeCommands/SnapshotCommands.cpp", "ArchViz/ScenePacketTrace.hpp"),
    ("NativeCommands/SunStudyDisplayCommands.cpp", "ArchViz/ScenePacketTrace.hpp"),
    ("NativeCommands/SunStudyPreparation.cpp", "ArchViz/ArchVizLog.hpp"),
    # The automatic preparation adapter selects a renderer-owned compute backend
    # through ITraversal; the shared SunStudy engine still knows no device API.
    ("NativeCommands/SunStudyPreparation.cpp", "ArchViz/SunStudyGpuTraversal.hpp"),
    ("NativeCommands/ArchVizCommands.cpp", "ArchViz/ArchVizPanel.hpp"),
    ("NativeCommands/ArchVizCommands.cpp", "ArchViz/DiligentFxLink.hpp"),
    ("NativeCommands/ArchVizCommands.cpp", "ArchViz/DiligentProbe.hpp"),
    ("NativeCommands/ArchVizCommands.cpp", "ArchViz/DiligentViewport.hpp"),
    # Extracted OUT of ArchVizCommands.cpp (2026-08-24) when that file reached the
    # size cap, and inherits its neighbour's reason unchanged: the capture command
    # decodes its parameters straight into the viewport's own CameraStart and
    # CaptureOverlays structs, so it must name them. Restating those two structs on
    # this side of the boundary would create a second definition of the capture
    # contract, which is worse than the sideways include.
    ("NativeCommands/ArchVizCaptureParams.hpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/ArchVizCaptureParams.cpp", "ArchViz/DiligentViewport.hpp"),
    # Extracted OUT of ArchVizCommands.cpp a second time (2026-09-06), when the
    # batch capture pushed that file back over the cap. Same reason as its
    # neighbours above, unchanged: these four verbs drive the viewport's capture
    # lifecycle directly - StartCaptureBatch takes the viewport's own CaptureFrame
    # and CaptureOverlays - and restating those structs on this side would create a
    # second definition of the capture contract, which is worse than the sideways
    # include.
    ("NativeCommands/ArchVizCaptureCommands.cpp", "ArchViz/DiligentViewport.hpp"),
    # The renderer half of the NODE GRAPH's capture seam (2026-09-06). The
    # interface it implements, NodeGraph/CaptureService.hpp, is services-tier and
    # therefore may not name DiligentViewport at all - which is the whole reason
    # the seam exists - so exactly one translation unit has to know both sides.
    # That is the same arrangement NodeGraph/ArchicadHostImpl.cpp has for ACAPI,
    # and the alternative is a graph runtime that includes the renderer.
    ("NativeCommands/GraphCaptureService.cpp", "ArchViz/DiligentViewport.hpp"),
    # The main-thread gate diagnostic (2026-09-06). It reports the gate's
    # dispatch health BESIDE the extraction's own progress, because "the
    # main-thread gate stopped dispatching" is a sentence the extraction emits -
    # the two have to be legible in one reading or the person debugging is
    # correlating two logs by hand at the moment they can least afford to.
    # The GPU-state camera-sync diagnostic (PLAT-RE153..RE155, 2026-09-13).
    # CameraSyncModeState already reports the present hook, the marker and the
    # compositor from this file, and these four are the same report continued:
    # the context hook's counters, the captured GPU viewport, the best matrix
    # candidate's pixel error and the patch profile that decides whether any of
    # it installed. Splitting them across two commands would ask the person
    # debugging to correlate two answers by hand at the moment the interesting
    # fact is that ONE of them refused - most often the patch profile, whose
    # refusal is the designed behaviour on an unpinned build and is the first
    # thing to read when nothing is happening. PatchProfile.hpp in particular is
    # a pure value-and-verdict header: it names no renderer type and exists so
    # the refusal can be reported without the command knowing what a vtable is.
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/ContextHook.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/DeviceIdentity.hpp"),
    # Same diagnostic again (2026-09-13). The render-stack question -- is the 3D
    # canvas an OpenGL window? -- is answered from the window the overlay is
    # covering, and only the overlay knows which window that is. The alternative
    # is for the caller to pass an HWND it would have to get from a second
    # command, which puts the two halves of one answer in two round trips and
    # lets them disagree about which window was meant.
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/ViewportOverlayWindow.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/RenderStateCapture.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/ViewMatrixCandidates.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/PatchProfile.hpp"),
    ("NativeCommands/GateDiagnosticCommands.cpp", "ArchViz/ExtractionThread.hpp"),
    # Same diagnostic, same reason (2026-09-06): one stuck `running_` flag refuses
    # the 3D viewer, the 3D overlay AND a headless capture, so reporting the
    # viewport's state beside the gate's is what collapses three unrelated-looking
    # faults back into the one fact. ResetDiligentPipeline stops both for the same
    # reason - a user should not have to restart Archicad to clear it.
    ("NativeCommands/GateDiagnosticCommands.cpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/ArchVizCommands.cpp", "ArchViz/SelectionBridge.hpp"),
    ("NativeCommands/ArchVizCommands.cpp", "ArchViz/ViewportOverlayWindow.hpp"),
    ("NativeCommands/CommandBase.hpp", "Diagnostics/ApiError.hpp"),
    ("NativeCommands/CommandUtils.cpp", "Diagnostics/ApiError.hpp"),
    # The same ApiError adapter every command-side file here already has: a
    # failed ACAPI call is reported in one vocabulary across the add-on, and a
    # second definition of that vocabulary is the thing this rule exists to stop.
    ("NativeCommands/DraftingDatabaseTarget.cpp", "Diagnostics/ApiError.hpp"),
    ("NativeCommands/PlanGeometryCommands.cpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/PlanOverlayCommands.cpp", "Diagnostics/ApiError.hpp"),
    ("NativeCommands/PlanOverlayCommands.cpp", "PlanOverlay/OverlayWindow.hpp"),
    ("NativeCommands/PlanTrackCommands.cpp", "Diagnostics/ApiError.hpp"),
    ("NativeCommands/PlanTrackCommands.cpp", "PlanOverlay/OverlayWindow.hpp"),
    # Narrow bus adapter: parsing and render-queue publication remain owned by
    # ArchViz rather than moving into the native command registry.
    ("NativeCommands/PointCloudCommands.cpp", "ArchViz/PointCloudLoader.hpp"),
    ("Notify/BackgroundArm.cpp", "Diagnostics/ApiError.hpp"),
    ("Notify/ChangeTracker.cpp", "Diagnostics/ApiError.hpp"),
    ("Notify/ModelDiff.cpp", "Diagnostics/ApiError.hpp"),
    ("Python/ApiCommandCatalog.cpp", "NativeCommands/CommandSchemas.hpp"),
    ("Python/ApiCommandCatalog.cpp", "NativeCommands/SchemaValidator.hpp"),
    ("Python/ApiDispatcher.cpp", "Diagnostics/ApiError.hpp"),
    ("Python/ApiDispatcher.cpp", "NativeCommands/CommandSchemas.hpp"),
    ("Python/ApiDispatcher.cpp", "NativeCommands/SchemaValidator.hpp"),
    ("Python/ApiDispatcher.cpp", "Palette/ControlPalette.hpp"),
    ("Python/CommandRunner.cpp", "Diagnostics/ApiError.hpp"),
    # Moved out of ExtractionThread.cpp (2026-11-22, #14) with the observer arming, which reports
    # the install error: CLAUDE.md forbids a bare GSErrCode.
    ("ArchViz/ExtractionLiveLoop.cpp", "Diagnostics/ApiError.hpp"),
    # Extracted OUT of ExtractionThread.cpp (2026-08-24) and inherits its reason
    # unchanged: it makes one ACAPI call, and CLAUDE.md forbids reporting a bare
    # GSErrCode. Decoding it is the whole purpose of the include.
    ("ArchViz/ExtractionStorySlices.cpp", "Diagnostics/ApiError.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/ArchVizPanel.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/CameraSyncMode.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/CameraWake.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/DiligentViewport.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/HookMarker.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/HostComposite.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/Dxgi/PresentHook.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/ExperimentGuard.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/ModelWatch.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/NavLog.hpp"),
    ("NativeCommands/ViewerSyncCommands.cpp", "ArchViz/SelectionBridge.hpp"),
}

EVPPY_FORBIDDEN_INCLUDES = {
    "APIEnvir.h",
    "ACAPinc.h",
    "DGModule.hpp",
}


def _staged_paths() -> list[str]:
    result = subprocess.run(
        ["git", "diff", "--cached", "--name-only", "--diff-filter=ACMRTUXB"],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        check=True,
    )
    return [line for line in result.stdout.splitlines() if line]


def _cpp_files(paths: list[str]) -> list[str]:
    selected: list[str] = []
    for value in paths:
        path = Path(value)
        if path.is_absolute():
            try:
                path = path.resolve().relative_to(REPO_ROOT)
            except ValueError:
                continue
        path = Path(*path.parts)
        if path.suffix.lower() not in CPP_EXTENSIONS:
            continue
        if any(part in EXCLUDED_PARTS for part in path.parts):
            continue
        if (REPO_ROOT / path).is_file():
            selected.append(path.as_posix())
    return sorted(set(selected))


def _clang_format_executable() -> str | None:
    """Find clang-format on PATH, else in this Python environment.

    `pip install -r dev-requirements.txt` brings the clang-format wheel, which
    drops its binary in a Scripts/bin directory that is usually NOT on PATH.
    Resolving the wheel too is what makes the documented one-line setup enough
    on a fresh machine; without it the check silently skips everywhere.
    """
    found = shutil.which("clang-format")
    if found is not None:
        return found
    try:
        import clang_format
    except ImportError:
        return None
    try:
        executable = clang_format.get_executable("clang-format")
    except Exception:
        return None
    return str(executable) if Path(executable).is_file() else None


def _check_format(paths: list[str], fix: bool) -> int:
    files = _cpp_files(paths)
    if not files:
        print("No touched C/C++ files to check.")
        return 0

    clang_format = _clang_format_executable()
    if clang_format is None:
        print("WARNING: clang-format was not found; C/C++ style check skipped.")
        print("         Install it with `pip install -r dev-requirements.txt`.")
        return 0

    if fix:
        print(f"Formatting {len(files)} C/C++ file(s) in place.")
        command = [clang_format, "--style=file", "-i", *files]
        return subprocess.run(command, cwd=REPO_ROOT, check=False).returncode

    print(f"Checking clang-format for {len(files)} touched C/C++ file(s).")
    command = [clang_format, "--style=file", "--dry-run", "-Werror", *files]
    status = subprocess.run(command, cwd=REPO_ROOT, check=False).returncode
    if status != 0:
        print(
            "\nThese files are not in the repository C++ style. Format the files "
            "THIS commit touches and nothing else:\n"
            "  python tools/quality/check_cpp.py --style-only --fix <file> ...\n"
            "Legacy files stay unconverted on purpose; never mass-format to get "
            "a commit through."
        )
    return status


def _report_format(fix: bool) -> int:
    """Count tree-wide non-conforming files. Informational: always exits 0.

    A blocking whole-tree gate on a partly converted tree fails every commit,
    gets bypassed once, and is then bypassed forever. The blocking check is
    per-file (_check_format); this is the progress number for a cleanup session.
    """
    clang_format = _clang_format_executable()
    if clang_format is None:
        print("WARNING: clang-format was not found; the style report cannot run.")
        return 0

    files = [_display_repo_path(path) for path in _first_party_cpp_files()]
    if fix:
        print(f"Formatting all {len(files)} first-party C/C++ file(s) in place.")
        subprocess.run([clang_format, "--style=file", "-i", *files], cwd=REPO_ROOT, check=False)
        print("Record the resulting commit in .git-blame-ignore-revs.")
        return 0

    unconverted = [
        path
        for path in files
        if subprocess.run(
            [clang_format, "--style=file", "--dry-run", "-Werror", path],
            cwd=REPO_ROOT,
            capture_output=True,
            check=False,
        ).returncode
        != 0
    ]
    print(f"{len(files) - len(unconverted)} of {len(files)} first-party C/C++ files are in style.")
    if unconverted:
        print(f"{len(unconverted)} not yet converted (informational; this check never fails a commit):")
        for path in unconverted:
            print(f"  {path}")
    return 0


def _display_repo_path(path: Path) -> str:
    return path.relative_to(REPO_ROOT).as_posix()


def _first_party_cpp_files() -> list[Path]:
    sources = REPO_ROOT / "AddOn" / "EvP" / "Sources"
    return sorted(
        path
        for path in sources.rglob("*")
        if path.suffix.lower() in CPP_EXTENSIONS
        and path.is_file()
        and not any(part in EXCLUDED_PARTS for part in path.relative_to(REPO_ROOT).parts)
    )


def _relative_addon_path(path: Path) -> str:
    return path.relative_to(ADDON_SRC).as_posix()


def _source_files() -> list[Path]:
    return sorted(
        path
        for root, _dirs, files in os.walk(ADDON_SRC)
        for name in files
        if (path := Path(root) / name).suffix.lower() in CPP_EXTENSIONS
    )


def _source_directories() -> set[str]:
    directories = set()
    for root, _dirs, _files in os.walk(ADDON_SRC):
        directories.add(Path(root).relative_to(ADDON_SRC).as_posix())
    directories.discard(".")
    directories.add("")
    return directories


def _tier_for_path(path: Path) -> str | None:
    directory = path.relative_to(ADDON_SRC).parent.as_posix()
    return TIER_ASSIGNMENTS.get("" if directory == "." else directory)


def _feature_module(path: Path) -> str:
    parts = path.relative_to(ADDON_SRC).parts
    return parts[0] if parts else ""


def _check_architecture_root_and_tiers(failures: list[str]) -> None:
    root_files = {path.name for path in ADDON_SRC.iterdir() if path.is_file()}
    for name in sorted(root_files - ROOT_FILES):
        failures.append(
            f"ROOT: Sources/AddOn/{name} is not in the lifecycle root allowlist. "
            "Move it to its owning tier directory or add a justified lifecycle entry."
        )

    actual_directories = _source_directories()
    for directory in sorted(actual_directories - set(TIER_ASSIGNMENTS)):
        label = directory or "."
        failures.append(
            f"TIER: Sources/AddOn/{label} has no declared tier. Add it to "
            "TIER_ASSIGNMENTS before adding source files there."
        )
    for directory in sorted(set(TIER_ASSIGNMENTS) - actual_directories):
        label = directory or "."
        failures.append(f"TIER: declared directory Sources/AddOn/{label} does not exist.")
    for directory, tier in sorted(TIER_ASSIGNMENTS.items()):
        if tier not in TIERS:
            label = directory or "."
            failures.append(
                f"TIER: Sources/AddOn/{label} declares unknown tier {tier!r}; choose one of {', '.join(TIERS)}."
            )


def _resolve_local_include(source: Path, included: str) -> Path | None:
    sources_root = ADDON_SRC.parent
    candidates = (
        source.parent / included,
        ADDON_SRC / included,
        sources_root / included,
        sources_root / "EvPPy" / included,
    )
    for candidate in candidates:
        if not candidate.is_file():
            continue
        try:
            candidate.relative_to(sources_root)
        except ValueError:
            continue
        return candidate.resolve()
    return None


def _check_architecture_include_direction(failures: list[str]) -> None:
    tier_order = {tier: index for index, tier in enumerate(TIERS)}
    for source in _source_files():
        source_rel = _relative_addon_path(source)
        source_tier = _tier_for_path(source)
        if source_tier is None:
            continue
        text = source.read_text(encoding="utf-8")
        for number, line in enumerate(text.splitlines(), 1):
            match = LOCAL_INCLUDE.match(line)
            if match is None:
                continue
            target = _resolve_local_include(source, match.group(1))
            if target is None:
                continue

            try:
                target_rel = _relative_addon_path(target)
            except ValueError:
                continue
            target_tier = _tier_for_path(target)
            if target_tier is None:
                continue
            if target_rel in FOUNDATION_HEADERS and target.parent == ADDON_SRC:
                continue
            if (source_rel, target_rel) in BOUNDARY_INCLUDE_EXCEPTIONS:
                continue

            if (
                source_tier == "features"
                and target_tier == "features"
                and _feature_module(source) != _feature_module(target)
            ):
                failures.append(
                    f"INCLUDE: {source_rel}:{number} includes {target_rel}; "
                    "feature modules may not include sideways. Record a narrow "
                    "boundary adapter exception or move the dependency down."
                )
                continue

            if tier_order[source_tier] > tier_order[target_tier]:
                failures.append(
                    f"INCLUDE: {source_rel}:{number} ({source_tier}) includes "
                    f"{target_rel} ({target_tier}); includes point down only."
                )


def _without_comments(text: str) -> str:
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S)


def _check_architecture_boundaries(failures: list[str]) -> None:
    sources_root = ADDON_SRC.parent
    evppy_root = sources_root / "EvPPy"
    for path in sorted(evppy_root.rglob("*")):
        if path.suffix.lower() not in CPP_EXTENSIONS or not path.is_file():
            continue
        body = path.read_text(encoding="utf-8")
        for number, line in enumerate(body.splitlines(), 1):
            match = LOCAL_INCLUDE.match(line)
            if match and match.group(1) in EVPPY_FORBIDDEN_INCLUDES:
                failures.append(
                    f"SDK: Sources/EvPPy/{path.name}:{number} includes "
                    f"{match.group(1)}; EvPPy.dll is Archicad-header-free."
                )
        code = _without_comments(body)
        for token in (r"\bACAPI_[A-Za-z0-9_]+", r"\bGS::", r"\bAPI_[A-Za-z0-9_]+"):
            if re.search(token, code):
                failures.append(
                    f"SDK: Sources/EvPPy/{path.name} contains {token}; the CPython "
                    "binary may expose only the POD extern-C contract."
                )

    for path in _source_files():
        source_rel = _relative_addon_path(path)
        body = path.read_text(encoding="utf-8")
        for number, line in enumerate(body.splitlines(), 1):
            match = LOCAL_INCLUDE.match(line)
            if match is None:
                continue
            included = match.group(1)
            if included in ("Python.h", "PythonEmbed.h"):
                failures.append(
                    f"ABI: {source_rel}:{number} includes {included}; only "
                    "Sources/EvPPy may include the CPython headers."
                )
            if included == "EvPPyApi.h" and source_rel != "Python/PythonHost.cpp":
                failures.append(
                    f"ABI: {source_rel}:{number} includes EvPPyApi.h; the add-on "
                    "side of the bridge is limited to Python/PythonHost.cpp."
                )

    api_header = evppy_root / "EvPPyApi.h"
    if api_header.is_file():
        code = _without_comments(api_header.read_text(encoding="utf-8"))
        if 'extern "C"' not in code or "uint16_t" not in code:
            failures.append("ABI: Sources/EvPPy/EvPPyApi.h must declare an extern-C, uint16_t/POD bridge contract.")
        for token in (r"\bGS::", r"\bstd::", r"\bAPI_[A-Za-z0-9_]+", r"\bACAPI_"):
            if re.search(token, code):
                failures.append(
                    f"ABI: Sources/EvPPy/EvPPyApi.h contains {token}; no C++ or "
                    "Archicad types may cross the binary boundary."
                )

    cmake = REPO_ROOT / "AddOn" / "EvP" / "CMakeLists.txt"
    if cmake.is_file():
        text = cmake.read_text(encoding="utf-8")
        addon_links = re.findall(r"target_link_libraries\s*\(\s*\$\{ADDON_LIB\}(.*?)\)", text, re.S)
        if any("python312" in block.lower() for block in addon_links):
            failures.append(
                "ABI: the EvP.apx target links python312 directly; CPython belongs only to the separate EvPPy target."
            )


def _check_architecture_sizes(failures: list[str]) -> None:
    for root, _dirs, files in os.walk(ADDON_SRC):
        for name in sorted(files):
            if not name.endswith(".cpp"):
                continue
            path = Path(root) / name
            key = _relative_addon_path(path)
            lines = len(path.read_text(encoding="utf-8").splitlines())
            if key in OVERSIZED:
                allowed, why = OVERSIZED[key]
                if lines > allowed:
                    failures.append(
                        f"SIZE: {key} is {lines} lines, above its recorded {allowed}. "
                        f"It is already a stated exception ({why}) - it may not grow. "
                        "Split it, or move code out."
                    )
            elif lines > HARD_CAP:
                failures.append(
                    f"SIZE: {key} is {lines} lines, over the {HARD_CAP}-line hard cap. "
                    "Split at a responsibility boundary or record a bounded OVERSIZED exception."
                )
            elif lines > SOFT_CAP:
                print(f"SIZE advisory: {key} ({lines} lines). When touched, review for a meaningful split.")


def _capture_output(function):
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        result = function()
    return result, buffer.getvalue()


def _check_architecture_palette(failures: list[str]) -> None:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import check_structure

    shell = ADDON_SRC / "Palette" / "ControlPalette.cpp"
    result, _output = _capture_output(lambda: check_structure.main(str(shell)))
    if result != 0:
        failures.append(
            "PALETTE: a ControlPalette method touches both sub-object member groups. "
            "Run `python tools/quality/check_structure.py` for the list - the shell "
            "must call the sub-object, not reach into it."
        )


def _check_architecture_subobjects(failures: list[str]) -> None:
    palette = ADDON_SRC / "Palette"
    # The shell is deliberately more than one .cpp: ControlPaletteParams.cpp set
    # that precedent; ControlPaletteLayout.cpp, ControlPaletteRun.cpp and
    # ControlPaletteGrasshopper.cpp follow it. These files DEFINE
    # ControlPalette methods, so the "never call into the shell" rule below
    # cannot apply to them — they are the shell.
    shell_implementation_files = {
        "ControlPalette.cpp",
        "ControlPalette.hpp",
        "ControlPaletteAutoPreview.cpp",
        "ControlPaletteGrasshopper.cpp",
        "ControlPaletteInputEvents.cpp",  # shell's generated-input observer overrides
        "ControlPaletteWorkflowPicker.cpp",  # defines the shell's file-picker method
        "ControlPaletteUserItems.cpp",
        "ControlPaletteLayout.cpp",
        "ControlPaletteMenu.cpp",
        "ControlPaletteParams.cpp",
        "ControlPaletteRun.cpp",
        "PaletteRegistration.cpp",
        "PalettePlacement.cpp",
    }
    for path in sorted(palette.iterdir()):
        if path.name in shell_implementation_files:
            continue
        if path.suffix not in (".cpp", ".hpp"):
            continue
        for number, line in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
            if line.lstrip().startswith(("//", "#include")):
                continue
            if "ControlPalette::" in line or re.search(r"\bshell\s*\.", line):
                failures.append(
                    f"SUBOBJECT: Palette/{path.name}:{number} calls into the shell. "
                    "A sub-object answers the shell (PlaceAt/Handle*/Collect*); it "
                    "never drives it. Return what the shell needs instead."
                )


def _check_architecture_registry(failures: list[str]) -> None:
    native = ADDON_SRC / "NativeCommands"
    exported = {}
    for path in sorted(native.glob("*Commands.cpp")):
        body = path.read_text(encoding="utf-8")
        providers = sorted(set(re.findall(r"\b(Get\w+CommandRegistrations)\s*\(\s*\)", body)))
        if len(providers) != 1:
            failures.append(
                f"REGISTRY: NativeCommands/{path.name} defines {len(providers)} domain "
                f"providers {providers}; a domain file exports exactly one "
                "Get<Domain>CommandRegistrations."
            )
            continue
        exported[providers[0]] = path.name

    registry = native / "CommandRegistry.cpp"
    text = registry.read_text(encoding="utf-8")
    array = re.search(r"domainProviders\s*\[\]\s*=\s*\{(.*?)\}", text, re.S)
    if array is None:
        failures.append("REGISTRY: CommandRegistry.cpp has no domainProviders[] array.")
        return
    registered = set(re.findall(r"&(Get\w+CommandRegistrations)", array.group(1)))

    for provider, name in exported.items():
        if provider not in registered:
            failures.append(
                f"REGISTRY: {provider} (NativeCommands/{name}) is not in "
                "CommandRegistry.cpp's domainProviders[] - its commands can never be "
                "reached. Adding a domain is a file pair PLUS one registry line."
            )
    for provider in sorted(registered - set(exported)):
        failures.append(
            f"REGISTRY: CommandRegistry.cpp registers {provider}, which no NativeCommands/*Commands.cpp defines."
        )


def _check_architecture_citations(failures: list[str]) -> None:
    pattern = re.compile(r"`?([A-Za-z0-9_]+\.(?:cpp|hpp))[:.](\d+)")
    for name in ("CLAUDE.md", "AGENTS.md"):
        path = REPO_ROOT / name
        if not path.exists():
            continue
        for number, line in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
            match = pattern.search(line)
            if match:
                failures.append(
                    f"CITATIONS: {name}:{number} cites {match.group(1)}:{match.group(2)}. "
                    "These two docs are read every session - cite `file -> symbol`, "
                    "never a line number."
                )


# ⚠️ SHADER STAGES WHOSE TEXTURES ARE *ALL* BOUND THROUGH AN SRB, so every one
# of them must be declared DYNAMIC or MUTABLE in its pipeline's resource layout.
#
# This is a hand-maintained table and that is deliberate, exactly as
# check_hlsl.py's PRELUDES is: a stage added here that does not belong fails
# noisily, which is far better than the table silently drifting from
# DiligentScene::Init and the rule quietly checking nothing.
#
# ⚠️ THE MESH PIXEL SHADER IS NOT IN THIS TABLE AND MUST NOT BE. It reads
# `g_shadowMap` and `g_envMap`, which are correctly STATIC -- each is allocated
# once and refilled, which is the whole reason EnvironmentMap fixes its own
# size -- alongside `g_ambientOcclusion`, which is correctly DYNAMIC because
# DiligentFX reallocates it on resize. Sweeping that stage in would demand the
# wrong thing of two of the three.
SRB_BOUND_SHADER_STAGES = (
    "kArchVizGBufferDebugPS",
    "kArchVizAmbientOcclusionDebugPS",
    "kArchVizResolvePS",
    # The sun study tint (2026-09-15). Both of its resources are DYNAMIC and both
    # must stay that way: the atlas texture is recreated whenever a study is
    # replaced, and the per-element face-map buffer changes between draws INSIDE
    # the pass. Either one left STATIC is the 2026-08-21 crash again.
    "kArchVizSunTintPS",
)


def _check_architecture_srb_variables(failures: list[str]) -> None:
    """A shader variable reached through an SRB must be MUTABLE or DYNAMIC.

    ⚠️ THIS RULE EXISTS BECAUSE BREAKING IT CRASHED ARCHICAD ON 2026-08-21.
    Diligent puts STATIC shader variables on the PIPELINE and everything else on
    the SRB, so `srb->GetVariableByName(...)` returns NULL for a variable left
    STATIC -- and the ArchViz bind sites dereferenced that result directly. A
    texture added to a shader without the matching one-line entry in its PSO's
    `ShaderResourceVariableDesc[]` therefore took the host process down, on the
    first frame that had geometry to draw, with a single "No resource is
    assigned to static shader variable" line in archviz.log as the only warning.

    The bind sites are defensive now, so the same mistake would log and disable
    a debug view instead. This catches it one step earlier, offline, for free.

    ⚠️ IT LOOKS AT THE SHADER SOURCE, NOT AT THE BIND SITES, AND THE FIRST
    VERSION OF THIS RULE DID THE OPPOSITE AND CAUGHT NOTHING. Scanning for
    `GetVariableByName(stage, "literal")` misses every bind that goes through a
    helper taking the name as a parameter -- which is precisely the shape the
    crash fix introduced. The declarations in the HLSL are the durable place to
    read the list from.
    """
    archviz = REPO_ROOT / "AddOn/EvP/Sources/AddOn/ArchViz"
    shaders = archviz / "DiligentShaders.hpp"
    if not archviz.is_dir() or not shaders.is_file():
        return

    declare_pattern = re.compile(
        r"Diligent::SHADER_TYPE_[A-Z_]+\s*,\s*\"([A-Za-z0-9_]+)\"\s*,\s*"
        r"Diligent::SHADER_RESOURCE_VARIABLE_TYPE_(?:DYNAMIC|MUTABLE)"
    )
    comment_pattern = re.compile(r"//[^\n]*")

    declared: set[str] = set()
    for path in sorted(archviz.glob("*.cpp")):
        text = comment_pattern.sub("", path.read_text(encoding="utf-8"))
        declared.update(match.group(1) for match in declare_pattern.finditer(text))

    source = shaders.read_text(encoding="utf-8")
    # Adjacent raw literals are one stage (check_hlsl.py joins them the same way).
    source = re.sub(r'\)hlsl"\s*(?://[^\n]*\s*)*R"hlsl\(', "", source)
    blocks = dict(re.findall(r'(\w+)\s*=\s*R"hlsl\((.*?)\)hlsl";', source, re.S))
    # A resource declaration at the top level of a stage: `Texture2D<float> g_x;`,
    # `Texture2D g_x;`, `Buffer<uint> g_x;`. Samplers are excluded -- they are
    # immutable samplers here, which live in a different table entirely.
    resource_pattern = re.compile(
        r"^\s*(?:Texture2D|Texture2DArray|TextureCube|Buffer|StructuredBuffer)"
        r"(?:<[^>]*>)?\s+([A-Za-z0-9_]+)\s*;",
        re.M,
    )

    for stage in SRB_BOUND_SHADER_STAGES:
        body = blocks.get(stage)
        if body is None:
            failures.append(
                f"SRB: SRB_BOUND_SHADER_STAGES names `{stage}`, which is not a shader "
                "literal in DiligentShaders.hpp. Either the stage was renamed or the "
                "table in check_cpp.py is stale; both mean this rule is not checking "
                "what it claims to."
            )
            continue
        for name in resource_pattern.findall(body):
            if name not in declared:
                failures.append(
                    f"SRB: {stage} declares `{name}`, and every resource that stage "
                    "reads is bound through a shader resource binding - but no PSO "
                    "declares it DYNAMIC or MUTABLE, so it is STATIC, it is NOT on the "
                    "SRB, and GetVariableByName returns null there. Add a "
                    "ShaderResourceVariableDesc row for it in DiligentScene::Init. "
                    "(This exact omission crashed Archicad on 2026-08-21.)"
                )


def _check_architecture_document_temporaries(failures: list[str]) -> None:
    """No pointer or reference may be taken out of a by-value graph snapshot.

    ⚠️ THIS RULE EXISTS BECAUSE BREAKING IT SILENTLY BROKE THE SCRIPT NODE.
    `GraphRuntimeState::Document` takes the slot's mutex and returns a COPY of
    the document, so

        const Node* node = GraphRuntimeState::Get().Document(id).FindNode(id);

    hands back a pointer INTO A TEMPORARY that is destroyed at the semicolon.
    The next line reads freed memory. It does not crash and it does not warn --
    it produced a garbage `nodeType`, which failed the language check, which
    reported an ordinary Python node as "not a script node" and made
    GraphScriptCreate unusable for anyone who pressed it.

    The expression reads as correct, which is exactly why it needs a rule rather
    than a reviewer. The fix is one line: bind the snapshot to a named local and
    call through that, so it outlives the pointer.

    ⚠️ ONLY THE ACCESSORS THAT RETURN A HANDLE ARE FLAGGED. `Document(id).Revision()`
    is fine -- it copies a value out before the temporary dies -- and forbidding
    it would make the rule something people work around instead of obey.
    """
    sources = REPO_ROOT / "AddOn/EvP/Sources"
    if not sources.is_dir():
        return

    # `Document (...)` immediately followed by a member that yields a pointer or
    # a reference into the snapshot. The argument list is matched without nesting
    # on purpose: every call site passes a plain graph id, and a pattern that
    # tried to balance parentheses would be the thing that breaks next.
    pattern = re.compile(r"\.Document\s*\([^()]*\)\s*\.\s*(Find\w*|Nodes|Edges)\s*\(")
    comment_pattern = re.compile(r"//[^\n]*")

    for path in sorted(sources.rglob("*.cpp")):
        text = comment_pattern.sub("", path.read_text(encoding="utf-8"))
        for match in pattern.finditer(text):
            line = text.count("\n", 0, match.start()) + 1
            failures.append(
                f"DANGLING: {_display_repo_path(path)}:{line} calls "
                f"`Document(...).{match.group(1)}(...)`. Document returns a COPY, so the "
                "pointer or reference this yields dies at the end of the statement and "
                "every later read is of freed memory. Bind the snapshot first:\n"
                "      const graph::GraphDocument document = ...Document (graphId);\n"
                "      const graph::Node* node = document.FindNode (nodeId);\n"
                "    (This exact expression broke GraphScriptCreate on 2026-09-05.)"
            )


# Every translation unit that can break the overlay. Each must name the contract
# in its own text, so an agent that opens the file to change it sees the
# obligation before it edits a line -- a document in another directory is one
# nobody opens.
OVERLAY_CONTRACT_FILES = (
    "ArchViz/Dxgi/CameraCensus.cpp",
    "ArchViz/Dxgi/CameraAgreement.cpp",
    "ArchViz/Dxgi/PresentedContent.cpp",
    "ArchViz/Dxgi/DrawRecorder.cpp",
    "ArchViz/Dxgi/CameraRecognizer.cpp",
    "ArchViz/Dxgi/CameraRecognizerDiagnosis.cpp",
    "ArchViz/Dxgi/HostOccluders.cpp",
    "ArchViz/Dxgi/OccluderStore.cpp",
    "ArchViz/Dxgi/HostOverlay.cpp",
    "ArchViz/Dxgi/ImageTransferTrace.cpp",
    "ArchViz/Dxgi/InjectionCamera.cpp",
    "ArchViz/Dxgi/InjectionDepth.cpp",
    "ArchViz/Dxgi/CameraFreshness.cpp",
    "ArchViz/Dxgi/ComposeTiming.cpp",
    "ArchViz/Dxgi/DiligentGuest.cpp",
    "ArchViz/Dxgi/GuestGpu.cpp",
    "ArchViz/Dxgi/InjectedDiligentContext.cpp",
    "ArchViz/Dxgi/InjectionRenderer.cpp",
    "ArchViz/Dxgi/LayerOverlay3D.cpp",
    "ArchViz/Dxgi/MarkerLadder.cpp",
    "ArchViz/Dxgi/OverlayComposer.cpp",
    "ArchViz/Dxgi/PassProvenance.cpp",
    "ArchViz/Dxgi/PlanGuest.cpp",
    "ArchViz/Dxgi/PassProvenanceFirstTransition.cpp",
    "ArchViz/Dxgi/PlanFrameRecord.cpp",
    "ArchViz/Dxgi/PlanOverlayLayer.cpp",
    "ArchViz/Dxgi/PrelockHud.cpp",
    "ArchViz/Dxgi/PresentProfile.cpp",
    "ArchViz/Dxgi/SceneGuest.cpp",
    "ArchViz/InjectedOverlayRuntime.cpp",
    "ArchViz/OverlayController.cpp",
    "ArchViz/OverlayControllerHud.cpp",
    "ArchViz/OverlayHudFollow.cpp",
    "ArchViz/OverlayHudModel.cpp",
    "ArchViz/SurfaceSwitch.cpp",
    "ArchViz/OverlayInput.cpp",
    "ArchViz/OverlayInputCursor.cpp",
    "ArchViz/OverlayInputHostMode.cpp",
    "ArchViz/OverlayInputPointerShim.cpp",
    "ArchViz/OverlayInputSnapshot.cpp",
    "ArchViz/OverlayInputResidue.cpp",
    "ArchViz/OverlayNavigationWatch.cpp",
    "ArchViz/HudVirtualEditorNavigation.cpp",
    "ArchViz/HudVirtualEditorPlane.cpp",
    "ArchViz/HudVirtualEditorMap.cpp",
    "ArchViz/OverlayRelease.cpp",
    "ArchViz/OverlayCameraKeep.cpp",
    "ArchViz/OverlayCensusAnchor.cpp",
    "ArchViz/ModelContentWatch.cpp",
    "ArchViz/ModelStampWalk.cpp",
    "ArchViz/OverlayHover3D.cpp",
    "ArchViz/OverlayRuntimeReport.cpp",
    "ArchViz/PlanFrameSession.cpp",
    "ArchViz/PlanOverlayRuntime.cpp",
    "ArchViz/PlanViewTransform.cpp",
)

OVERLAY_CONTRACT_MARKER = "OVERLAY-INVARIANTS.md"

# ⚠️ ADJACENT RAW LITERALS ARE ONE SCHEMA. MSVC refuses a single string
# literal over 16380 bytes (C2026) but concatenates adjacent literals up to
# 64 KB, so a large schema is written as several R"json(...)json" pieces with
# only whitespace between them. Joining them here, newlines kept so reported
# line numbers do not move, makes every reader see what the compiler sees.
_ADJACENT_JSON_LITERALS = re.compile(r'\)json"\s*R"json\(')


def join_adjacent_json_literals(text):
    return _ADJACENT_JSON_LITERALS.sub(lambda match: "\n" * match.group(0).count("\n"), text)


def _check_overlay_contract(failures: list[str]) -> None:
    """The overlay invariants must be cited where they can be violated.

    Roughly sixty live Archicad runs produced a set of findings that cost at
    least one run each and several of which cost six. They are recorded in
    OVERLAY-INVARIANTS.md, and the recurring failure mode of this subsystem is
    not ignorance of those findings but NOT KNOWING THEY EXIST: an agent opens
    one file, makes a locally reasonable change, and reinstates an approach that
    was already measured and rejected.

    A pointer in every file that can break the overlay is the cheapest defence
    that reaches the point of editing. This check also means a NEW overlay
    translation unit cannot be added without deciding, deliberately, whether it
    belongs to the contract.
    """
    for relative in OVERLAY_CONTRACT_FILES:
        path = ADDON_SRC / relative
        if not path.exists():
            failures.append(
                f"OVERLAY: {relative} is on the invariants contract list but does not exist. "
                "Either restore it or remove it from OVERLAY_CONTRACT_FILES -- a contract "
                "naming a file nobody has is not a contract."
            )
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if OVERLAY_CONTRACT_MARKER not in text:
            failures.append(
                f"OVERLAY: {relative} does not cite {OVERLAY_CONTRACT_MARKER}. Add the "
                "pointer to its header comment. This file can break the injected overlay, "
                "and the invariants exist because each of them already cost a live run."
            )


TAPIOCAUI_DIR = "ArchViz/TapiocaUI"

# The library's only reasons to reach outside itself, each file-specific. The gallery
# draws today's hudshell controls as the baseline a later widget is compared against;
# that exception goes when P6 retires the old controls.
TAPIOCAUI_INCLUDE_EXCEPTIONS = {
    ("ArchViz/TapiocaUI/Demo/WidgetGallery.cpp", "ArchViz/HudShell.hpp"),
    ("ArchViz/TapiocaUI/Demo/WidgetGallery.cpp", "ArchViz/OverlayLayers.hpp"),
}

# Angle includes the library may use besides the extension-less standard headers.
TAPIOCAUI_SYSTEM_INCLUDES = {"imgui.h", "imgui_internal.h"}

_ANGLE_INCLUDE = re.compile(r"^\s*#\s*include\s+<([^>]+)>")
# ImGui's own tooltip window: the HUD says every hover text through hudshell::Tip.
_IMGUI_TOOLTIP = re.compile(r"\bImGui::(SetTooltip|SetItemTooltip|BeginTooltip|BeginItemTooltip)\b")
# A mutable static: a function-local or file-scope one is shared by the overlay's
# ImGui context and the viewer's, which the library must never do.
_MUTABLE_STATIC = re.compile(r"\b(?:static|thread_local)\s+(?!const\b|constexpr\b|inline\b)")


def _check_tapiocaui_boundary(failures: list[str]) -> None:
    """TapiocaUI depends on ImGui and itself, and every one of its TUs is tested.

    HANDOFF-TapiocaUI-Library.md section 3: the library must never include a
    feature header, ACAPI, DG, Diligent, or an OverlayHud*/DiligentHud* header, or
    the overlay and the viewer cannot both draw through it and it cannot be tested
    headlessly. Section 12: the offline test CMake lists its sources by hand, so a
    new widget left out of it would compile into the add-on and never be tested.
    """
    root = ADDON_SRC / TAPIOCAUI_DIR
    if not root.is_dir():
        return
    test_cmake = REPO_ROOT / "AddOn" / "EvP" / "tests" / "cpp" / "CMakeLists.txt"
    listed = test_cmake.read_text(encoding="utf-8") if test_cmake.is_file() else ""
    for path in sorted(root.rglob("*")):
        if path.suffix.lower() not in CPP_EXTENSIONS or not path.is_file():
            continue
        relative = _relative_addon_path(path)
        body = path.read_text(encoding="utf-8")
        for number, line in enumerate(body.splitlines(), 1):
            local = LOCAL_INCLUDE.match(line)
            if local is not None:
                included = local.group(1)
                if (
                    not included.startswith(TAPIOCAUI_DIR + "/")
                    and (relative, included) not in TAPIOCAUI_INCLUDE_EXCEPTIONS
                ):
                    failures.append(
                        f"TAPIOCAUI: {relative}:{number} includes {included}; the library includes only "
                        "itself and ImGui. Pass the data in, or record a file-specific exception in "
                        "TAPIOCAUI_INCLUDE_EXCEPTIONS with its reason."
                    )
                continue
            system = _ANGLE_INCLUDE.match(line)
            if system is not None:
                included = system.group(1)
                if "." in included and included not in TAPIOCAUI_SYSTEM_INCLUDES:
                    failures.append(
                        f"TAPIOCAUI: {relative}:{number} includes <{included}>; the library uses only "
                        "the standard library and ImGui -- no SDK, DG, Diligent or platform header."
                    )
        code = _without_comments(body)
        for match in _IMGUI_TOOLTIP.finditer(code):
            failures.append(
                f"TAPIOCAUI: {relative} calls ImGui::{match.group(1)}; every HUD hover text is said by "
                "hudshell::Tip, TipAt or TipBeside, never ImGui's own tooltip window."
            )
        if _MUTABLE_STATIC.search(code):
            failures.append(
                f"TAPIOCAUI: {relative} declares a mutable static; the overlay and the viewer are two "
                "ImGui contexts, so transient state lives in ImGuiStorage or caller-owned state."
            )
        if path.suffix.lower() == ".cpp" and f"/Sources/AddOn/{relative}" not in listed:
            failures.append(
                f"TAPIOCAUI: {relative} is not listed in AddOn/EvP/tests/cpp/CMakeLists.txt; the add-on "
                "globs it but EvPGeomTests would never compile or test it."
            )


def _check_architecture_command_schemas(failures: list[str]) -> None:
    """Every R"json(...)json" literal must parse.

    A command's request/response schemas are validated at CALL time, inside
    Archicad, by the dispatcher. An unparseable one therefore costs a whole
    diagnostic run to discover and reports itself as a refusal by the verb --
    which reads as the feature being broken rather than the schema. Run
    fifty-seven spent a run that way: a response schema carried backslash-escaped
    quotes inside a raw string literal, so every `RequestHostGeometry` call was
    rejected and the host occluder reported "unavailable" while it was in fact
    rendering the building on all 3719 frames.
    """
    import json
    import re

    pattern = re.compile(r'R"json\((.*?)\)json"', re.S)
    for path in sorted(ADDON_SRC.rglob("*.cpp")):
        text = join_adjacent_json_literals(path.read_text(encoding="utf-8", errors="replace"))
        for match in pattern.finditer(text):
            body = match.group(1)
            try:
                json.loads(body)
            except ValueError as error:
                line = text.count("\n", 0, match.start()) + 1
                failures.append(
                    f"{path.relative_to(ADDON_SRC)}:{line} - a schema literal does "
                    f"not parse as JSON ({error}). A raw string literal needs no "
                    f'escapes: write " and not backslash-quote.'
                )


def _check_architecture_command_params(failures: list[str]) -> None:
    """A parameter the handler reads must be declared in the input schema.

    Request schemas here are "additionalProperties": false, so the dispatcher
    rejects an undeclared parameter BEFORE the handler runs. The caller sees
    `SchemaValidationFailed` and every assertion downstream of it fails for a
    reason that has nothing to do with the feature.

    That cost a run: `Tapioca.OverlayRuntime` grew a `backend` parameter, the
    handler read it, the response schema listed the new fields it produced, and
    the REQUEST schema was never touched. Four consecutive regression runs
    reported "runtime started FAIL" and the overlay was never asked to start.

    Same family as the unparseable-schema check above, and the same lesson: a
    schema is validated at call time, inside Archicad, so a mistake in one costs
    a live run and disguises itself as the feature being broken.
    """
    import json
    import re

    registration = re.compile(
        r'\{\s*"(?P<verb>\w+)",\s*&MakeRegisteredNativeCommand<(?P<cls>\w+)>,\s*'
        r'(?:true|false),\s*R"json\((?P<schema>.*?)\)json"',
        re.S,
    )
    class_head = re.compile(r"^class\s+(\w+)\s*:", re.M)
    reads = re.compile(r'params\.(?:Get|Contains)\s*\(\s*"([^"]+)"')

    for path in sorted(ADDON_SRC.rglob("*.cpp")):
        text = join_adjacent_json_literals(path.read_text(encoding="utf-8", errors="replace"))
        if "MakeRegisteredNativeCommand<" not in text:
            continue

        # Each class body runs to the next class head, which is enough to
        # attribute a `params.Get` to the handler that performs it.
        heads = list(class_head.finditer(text))
        bodies = {
            head.group(1): text[head.end() : (heads[i + 1].start() if i + 1 < len(heads) else len(text))]
            for i, head in enumerate(heads)
        }

        for match in registration.finditer(text):
            try:
                schema = json.loads(match.group("schema"))
            except ValueError:
                continue  # the check above owns that failure
            if schema.get("additionalProperties") is not False:
                continue
            declared = set(schema.get("properties", {}))
            body = bodies.get(match.group("cls"))
            if body is None:
                continue
            line = text.count(chr(10), 0, match.start()) + 1
            for name in sorted(set(reads.findall(body)) - declared):
                failures.append(
                    f"{path.relative_to(ADDON_SRC)}:{line} - {match.group('verb')} reads the "
                    f"parameter '{name}' that its REQUEST schema does not declare, and the "
                    f"schema refuses anything undeclared. Every call passing it is rejected "
                    f"before the handler runs, and the caller sees SchemaValidationFailed "
                    f"rather than the feature failing."
                )


def _run_architecture(verbose: bool) -> int:
    failures: list[str] = []
    checks = [
        ("ROOT      lifecycle allowlist and explicit directory tiers", _check_architecture_root_and_tiers),
        ("INCLUDE   downward dependency direction and feature seams", _check_architecture_include_direction),
        ("BOUNDARY  Archicad SDK and EvPPy ABI separation", _check_architecture_boundaries),
        ("SIZE      soft cap, and no listed exception grows", _check_architecture_sizes),
        ("PALETTE   no method straddles both sub-objects", _check_architecture_palette),
        ("SUBOBJECT sub-objects never call the shell", _check_architecture_subobjects),
        ("REGISTRY  one provider per domain, all registered", _check_architecture_registry),
        ("PARAMS    a handler reads only what its request schema declares", _check_architecture_command_params),
        ("CITATIONS entry-point docs cite symbols, not lines", _check_architecture_citations),
        ("SCHEMAS   every command schema literal parses as JSON", _check_architecture_command_schemas),
        ("OVERLAY   every overlay TU cites the invariants contract", _check_overlay_contract),
        ("TAPIOCAUI the UI library includes only itself and ImGui, all tested", _check_tapiocaui_boundary),
        ("SRB       SRB-bound shader variables are never STATIC", _check_architecture_srb_variables),
        ("DANGLING  no handle taken out of a by-value graph snapshot", _check_architecture_document_temporaries),
    ]
    for label, check in checks:
        before = len(failures)
        check(failures)
        if verbose and len(failures) == before:
            print(f"  ok   {label}")

    if failures:
        print(f"\nARCHITECTURE CHECK FAILED - {len(failures)} problem(s):\n")
        for failure in failures:
            print(f"  * {failure}\n")
        print("These are the rules in CLAUDE.md's 'Never grow a new monolith' /")
        print("'Never put palette work back in the shell' block. If a rule is wrong")
        print("rather than the code, change it in tools/quality/check_cpp.py and say")
        print("why in the commit.")
        return 1

    print("Architecture check passed.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-v", "--verbose", action="store_true")
    parser.add_argument(
        "--style-only",
        action="store_true",
        help="skip the whole-tree architecture gate and check only touched files",
    )
    parser.add_argument(
        "--staged",
        action="store_true",
        help="read files staged for commit (the default when no paths are given)",
    )
    parser.add_argument(
        "--fix",
        action="store_true",
        help="rewrite the selected files in place instead of reporting on them",
    )
    parser.add_argument(
        "--report",
        action="store_true",
        help="count tree-wide style conversion progress; informational, never fails",
    )
    parser.add_argument("paths", nargs="*", help="C or C++ files to check")
    args = parser.parse_args(argv)

    if args.report:
        return _report_format(args.fix)

    architecture_status = 0 if args.style_only else _run_architecture(args.verbose)
    paths = args.paths or _staged_paths()
    style_status = _check_format(paths, args.fix)
    return architecture_status or style_status


if __name__ == "__main__":
    raise SystemExit(main())
