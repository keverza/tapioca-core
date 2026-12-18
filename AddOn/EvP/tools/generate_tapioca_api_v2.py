"""Generate the canonical Tapioca v2 native API catalog from C++ schemas."""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

# ⚠️ THESE ARE A TRIPWIRE, NOT BOOKKEEPING — a surface change must be
# DELIBERATE, so adding a command is meant to fail here until the number is
# updated in the same commit. On 2026-08-15 they were found eleven behind
# (registry read 126 against an expected 115), which means eleven commands had
# landed without anyone re-running the generator. Bump them WITH the change that
# moves them, never in a sweep afterwards.
#
# 2026-08-17, PLAT-9: +3, and only TWO of them are this change's.
# ListLibraryParts (LibraryObjectCommands) and ListFavorites (FavoriteCommands)
# are new here. The third was ALREADY THERE: a clean HEAD read 127 against the
# expected 126 before any of this work, so one command had again landed without
# the generator being re-run — exactly the drift the note above describes,
# recurring. Recorded rather than quietly absorbed, because a tripwire that
# swallows an unexplained count stops being one.
#
# 2026-08-17, PLAT-9 again: +1 for GetLibraryPartPreviewInfo, which reports one
# part's preview MIME type so the thumbnail question is answered by a real
# library instead of by a guess.
# 2026-08-21, RE51.G1: +1 for RunCloudCompare, the out-of-process point-cloud
# preprocessing boundary used by the CloudCompare crop probe.
# 2026-08-22, PLAT-RE52/53: +4 for the asynchronous Diligent capture lifecycle
# and the visible viewer camera snapshot used by reusable presets.
# 2026-08-24, RE51.G2-G5: +1 for LoadDiligentPointCloud, the worker-side PLY,
# hierarchy and owning render-queue producer.
# 2026-08-25, PLAT-WATCH-API: +2 for retained preview-scene and watch-trace
# ingestion. Both are host-independent native store writes, not model writes.
# 2026-08-31, PLAT-NODEGRAPH-RUNTIME Stage E1: +4 for the node-graph workflow
# library — GraphLibrarySave/Load/Delete/List. Graph documents only; no run
# history and no model writes, so these stay host-independent.
# 2026-08-31, PLAT-NODEGRAPH-RUNTIME: +1 for GraphSelectionAction, the selection
# set node's five buttons. It reads and sets Archicad's SELECTION, which is host
# UI state rather than model state, so it is not a model write.
# 2026-09-02, PLAT-NODEGRAPH-RUNTIME: +1 for GraphDescribeElements, the
# classification-sensitive element settings read. Strictly a READ - ADR-007
# excludes model writes from this track and there is no companion setter - so it
# is host-independent in the same sense every other element read here is.
# 2026-09-02, Diligent text rendering: +2 for SetDiligentTextLabels and
# ClearDiligentTextLabels. Both write the overlay's own label list - viewer
# state, not model state - so they stay host-independent.
# 2026-09-02, the library browser port: +1 for GetLibraryPartPreview, one part's
# preview picture as a data URI. A pure READ of a library file, and the only
# reason it exists is that a browser-hosted picker has a bus between it and the
# library where the palette has none.
# 2026-09-02, the node-graph script node: +5 for GraphScriptStatus,
# GraphScriptReload, GraphScriptCreate, GraphScriptOpen and GraphScriptReveal.
# Three READ the script file a node runs; two hand it to the shell - the editor
# associated with its extension, or Explorer with the file selected. Create writes
# one and REFUSES an existing file, which is what admits it here at all.
# 2026-09-03, the embedded script editor: +2 for GraphScriptRead and
# GraphScriptWrite. Read hands the source text to the palette's editor together
# with a hash of exactly those bytes; Write saves a buffer back and REFUSES when
# disk no longer matches that hash, returning the other version instead. Both act
# on a file the user chose, never on the model, so they stay host-independent -
# and the guard is what makes a second editor safe alongside VSCode: neither side
# can overwrite the other silently, in either direction.
# 2026-09-04, the node-as-folder model: +1 for GraphScriptAddFile, one empty
# helper created INSIDE the node's own folder. It refuses an existing file, a
# path, and the shared library root, so like GraphScriptCreate it can bring a
# file into existence and can never destroy one.
# 2026-09-04, the sun study's bus surface: +5 for StartSunStudy,
# AdvanceSunStudy, SunStudyState, GetSunStudyResults and CancelSunStudy. All
# host-independent: they read the immutable snapshot and the project's place
# settings and write only the add-on's own study store, never the model. The
# split is deliberate - StartSunStudy needs the main thread because Archicad
# computes the sun, and the other four are gate-free so a long analysis never
# occupies the thread the application draws on.
# 2026-09-05, the graph edit transaction: +4 for GraphApplyEdits, GraphUndo,
# GraphRedo and GraphGetHistory. GraphApplyEdits is the all-or-nothing batch the
# editor needed before node copy could exist at all - five separate edits leave a
# refused paste half applied - and it carries the expected revision so a
# transaction built against a graph that has since moved is refused rather than
# applied to something the client has not seen. Undo and redo are document
# snapshots rather than inverse edits, so they cannot get the inverse of an edit
# wrong, and GraphGetHistory is what lets the Edit menu say whether there is
# anything to undo instead of offering a row that fails. All four moved into
# NodeGraphEditCommands.cpp with GraphApplyEdit and GraphEraseElements, because
# adding them pushed NodeGraphCommands.cpp past the architecture size cap.
# 2026-09-05, the undo depth setting: +1 for GraphSetHistoryDepth. How many
# steps a graph keeps is a user setting rather than a constant, defaulting to 20
# - each step is a whole document copy, so depth is paid for in memory and the
# runtime clamps the request into [1, 200] and answers with what is actually in
# force rather than what was asked for.
# 2026-09-05, the script node's first-run experience: +3 for GraphScriptLibrary,
# GraphScriptSetName and GraphScriptOpenLibrary. Library is a pure READ of the
# workflow folder - the rows the palette's script picker draws - carrying the
# starter script and the next free folder name with it, because a script node is
# now scaffolded on its FIRST SAVE rather than on placement and the editor opens
# a node that has nothing on disk behind it yet. SetName rewrites one @name line
# in the entry file when the user renames the node, under the hash of the bytes
# it just read, so it can never overwrite an edit made in the external editor.
# OpenLibrary hands the library folder to the shell, creating it when a machine
# has never had a workflow deployed. None of the three touch the model.
# 2026-09-05, code intelligence for script nodes: +3 for GraphScriptComplete,
# GraphScriptIntelligence and GraphScriptInstallIntelligence. Complete hands one
# buffer and a cursor position to a basedpyright language server started from
# Tapioca's own interpreter and returns completion LABELS - the browser never
# speaks LSP, because relaying raw JSON-RPC would hand a browser inside Archicad
# a way to ask a language server to read any file on the machine. The server is
# not shipped: it brings a bundled Node runtime and most users never open a
# script node, so Install pip-installs it on demand into the runtime's own
# site-packages and Intelligence reports whether it is there. All three are
# host-independent; none touches the model.
# 2026-09-06, the camera list node: +1 for GraphCameraAction, the camera-set
# node's four buttons (add, remove, restore, clear). It is the selection set's
# GraphSelectionAction with a different vocabulary and an index, and it is a
# VERB rather than a node effect for the same reason that one is: a graph that
# moved the user's 3D window during an ordinary run would be a defect, so the
# only thing that writes the view is a button the user pressed. Reads the 3D
# window's projection and, for restore, writes it; it never touches the model.
# 2026-09-06, the capture batch: +1 for StartDiligentCaptureBatch. Many cameras
# from ONE model extraction, which is the whole point of it - StartDiligentCapture
# clears the scene queue and walks the entire model on every call, so a list of
# eight viewpoints through that path costs eight full extractions of a model that
# did not change between them. It also carries a SUN PER FRAME, which the
# single-camera command has no field for at all, and writes each PNG to disk as it
# is encoded rather than holding them all. Reads the model; writes only the files
# it was asked for. Registered from the new ArchVizCaptureCommands.cpp, which the
# extractor picks up through its *Commands.cpp glob.
# 2026-09-06, the capture node's picker: +1 for List3DViews. The Navigator's
# View Map, filtered to the 3D views, so the capture node's Model View parameter
# can be chosen from what THIS project contains - the same rule every attribute
# picker follows, and the reason the browser never enumerates a model domain for
# itself. Read-only; the view is applied (and left applied) by the capture, not
# by this. Registered from NativeCommands/GraphCaptureCommands.cpp, which is
# split from GraphCaptureService.cpp because a registration provider must live in
# a *Commands.cpp for the registry to find it.
# 2026-09-06, running a graph off the caller's thread: +2 for GraphRunAsync and
# GraphRunState. NOT a convenience. A gate-free command runs INLINE on the
# caller's thread, and when the caller is the graph editor that thread is
# Archicad's own - the DG::Browser bridge dispatches on the UI thread. The
# evaluator's coordinator is then the main thread and it blocks on its worker
# pool, so any node needing MainThreadGate (a headless capture asking for the 3D
# model) waits on the thread that is waiting for it; the gate gives up after 20
# seconds and blames a model that was never missing. The same graph has always
# worked from Python, for the single reason that it arrives on a worker thread.
# Start returns at once and the client polls; the state also carries the running
# capture's stage, which is what lets a node say "rendering 3 of 8" instead of
# looking hung. Neither touches the model.
# 2026-09-06, the gate diagnostic: +1 for MainThreadGateState. "The main-thread
# gate stopped dispatching" is a symptom that names neither cause nor duration,
# and three live capture failures were spent inferring it. This reports the
# gate's own counters - posted against dispatched, queue depth, time since the
# last dispatch - beside the native command currently holding Archicad's UI
# thread and the extraction's own phase. GATE-FREE ON PURPOSE, which is the whole
# design: a diagnostic that needed the main thread could not observe a stalled
# main thread, so this answers over loopback while the UI is frozen. Reads
# counters only; touches nothing.
# 2026-09-06, recovering a stuck renderer: +1 for ResetDiligentPipeline. ONE
# stuck `running_` flag refuses the 3D viewer, the 3D overlay and a headless
# capture through the same check in DiligentViewport::StartUnlocked, so a capture
# that failed while the viewport was still winding down takes the menu items down
# with it and nothing says why. This stops both the extraction worker and the
# render thread - Stop() rather than a cancel, so the flags are provably clear
# when it returns - and is a no-op when nothing is running, which is what makes it
# a first move rather than a last resort. Touches no model data.
# 2026-09-14, command camera sets: +2 for GetCameraSet and ModifyCameraSet.
# The clean tree already contained six additional registrations beyond the 197
# tripwire before this change; record that existing drift rather than hiding it
# inside the feature's increment. Current registry baseline: 203, then +2 here.
# 2026-09-14, stage 5's numeric witness: +1 for ViewerInjectionOracle. It reads
# the per-Present diagnostic rows the injected triangle produces -- where the
# anchor projected, whether that was inside the clip volume, and how many samples
# its occlusion query counted -- and reads only; nothing in it arms, draws or
# touches model data. It exists because six runs of visual iteration could not
# separate a wrong camera from a correct camera that rasterised nothing.
# 2026-09-14, the camera census: +1 for ViewerCameraCensus. Run thirty proved
# the learned model pass carries more than one camera-bearing draw group, so this
# verb groups every draw that binds both camera windows by what the draw is --
# shader, targets, viewport, window shape -- scores each group's own bytes
# against the orbit-target invariant, and ranks them. It reads only: nothing in
# it arms, draws, or touches model data.
# 2026-09-20, PASS_PROVENANCE: +1 for ViewerPassProvenance. It reads a fixed
# render-thread ring relating the selected camera snapshot's scene-pass ID to the
# pass ID propagated into the swap-chain back buffer. It does not gate or draw.
# 2026-09-15, the sun study's display path: +1 for ShowSunStudy. It is the verb
# that puts a COMPLETED study's atlas on the Diligent model and takes it off
# again -- it builds one per-element side buffer of atlas tiles and pushes the
# whole study through SceneCmdQueue, where geometry has always travelled. It is
# gate-free and calls no ACAPI: everything it needs is already resident in the
# study store and in MeshStore, and asking Archicad's main thread to display a
# result that is already computed would put a stutter in the one place the
# native sun study core exists to avoid one.
# 2026-09-15, the overlay's acknowledgement: +1 for SunStudyOverlayState. It
# reports what the RENDER THREAD did with a study -- drawing or not, how many
# elements bound, how many were refused and why, how many atlas uploads have
# happened. It exists because ShowSunStudy can only report what it SENT: geometry
# reaches the renderer through SceneCmdQueue, a deliberately one-way hand-over, so
# the push succeeds whether or not a viewport is running to consume it. Five
# studies were pushed at an unopened viewport the day this was written and every
# layer above them reported success.
# 2026-09-15, the drafting polyline pair: +2 for ListDraftingPolylines and
# CreateDraftingPolyline. NOT part of the sun study work above -- they arrived in
# the tree alongside it from the "drafting commands half complete" line of work,
# and they are counted here because this constant describes the TREE, not one
# task. If that work is reverted, this comes back down by two.
# 2026-09-15, the dirty follower: +1 for SunStudyFollowerState. It reports the
# ANALYSIS lifecycle -- current/dirty/why, the study and scene snapshots, the
# generation, and how many completions were accepted against discarded -- and is
# deliberately separate from SunStudyOverlayState, which reports RENDERER facts.
# "The analysis is stale because the model moved" and "the renderer is not
# drawing" are different sentences with different fixes.
# 2026-09-15, the patch-domain migration: +1 for SunStudyPatchPreview. It runs no
# study and displays nothing -- it reports what the SurfacePatch domain would
# measure on the live model beside what the triangle domain does. The two cannot
# be diffed sample for sample (patch mode deliberately moves the sample points),
# so the physical surface area is the number they must agree on, and the counts
# are what has to be seen on a real building before migrating. It also names the
# one failure that would make patch mode pointless: if the extraction ever
# stopped welding coincident corners, every patch would be one triangle and the
# whole migration would silently undo itself.
# 2026-09-17, the host occluder's own extraction trigger: +1 for
# RequestHostGeometry. It exists so host geometry extraction does NOT share a
# lifecycle with camera synchronisation. Run fifty-four forced an extraction by
# opening the Diligent overlay, which changes the camera sync mode, whose
# teardown calls census::Shutdown and drops the camera fingerprint phase A had
# just selected -- so the run reported a rendering regression that was actually
# a lifecycle collision. This verb starts the extraction worker directly and
# touches no mode, no window and no recognizer state.
# 214 -> 215 with Tapioca.OverlayRuntime: start/hide/show/stop the PRODUCT
# overlay and read its health. Distinct from ViewerInjectTriangle, which arms the
# same machinery the DIAGNOSTIC way -- deterministic test mesh, depth sweep, probe
# primitives. The menu path and the regression path must not be the same verb.
# 216 -> 217 with GetGhConnectionInfo, registered in ProjectCommands.cpp
# without this constant moving; the generator refused every run after it.
# 217 -> 219 with GetGhElementQuery and GetGhElementHeaders,
# and 219 -> 220 with ViewerDrawRecorder, the camera-independent draw record
# (2026-09-27), registered in ViewerDrawRecorderCommands.cpp.
# 220 -> 221 with PlanFrameRecord, the floor-plan frame record (2026-09-28),
# registered in PlanFrameRecordCommands.cpp.
# 221 -> 223 with Overlay3D and Overlay2D, the two overlay intents the menu items
# toggle (2026-09-28), registered in OverlayCommands.cpp; 223 -> 226 with
# SetOverlayLayer, ClearOverlayLayer and OverlayLayers, the caller's arbitrary
# geometry on both overlays, now in OverlayLayerCommands.cpp; 226 -> 227 with
# OverlayStorySlices, the massing slabs' floors (or the model per storey) on the
# overlays, in OverlayCommands.cpp; 227 -> 228 with OverlayAnnotations, the Watch
# trace's annotations on the overlays, in the same file.
# 228 -> 229 with CreateDraftingPrimitives (line/arc/circle/hotspot CRUD slice).
# 229 -> 230 with CreateFills (API_HatchID element, not fill attribute).
# 230 -> 233 with static dimension create, typed read and sparse style edits.
# 233 -> 235 with OverlayHudEvents and OverlayHud, what the user does on the overlays'
# HUD for Python (2026-09-30), in OverlayHudCommands.cpp.
# 235 -> 236 with PauseSunStudyFollowing (SunStudyDisplayCommands.cpp), registered
# on 2026-10-02 without this bump; 236 -> 240 with GetElementMetadata,
# SetElementMetadata, GetMetadataSchema and SetMetadataSchema, Tapioca's own
# metadata on elements and its project schema (2026-10-03), in MetadataCommands.cpp.
# 240 -> 242 with MassingBakeGuard and FinishMassingBake (2026-10-07), the
# guarded native completion stage for the Massing HUD's explicitly requested copies.
# 242 -> 243 with atomic native BakeMassingSlices (slabs plus optional walls).
# 243 -> 244 with the native visibility study's shared square-cell atlas path.
# 244 -> 245 with the live radius-limited viewpoint configuration.
# 2026-10-11: +1 for ClearGhOverlaySession, generation-scoped display cleanup.
# 246 -> 248 with GetExposedSurfaceQuantities and PickPolygon (2026-10-11), the
# Stage A exposed-surface Inspector: the native area read and the one-shot face
# picker in SurfaceInspectorCommands.cpp, a new SurfaceInspector domain provider.
# +1 for immutable InspectSurfaceSourceFace; it inspects source provenance,
# not exposed fragments, and never assumes native/ModelerAPI index equality.
# +2 for GetSnapshotSurfaces / CalculateSurfaceFragments. The current tree also
# contains ClearGhOverlaySession from the independent overlay-session work.
# The virtual-editor branch raised the same stale count independently (it named
# RoofSlopeEditor as the verb the bump had missed), so the merge counts it once:
# 252 -> 254 with VirtualEditor and its read-only EditorState diagnostic, 254 -> 260
# with the six read-only live-test bridge adapters (2026-10-16), 260 -> 262 with
# CalculateExteriorSurfaceTakeoff / ClearExteriorSurfaceTakeoff in
# SurfaceTakeoffCommands.cpp, whose lane did not raise the count (2026-10-17).
# 262 -> 260 for RE51.D2 (2026-11-01): +1 SetViewerBackend, -3 for the retired
# RE51.D1 D3D12 feasibility probe (Start/State/Stop).
# Eleven pre-existing climate, role-store and surface-takeoff verbs since the
# last export, plus four for Vilnius project alignment, preview, status and bake.
# Vilnius terrain contour planning reuses the Virtual Editor mesh planner.
EXPECTED_REGISTRY_COMMANDS = 277
EXPECTED_LOCAL_COMMANDS = 19
# 232 -> 233 with the same verb. The registry constant above was raised when
# RequestHostGeometry was added and this one was not, which the generator only
# reports when it is actually run -- the build had been passing on a stale
# generated surface.
# 235 -> 236 with the same verb.
# 236 -> 238 with the element queries, 238 -> 239 with the draw record,
# 239 -> 240 with the plan frame record, 240 -> 242 with the two overlay intents,
# 242 -> 245 with the three overlay layer verbs, 245 -> 246 with the slices,
# 246 -> 247 with the Watch annotations on the overlays.
# 247 -> 248 with CreateDraftingPrimitives.
# 248 -> 249 with CreateFills.
# 249 -> 252 with static dimension create, read and style edit.
# 252 -> 254 with the HUD's events and state.
# 254 -> 255 with the sun study's pause, 255 -> 259 with the four metadata verbs.
# 259 -> 261 with the two guarded Massing bake adapters.
# 261 -> 262 with atomic native slice/wall baking.
# 262 -> 263 with RunVisibilityStudy.
# 263 -> 264 with SetViewpointStudy.
# 265 -> 267 with the two Stage A exposed-surface Inspector commands
# (GetExposedSurfaceQuantities + PickPolygon).
# 268 -> 271 with GetSnapshotSurfaces / CalculateSurfaceFragments and the same
# stale registry verb; 271 -> 273 with VirtualEditor and EditorState, 273 -> 279 with
# the same six live-test adapters, 279 -> 281 with the two exterior-surface takeoff
# verbs, 281 -> 279 with RE51.D2's SetViewerBackend and the retired D1 probe's three.
EXPECTED_TOTAL_COMMANDS = EXPECTED_REGISTRY_COMMANDS + EXPECTED_LOCAL_COMMANDS

RAW_JSON_PATTERN = r'R"json\((.*?)\)json"'
SCHEMA_EXPRESSION_PATTERN = r'(?:R"json\(.*?\)json"|[A-Za-z_]\w*(?:\s*\(\s*\))?)'
REGISTRATION_PATTERN = re.compile(
    rf'\{{\s*"(?P<name>[A-Za-z0-9]+)"\s*,\s*'
    rf"&MakeRegisteredNativeCommand<[^>]+>\s*,\s*(?:true|false)\s*,\s*"
    rf"(?P<input>{SCHEMA_EXPRESSION_PATTERN})\s*,\s*"
    rf"(?P<output>{SCHEMA_EXPRESSION_PATTERN})\s*\}}",
    re.DOTALL,
)
LOCAL_SCHEMA_PATTERN = re.compile(
    rf'\{{\s*"(?P<name>[A-Za-z0-9]+)"\s*,\s*'
    rf"(?P<input>{SCHEMA_EXPRESSION_PATTERN})\s*,\s*"
    rf"(?P<output>{SCHEMA_EXPRESSION_PATTERN})\s*\}}",
    re.DOTALL,
)

# ⚠️ ADJACENT RAW LITERALS ARE ONE SCHEMA. MSVC refuses a single string
# literal over 16380 bytes (C2026) but concatenates adjacent literals up to
# 64 KB, so a large schema is written as several R"json(...)json" pieces with
# only whitespace between them. Joining them here, newlines kept so reported
# line numbers do not move, makes every reader see what the compiler sees.
_ADJACENT_JSON_LITERALS = re.compile(r'\)json"\s*R"json\(')


def join_adjacent_json_literals(text):
    return _ADJACENT_JSON_LITERALS.sub(lambda match: "\n" * match.group(0).count("\n"), text)


CONSTANT_PATTERN = re.compile(
    r"(?:constexpr\s+)?const\s+char\s+(?P<name>[A-Za-z_]\w*)\[\]\s*=\s*"
    r'R"json\((?P<json>.*?)\)json"\s*;',
    re.DOTALL,
)
REGISTRY_NAME_PATTERN = re.compile(r'\{\s*"([A-Za-z0-9]+)"\s*,\s*&MakeRegisteredNativeCommand<')
LOCAL_VERB_PATTERN = re.compile(r'\{\s*"([A-Za-z0-9]+)"\s*,\s*DispatcherExecutionKind::')


class CatalogError(RuntimeError):
    """Raised when the C++ catalog cannot be extracted completely and exactly."""


@dataclass(frozen=True)
class Command:
    name: str
    implementation: str
    input_scheme: dict[str, Any]
    output_scheme: dict[str, Any]


@dataclass(frozen=True)
class Catalog:
    api_version: str
    definitions: dict[str, Any]
    commands: tuple[Command, ...]


def _load_json(text: str, label: str) -> dict[str, Any]:
    try:
        value = json.loads(text)
    except json.JSONDecodeError as error:
        raise CatalogError(f"unparseable JSON for {label}: {error}") from error
    if not isinstance(value, dict):
        raise CatalogError(f"schema for {label} must be a JSON object")
    return value


def _constants(source: str, path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for match in CONSTANT_PATTERN.finditer(source):
        name = match.group("name")
        if name in values:
            raise CatalogError(f"duplicate schema constant {name} in {path}")
        values[name] = match.group("json")
    return values


def _resolve_schema(expression: str, constants: dict[str, str], label: str) -> dict[str, Any]:
    raw_match = re.fullmatch(RAW_JSON_PATTERN, expression, re.DOTALL)
    if raw_match is not None:
        raw = raw_match.group(1)
    elif expression in constants:
        raw = constants[expression]
    else:
        raise CatalogError(f"missing or unsupported schema for {label}: {expression}")
    return _load_json(raw, label)


def extract_registry_commands(native_dir: Path) -> list[Command]:
    commands: list[Command] = []
    discovered_names: list[str] = []
    sources = {
        path: join_adjacent_json_literals(path.read_text(encoding="utf-8"))
        for path in sorted(native_dir.glob("*Commands.cpp"))
    }
    # A shared schema accessor returns a literal from its defining translation unit.
    getters = {}
    for path, source in sources.items():
        local = _constants(source, path)
        for name, constant in re.findall(r"const char\*\s+(\w+Schema)\s*\(\s*\)\s*\{\s*return (\w+);\s*}", source):
            if constant in local:
                getters[name + " ()"] = local[constant]
    for path, source in sources.items():
        discovered_names.extend(REGISTRY_NAME_PATTERN.findall(source))
        constants = {**getters, **_constants(source, path)}
        for match in REGISTRATION_PATTERN.finditer(source):
            name = match.group("name")
            commands.append(
                Command(
                    name=name,
                    implementation="native-registry",
                    input_scheme=_resolve_schema(match.group("input"), constants, f"{path.name}:{name} input"),
                    output_scheme=_resolve_schema(match.group("output"), constants, f"{path.name}:{name} output"),
                )
            )

    parsed_names = [command.name for command in commands]
    if parsed_names != discovered_names:
        missing = sorted(set(discovered_names) - set(parsed_names))
        raise CatalogError(f"registry rows were not fully parsed; missing: {missing}")
    _validate_unique_count(parsed_names, EXPECTED_REGISTRY_COMMANDS, "registry")
    return commands


def extract_local_commands(schemas_path: Path, verbs_path: Path) -> tuple[dict[str, Any], list[Command]]:
    source = schemas_path.read_text(encoding="utf-8")
    constants = _constants(source, schemas_path)
    definitions_match = re.search(r'kSchemaDefinitions\[\]\s*=\s*R"json\((.*?)\)json"', source, re.DOTALL)
    if definitions_match is None:
        raise CatalogError(f"missing shared definitions in {schemas_path}")
    definitions = _load_json(definitions_match.group(1), "shared definitions")

    table_match = re.search(
        r"constexpr\s+CommandSchema\s+schemas\[\]\s*=\s*\{(.*?)\n\};",
        source,
        re.DOTALL,
    )
    if table_match is None:
        raise CatalogError(f"missing dispatcher schema table in {schemas_path}")
    table = table_match.group(1)
    commands = [
        Command(
            name=match.group("name"),
            implementation="dispatcher-local",
            input_scheme=_resolve_schema(
                match.group("input"), constants, f"{schemas_path.name}:{match.group('name')} input"
            ),
            output_scheme=_resolve_schema(
                match.group("output"), constants, f"{schemas_path.name}:{match.group('name')} output"
            ),
        )
        for match in LOCAL_SCHEMA_PATTERN.finditer(table)
    ]
    schema_names = [command.name for command in commands]
    _validate_unique_count(schema_names, EXPECTED_LOCAL_COMMANDS, "dispatcher schema")

    verb_names = LOCAL_VERB_PATTERN.findall(verbs_path.read_text(encoding="utf-8"))
    _validate_unique_count(verb_names, EXPECTED_LOCAL_COMMANDS, "dispatcher verb")
    if set(schema_names) != set(verb_names):
        raise CatalogError(
            "dispatcher schemas and local verbs differ: "
            f"schemas-only={sorted(set(schema_names) - set(verb_names))}, "
            f"verbs-only={sorted(set(verb_names) - set(schema_names))}"
        )
    return definitions, commands


def _validate_unique_count(names: list[str], expected: int, label: str) -> None:
    duplicates = sorted({name for name in names if names.count(name) > 1})
    if duplicates:
        raise CatalogError(f"duplicate {label} commands: {duplicates}")
    if len(names) != expected:
        raise CatalogError(f"unexpected {label} command count: {len(names)} (expected {expected})")


def extract_catalog(repo_root: Path) -> Catalog:
    evp_root = repo_root / "AddOn" / "EvP"
    native_dir = evp_root / "Sources" / "AddOn" / "NativeCommands"
    registry = extract_registry_commands(native_dir)
    definitions, local = extract_local_commands(
        native_dir / "CommandSchemas.cpp",
        evp_root / "Sources" / "AddOn" / "Python" / "DispatcherVerbs.cpp",
    )
    commands = registry + local
    names = [command.name for command in commands]
    _validate_unique_count(names, EXPECTED_TOTAL_COMMANDS, "total")

    api_source = (evp_root / "Sources" / "PyPackage" / "evp" / "api.py").read_text(encoding="utf-8")
    version_match = re.search(r'^API_VERSION\s*=\s*"([^"]+)"', api_source, re.MULTILINE)
    if version_match is None:
        raise CatalogError("missing API_VERSION in evp/api.py")
    return Catalog(version_match.group(1), definitions, tuple(sorted(commands, key=lambda item: item.name)))


def build_document(catalog: Catalog) -> dict[str, Any]:
    registry_count = sum(command.implementation == "native-registry" for command in catalog.commands)
    local_count = sum(command.implementation == "dispatcher-local" for command in catalog.commands)
    return {
        "metadata": {
            "title": "Tapioca API V2",
            "apiVersion": catalog.api_version,
            "namespace": "Tapioca",
            "schemaDialect": "JSON Schema",
            "counts": {
                "nativeRegistry": registry_count,
                "dispatcherLocal": local_count,
                "total": len(catalog.commands),
            },
            "sources": [
                "AddOn/EvP/Sources/AddOn/NativeCommands/*Commands.cpp",
                "AddOn/EvP/Sources/AddOn/NativeCommands/CommandSchemas.cpp",
                "AddOn/EvP/Sources/AddOn/Python/DispatcherVerbs.cpp",
            ],
        },
        "definitions": catalog.definitions,
        "commands": [
            {
                "name": f"Tapioca.{command.name}",
                "implementation": command.implementation,
                "inputScheme": command.input_scheme,
                "outputScheme": command.output_scheme,
            }
            for command in catalog.commands
        ],
    }


def _type_label(schema: Any) -> str:
    if not isinstance(schema, dict):
        return "unknown"
    if "$ref" in schema:
        return str(schema["$ref"]).rsplit("/", 1)[-1].lstrip("#") or "reference"
    if "const" in schema:
        return json.dumps(schema["const"], ensure_ascii=False)
    if "enum" in schema:
        return " | ".join(json.dumps(value, ensure_ascii=False) for value in schema["enum"])
    schema_type = schema.get("type", "value")
    if schema_type == "array":
        return f"{_type_label(schema.get('items', {}))}[]"
    return str(schema_type)


def _schema_columns(schema: dict[str, Any]) -> tuple[str, str]:
    properties = schema.get("properties", {})
    if not isinstance(properties, dict):
        properties = {}
    required = set(schema.get("required", []))
    alternatives = schema.get("oneOf", schema.get("anyOf", []))
    conditional = {name for branch in alternatives if isinstance(branch, dict) for name in branch.get("required", [])}
    required_items = [f"`{name}`: {_type_label(value)}" for name, value in properties.items() if name in required]
    if alternatives:
        groups = [
            " + ".join(f"`{name}`" for name in branch.get("required", []))
            for branch in alternatives
            if isinstance(branch, dict) and branch.get("required")
        ]
        if groups:
            required_items.append("one of: " + " OR ".join(groups))
    optional_items = [
        f"`{name}`: {_type_label(value)}"
        for name, value in properties.items()
        if name not in required and name not in conditional
    ]
    return _cell(required_items), _cell(optional_items)


def _cell(items: list[str]) -> str:
    if not items:
        return "-"
    return "<br>".join(items).replace("|", "\\|")


def _output_column(schema: dict[str, Any]) -> str:
    alternatives = schema.get("oneOf", schema.get("anyOf", []))
    if alternatives:
        variants = [_output_column(branch) for branch in alternatives if isinstance(branch, dict)]
        return " OR ".join(variants)
    properties = schema.get("properties", {})
    if not isinstance(properties, dict) or not properties:
        return _type_label(schema)
    required = set(schema.get("required", []))
    return _cell(
        [f"`{name}{'' if name in required else '?'}`: {_type_label(value)}" for name, value in properties.items()]
    )


def render_markdown(catalog: Catalog) -> str:
    lines = [
        "# Tapioca API V2",
        "",
        f"API version: `{catalog.api_version}`. Canonical namespace: `Tapioca.*`.",
        "Generated from the native C++ registry and dispatcher-local schema table.",
        "In Output, `?` marks a property not listed as required by its schema.",
        "",
        "| Call | Required Inputs | Optional Inputs | Output |",
        "|---|---|---|---|",
    ]
    for command in catalog.commands:
        required, optional = _schema_columns(command.input_scheme)
        lines.append(
            f"| `Tapioca.{command.name}` | {required} | {optional} | {_output_column(command.output_scheme)} |"
        )
    return "\n".join(lines) + "\n"


def generate(repo_root: Path, output_dir: Path | None = None) -> tuple[Path, Path]:
    catalog = extract_catalog(repo_root)
    destination = output_dir or repo_root / "dist"
    destination.mkdir(parents=True, exist_ok=True)
    json_path = destination / "TAPIOCA-API-V2.json"
    markdown_path = destination / "TAPIOCA-API-V2.md"
    json_path.write_text(
        json.dumps(build_document(catalog), indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    markdown_path.write_text(render_markdown(catalog), encoding="utf-8", newline="\n")
    return json_path, markdown_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    default_root = Path(__file__).resolve().parents[3]
    parser.add_argument("--repo-root", type=Path, default=default_root)
    parser.add_argument("--output-dir", type=Path)
    args = parser.parse_args(argv)
    try:
        json_path, markdown_path = generate(args.repo_root.resolve(), args.output_dir)
    except (CatalogError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    print(f"Wrote {EXPECTED_TOTAL_COMMANDS} commands to {json_path}")
    print(f"Wrote contract table to {markdown_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
