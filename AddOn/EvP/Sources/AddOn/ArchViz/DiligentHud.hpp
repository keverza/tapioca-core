#ifndef EVP_ARCHVIZ_DILIGENTHUD_HPP
#define EVP_ARCHVIZ_DILIGENTHUD_HPP

// ArchViz/DiligentHud — the Dear ImGui panel over the Diligent viewport.
//
// WHY IT EXISTS. Every question the viewport has raised so far -- is the sun
// reaching the shader, did the shadow map get fitted, how many elements have
// arrived, which debug view is on -- has been answered by running a Python
// command, reading a log, changing a parameter and running it again. That is a
// thirty-second loop for a question the renderer can answer in the corner of the
// frame it is already drawing, and it is why the debug views were nearly
// impossible to compare: by the time the second one is on screen the first is a
// memory.
//
// ⚠️ IT OWNS THE IMGUI CONTEXT AND THEREFORE MUST BE A SINGLE INSTANCE PER
// THREAD. ImGui keeps its state in a thread-global current context; the bgfx
// viewer has its own (ImGuiBgfx), and the two must never run at once. They
// cannot today -- one viewer at a time -- and if that ever changes, this is the
// thing that breaks silently rather than loudly.
//
// ⚠️ RENDER THREAD ONLY, like everything else in the Diligent viewport.
//
// ⚠️ NO ImGuiImplWin32. Input comes from the same InputRingBuffer +
// PollHardwareInput pair the camera reads, because the viewport's HWND is a DG
// palette child whose messages the palette already pumps -- installing a second
// WndProc hook over it is how two input paths start disagreeing about whether
// the mouse is down. The cost is that ImGui gets mouse and modifiers but no text
// entry, which a diagnostic HUD does not need.

#include "ArchViz/AnalysisPath.hpp"
#include "ArchViz/AnalysisProfile.hpp"
#include "ArchViz/AnalysisLiveRerun.hpp"
#include "ArchViz/AnalysisTabs.hpp"
#include "ArchViz/DiligentHudCaptureFrame.hpp"
#include "ArchViz/DiligentScene.hpp"          // ElementInfo, for the hover callout
#include "ArchViz/DiligentViewportTarget.hpp" // SurfaceMode, for UpdateAndDrawModelOverlays
#include "ArchViz/GradientLibrary.hpp"
#include "ArchViz/PlantingHudModel.hpp"
#include "ArchViz/SunPathMoment.hpp"
#include "ArchViz/SunPathBand.hpp"
#include "ArchViz/StartupAntiAliasing.hpp"
#include "ArchViz/SunPathLabels.hpp"
#include "ArchViz/TraceAnnotationLayer.hpp"
#include "SunStudy/SunStudyPointProfile.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Diligent {
struct ITextureView;
struct IDeviceContext;
struct IRenderDevice;
struct ISwapChain;
} // namespace Diligent

namespace evp::sunstudy {
struct LimitReportInputs;
}

namespace geomsrv {
namespace archviz {

struct InputSnapshot;
struct DiligentSceneStats;
struct SunStudyAtlasUpload;
struct SunPathSceneGeometry; // ArchViz/SunPathScene.hpp
namespace planting {
struct PlantingSchemeGeometry; // ArchViz/PlantingSchemeScene.hpp
}
namespace surfacetakeoff {
struct ShotTable; // ArchViz/SurfaceTakeoffShot.hpp
}

// What the HUD shows, and what the user can change from it. The viewport owns
// one of these and reads it back after Draw.
// A timeline's playback (DrawSunStudyTimeline): one step every base interval
// divided by `speed`, wrapping when `loop`.
// Inner Sunstudy view index: single-shadow tint plus exact obstruction parts.
constexpr int kSunObstructionView = 5;

struct HudTimeline {
    bool playing = false;
    float speed = 1.0f;
    double playedAt = 0.0;
    bool loop = true;
};

struct HudState {
    // Set by the viewport before Draw.
    double fps = 0.0;
    uint64_t frames = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string adapter;
    std::string backend; // "d3d11" or "d3d12" (RE51.D2)
    // OFF by default.
    //
    // ⚠️ THIS IS AN EXPERIMENT, NOT A FEATURE, AND THE OVERLAY IS NOT THE PLACE
    // TO LEAVE ONE RUNNING. The interaction lab was on by default while it was
    // the thing being looked at; now that the overlay's job is to show a graph's
    // PREVIEW over the model, a panel of unrelated ImGui nodes sitting on top of
    // the building is the first thing a user sees and the last thing they
    // expected. The checkbox in the HUD still turns it on for whoever is
    // measuring it.
    bool showGraphInteractionLab = false;
    // The TapiocaUI widget gallery (TapiocaUI/Demo/WidgetGallery.hpp), opened from the Debug
    // tab: every HUD control on one page, the reference a change of look is checked against.
    bool showWidgetGallery = false;
    bool graphInteractionFastPath = false;
    bool graphInteractionActive = false;
    uint32_t frameLatency = 0;

    // Production scene-text visual acceptance, controlled in the main-menu
    // viewer and drawn by SceneTextLayer rather than ImGui's font atlas.
    bool showSceneTextLiveCheck = false;
    bool showSceneTextPlacementCheck = false;
    float sceneTextCheckSizePixels = 24.0f;
    bool showSceneTextOcclusionCheck = false;
    float sceneTextOcclusionAnchor[3] = { 0.0f, 0.0f, 1.0f };
    float sceneTextOcclusionSpacingMetres = 0.35f;
    uint64_t sceneTextLabels = 0;
    uint64_t sceneTextGlyphs = 0;
    uint64_t sceneTextAtlasBytes = 0;
    uint32_t sceneTextAtlasWidth = 0;
    uint32_t sceneTextAtlasHeight = 0;
    uint32_t sceneTextAtlasPages = 0;
    uint32_t sceneTextPendingGlyphs = 0;
    uint64_t sceneTextStagingBytes = 0;
    uint64_t sceneTextAtlasMisses = 0;
    uint64_t sceneTextAtlasUploads = 0;
    uint64_t sceneTextAtlasUploadFailures = 0;
    uint64_t sceneTextAtlasEvictions = 0;
    uint64_t sceneTextAtlasRejected = 0;
    uint64_t sceneTextAtlasGenerationFailures = 0;
    uint64_t sceneTextGenerationMicroseconds = 0;
    uint64_t sceneTextUploadMicroseconds = 0;
    uint64_t sceneTextDrawCalls = 0;

    // Set by the HUD, read by the viewport. `debugView` mirrors
    // DiligentDebugView; the HUD is a SECOND way to set it, alongside the
    // command's parameter, and the two must not fight -- see DiligentHud.cpp.
    int debugView = 0;
    // ⚠️ THE SUN OVERRIDE IS A MEASURING INSTRUMENT, not a lighting control. The
    // viewport's sun did not match Archicad's 3D window, and the two readings of
    // Archicad's `sunAngXY` (CCW from +X, or from PROJECT NORTH) differ by
    // exactly the project's north -- invisible when north is zero, and plausible
    // either way. Dragging the azimuth until the shadows agree is the only way to
    // find out which, and it takes one run instead of one rebuild per guess.
    bool sunOverride = false;
    float sunAzimuthDegrees = 135.0f;
    float sunAltitudeDegrees = 45.0f;
    bool wantsMouse = false; // ⚠️ ASK THIS BEFORE THE CAMERA READS THE MOUSE

    // SceneRenderMode as an int, for the same reason `debugView` is: this struct
    // crosses no seam, but keeping the two knobs the same shape means the
    // HUD-versus-command reconciliation in the frame loop is one pattern rather
    // than two.
    int renderMode = 0;
    // ⚠️ 1 IS "NO SUBDIVISION", AND IT IS THE DEFAULT. The slider's floor is 1
    // rather than 0 because this number is a HARDWARE TESSELLATION FACTOR, and a
    // factor of 0 tells the tessellator to CULL the patch -- the wireframe would
    // vanish, not simplify. 1 means "leave each edge as one segment", which is
    // what "no extra subdivisions" asks for.
    //
    // It was 4. The subdivisions buy nothing on this content: the wire pass masks
    // the internal triangulation edges and keeps the tessellator's NEW interior
    // ones, so raising the factor adds lines that are not in the model -- which is
    // the opposite of what the overlay's wireframe is for. Outlines only, by
    // default; the slider is still there for anyone who wants the interior grid.
    int wireTessellation = 1;
    float wireLineWidth = 1.25f;
    // The wireframe's colour, sRGB 0xRRGGBBAA; the default is kWireframeColor.
    uint32_t wireRgba = 0x1AD9FFBFu;
    // The sun study's hours range -- the web study's "direct sun hours shown"
    // range. Surfaces outside it are drawn neutral. 24 hours is the open top.
    // ⚠️ HUD-ONLY: no command sets it, so nothing is reconciled per frame.
    float sunFilterLo = 0.0f;
    float sunFilterHi = 24.0f;
    bool sunLowBlue = false;
    float sunBlueThreshold = 2.5f;
    // The hours view's display postprocess (PLAT-RE156): the viewer's current
    // sun shadows over the analysis colour, and the smooth / stepped gradient.
    // Stepped is the default (#102), at kSunBandsDefault (10) bands: one per
    // hour with the open band at 9 h+; the edges are the legend's grips. None
    // of it re-runs a study.
    bool sunShadowOverlay = false;
    // Their colours, 0xRRGGBBAA sRGB, from the inline swatches beside each toggle.
    uint32_t sunShadowRgba = 0x00000073u; // black at 45%
    uint32_t sunLowSunRgba = 0x1F5FD1FFu;
    // The shadow views' colours (#116), 0xRRGGBBAA sRGB, defaults
    // ArchViz/SunStudyPreview.hpp's: Single Shadow's sunlit / shadowed and
    // Morning / evening's sunlit / morning / evening. Display only.
    uint32_t sunSingleLitRgba = 0xEDE8DBFFu;
    uint32_t sunSingleShadowedRgba = 0x4770CCFFu;
    uint32_t sunAmPmSunlitRgba = 0xE8E8E6FFu;
    uint32_t sunAmPmMorningRgba = 0x796AB1FFu;
    uint32_t sunAmPmEveningRgba = 0xDF9792FFu;
    bool sunGradientStepped = true;
    int sunBandCount = 10;
    float sunBandEdges[11] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f, 10.0f };
    // The hours colours: a gradient library id (#102), the warm sunlight preset
    // (kSunRampDefaultPreset) unless the user picks another. Display only.
    std::string sunGradientPreset = "sun-hours-classic";
    bool sunGradientFlipped = false; // the preset end for end
    // The user's own stops, when sunGradientPreset is kCustomGradientId.
    std::vector<overlaylayers::ColourStop> sunGradientCustom;
    // The camera preview and the three screenshot entries share one render-thread
    // request. Exposed surfaces pins the measured area table for its strip.
    viewerhud::CaptureFrame captureFrame;
    ScreenshotRect captureRegions[3]; // perspective, orthographic orbit, top
    bool captureTopView = false;
    int sunShotPreset = 1;
    bool sunShotRequested = false;
    bool sunShotBusy = false;
    bool sunShotFailed = false;
    std::string sunShotResult;
    int shotKind = kShotSunStudy;
    std::shared_ptr<const surfacetakeoff::ShotTable> exposedShot;
    bool ScreenshotCleanView () const
    {
        return captureFrame.active || sunShotBusy;
    }
    int ScreenshotKind () const
    {
        return captureFrame.active ? captureFrame.kind : shotKind;
    }
    float sunTimeFrom = 0.0f;
    float sunTimeTo = 24.0f;
    // The hover INSPECTOR: 0 off, 1 a tooltip at the cursor, 2 a line in the
    // panel. It reports the study's value under the cursor -- the same cell the
    // tint drew there (SunStudy/SunStudyReading.hpp).
    int sunInspect = 1;
    // What it found, written by ServiceSunStudyInspector each frame.
    // readingState: 0 nothing under the cursor, 1 measured, 2 not measured
    // (context, ignored, below the grid), 3 the study is computing, 4 the
    // cursor ray never met the element the GPU pick says is under the cursor.
    int sunReadingState = 0;
    double sunReadingHours = 0.0;
    double sunReadingDaylight = 0.0;
    size_t sunReadingSample = SIZE_MAX; // the sample the reading came from
    std::string sunReadingStudy;        // provenance: do not relabel it under a newly shown study
    // The shown study is a period (#152): its hours are a mean a day over
    // sunPeriodDays represented days, and the shadow views scrub one traced day.
    // The run panel publishes the runner's finished period (sunPeriodStudyId,
    // empty otherwise); the study panel compares it with the study on screen.
    std::string sunPeriodStudyId;
    // The period's view (#152): 0 direct sun, 1 possible, 2 lost to
    // obstruction, 3 sun access, 4 days at or above a threshold; the month on
    // screen (0 the whole period) and its player; the threshold's edge index.
    int sunPeriodQuantity = 0;
    int sunPeriodMonth = 0;
    int sunPeriodThreshold = 3; // 2:00 h
    HudTimeline sunPeriodPlay;
    // Each quantity keeps its own colours, so switching tells them apart; the
    // person's choice for one is remembered when they come back to it.
    std::string sunPeriodPresets[5] = { "sun-hours-classic", "annual-sun-exposure", "harm", "cividis", "benefit" };
    int sunPeriodPresetsFor = 0; // which quantity sunGradientPreset currently belongs to
    // How the player steps (#152): 0 every step of every kept day, 1 one clock
    // time through the kept days, 2 day by day, 3 month by month. 0-2 need a
    // run that kept its days. sunPeriodDay/Step index the kept days and their
    // steps; sunPeriodClock is the fixed hour, minutes after midnight.
    int sunPeriodPlayMode = 3;
    int sunPeriodDay = 0, sunPeriodStep = 0;
    int sunPeriodClock = 12 * 60;
    int sunShadowMonth = 0, sunShadowDay = 0; // the period Shadows view's day; 0 until first shown
    bool sunPeriodProfile = false;            // re-trace the study point for its grid and detailed playback
    bool sunPeriodSeasons = false;            // display-only winter/spring/summer/autumn clocks from that profile
    // Independent of the whole-map player: 0 every step, 1 fixed clock time,
    // 2 day by day. These index the re-traced point profile, not kept map days.
    HudTimeline sunPointPlay;
    int sunPointPlayMode = 0;
    int sunPointPlayDay = 0, sunPointPlayStep = -1;
    int sunPointPlayClock = 12 * 60;
    double sunPointPlayFrom = 0.0, sunPointPlayTo = 1440.0; // clock-brushed every-step slice
    // The STUDY POINT (#152): placed from the view's right-click menu on a
    // measured surface, snapped to the nearest sample, a sphere whose radius
    // takes in the cells around it; the panel's diagrams are their mean.
    // `sunPointSamples` are recomputed when the study or the radius changes.
    bool sunPointPlaced = false;
    double sunPointAt[3] = {};     // as clicked
    double sunPointCentre[3] = {}; // snapped to the nearest sample
    float sunPointRadius = 0.0f;   // metres; 0 the one snapped cell
    // Lifted above the surface (a person's eye, 1.8 m): traced as a point in
    // the air instead of the surface cells; clamped below anything overhead.
    float sunPointHeight = 0.0f;
    std::string sunPointStudy; // the study the point was last resolved against, for the grip
    bool sunPointDragging = false;
    // Armed from the panel's Place point button (#168): the next left click on
    // the scene places the point there and keeps dragging it until release.
    // Right click, another tab or a lost study disarms it.
    bool sunPointPlacing = false;
    bool sunPointScreenValid = false; // the 2D grip, projected last frame
    float sunPointScreen[2] = {};
    std::string sunPointLiftedFor; // "<study>|<version>|<at>|<height>"
    evp::sunstudy::PointDay sunPointLiftedDay;
    bool sunPointLiftedReady = false;
    double sunPointLifted[3] = {};
    double sunPointLiftedHeight = 0.0; // as used
    bool sunPointLiftedClamped = false;
    std::vector<size_t> sunPointSamples;
    std::string sunPointSamplesFor; // "<study>|<radius>" they were found for
    // Without a placed point, the last measured hover remains available while
    // the pointer crosses into the panel to use its clock.
    std::string sunHoverDayStudy;
    size_t sunHoverDaySample = SIZE_MAX;
    // Where that latched cell was hovered, so the Obstruction view can pin it
    // with one click instead of a right-click on the model (#167).
    bool sunHoverDayPointValid = false;
    double sunHoverDayPoint[3] = {};
    // The radial day is immutable for one displayed result + ordered cell set.
    // Cache it instead of re-reading every cell through FFI on every frame.
    std::string sunPointDayStudy;
    std::vector<size_t> sunPointDaySamples;
    uint64_t sunPointDayVersion = 0;
    evp::sunstudy::PointDay sunPointDay;
    bool sunPointDayReady = false;
    uint64_t sunPointDayReads = 0; // observable proof that a still clock does no retrace/read
    // Single-day exact obstruction: 3 the solar cut (the default), 2 whole day
    // (timed parts coloured by their shadow hour). 1, the one clock step, is
    // no longer offered (#168): the solar cut's Shadow at clock shows it.
    int sunObstructionMode = 3;
    // The solar cut's slice (minutes; to <= from: not yet chosen) and the grip
    // being dragged on the diagram's pink arc (0 none, 1 from, 2 to, 3 the arc
    // itself, moved whole: sunCutGrabOffset minutes ahead of its start).
    double sunCutFrom = 0.0, sunCutTo = 0.0;
    int sunCutGrip = 0;
    double sunCutGrabOffset = 0.0;
    // The right-click menu's target: the measured point under the cursor.
    bool sunPointMenuValid = false;
    double sunPointMenuAt[3] = {};
    // Hover readings of a measured surface also carry the hit point.
    bool sunReadingPointValid = false;
    double sunReadingPoint[3] = {};
    // The sun path preview (#152): Archicad's sun arcs over the model for the
    // run form's date, the solstices and the equinox, and the hour analemmas.
    bool sunPathShown = false;
    float sunPathScale = 1.0f; // display-only dome and ground-compass scale, 0.25x to 4x
    // Read-only exact-analysis display. Never owns a slider, run form or sun override.
    sunstudyhud::SunPathStudyDay sunPathDay;
    std::shared_ptr<const sunstudyhud::SunPathPeriodData> sunPathPeriod;
    SunPathSyncSource sunPathSyncSource = SunPathSyncSource::None;
    SunPathMoment sunPathHover, sunPathPointMoment;
    int sunPathHoverFrame = -1, sunPathMapFrame = -1, sunPathShadowFrame = -1, sunPathPointFrame = -1;
    int sunPathBandHoverFrame = -1;
    SunPathBandCache sunPathBand;
    SunPathBandScreenCache sunPathBandScreens; // per-view projection cache, rebuilt only when the view moves
    // The depth-tested scene geometry (#179), rebuilt only when what it draws
    // changes. `sunPathSceneKey` is this frame's: 0 hides the scene channel.
    std::shared_ptr<const SunPathSceneGeometry> sunPathScene;
    uint64_t sunPathSceneKey = 0, sunPathSceneBuilt = 0;
    // The Planting tab's placed scheme (#278), built when the scheme changes.
    // The HUD publishes `plantingSchemeSceneKey` each frame the tab is open; the
    // frame loop draws it and consumes it, so leaving the tab hides the markers.
    std::shared_ptr<const planting::PlantingSchemeGeometry> plantingSchemeScene;
    uint64_t plantingSchemeSceneKey = 0, plantingSchemeSceneBuilt = 0;
    // The Fit tab's envelope at the cursor, apart, so a hover rebuilds only it.
    std::shared_ptr<const planting::PlantingSchemeGeometry> plantingEnvelopeScene;
    uint64_t plantingEnvelopeSceneKey = 0, plantingEnvelopeSceneBuilt = 0;
    // The sunpath's words (#182), world-anchored, drawn by the scene text pass
    // with depth; `sunPathSceneText` is that pass's readiness, set before the
    // HUD each frame. False: the HUD draws them itself, unoccluded.
    std::vector<SunPathLabelSpec> sunPathLabels;
    bool sunPathSceneText = false;
    std::string sunPathBandNote;
    std::string sunPathHoverText; // the exact text sent to the sun or band-fallback hover
    bool sunPathMarkerValid = false;
    float sunPathMarker[2] = {}; // the sun disc, projected last frame
    int sunPathMinute = -1;
    float sunPathDirection[3] = { 0.0f, 0.0f, 1.0f };
    // The shown single-day study's date (yyyymmdd), never a pending picker date.
    std::string sunShownDateFor;
    int sunShownDate = 0;
    bool sunShowsPeriod = false;
    double sunPeriodDays = 0.0;
    std::string sunPeriodLabel, sunPeriodCarrierDate;
    bool sunPeriodEstimate = false;
    // What a period map shows, in the panel's words: quantity, unit and frame
    // ("Sun access, % of possible -- March (31 days)"). Set by the period view
    // each frame, empty on a single-day study; the screenshot legend's title.
    std::string sunMapTitle;
    int sunReadingRole = -1; // ElementRole, or -1 when unknown
    bool sunReadingNearest = false;
    // The read sample's lit flags, a byte per step (1 lit): WHEN it was in
    // shadow, for the shadow views' hover (#116). Empty when not measured.
    std::vector<uint8_t> sunReadingLit;
    int sunCutReadingMinute = -1; // exact won-surface hover, independent of the model's GPU pick
    // When the cut lights the hovered place: ascending [from, to) clock-minute
    // runs, for "+1 h 15 min here, 10:30-11:45" in the panel and the tooltip.
    std::vector<std::array<double, 2>> sunCutReadingRuns;
    // Solar cut: the study's sun hours under the cut (true), so the gain reads
    // against the whole day, or the single shadow at the clock step (false).
    bool sunCutShowsHours = true;
    // Over the hours map, each its own layer: the study cells the cut changes,
    // in the hours they would read after it, and their merged outline.
    bool sunCutShowsCells = true;
    bool sunCutShowsOutline = true;
    // Over the clock shadow: the exact won-lit surface shaded by the minutes it
    // gains, or only what it lights at the day diagram's clock step.
    bool sunCutShowsGain = true;
    bool sunCutStepOnly = false;
    // Their colours (#168), DISPLAY ONLY. An empty preset: the cells take the
    // hours map's gradient, the lit surface its pale yellow to deep amber.
    std::string sunCutCellsPreset, sunCutGainPreset;
    std::vector<overlaylayers::ColourStop> sunCutCellsCustom, sunCutGainCustom;
    bool sunCutCellsFlipped = false, sunCutGainFlipped = false;
    uint32_t sunCutOutlineRgba = 0x000000FFu; // kSolarCutCellsEdgeRgba, black
    uint32_t sunCutLitEdgeRgba = 0xD08A10FFu; // kSolarCutWonEdgeRgba
    uint32_t sunCutStepRgba = 0xFFE27AB0u;    // kSolarCutWonRgba
    // The hovered study cell's whole-day hours before and after the cut; -1
    // when the cut does not change it.
    float sunCutCellBefore = -1.0f, sunCutCellAfter = -1.0f;
    // The VIEW the HUD shows over the commanded one: an index into the
    // section's view list, 0 = "as shown" (follow the command). Reset to 0
    // when the COMMANDED mode changes -- the command wins only when it changes.
    int sunView = 0;
    uint32_t sunSeenCommandedMode = 0xffffffffu;
    // The single shadow's step; -1 until a study arrives, then solar noon.
    int sunStep = -1;
    // Active radial-clock drag, in clock minutes. Only one clock is shown.
    bool sunClockBrushActive = false, sunClockBrushDragged = false;
    double sunClockBrushFrom = 0.0, sunClockBrushTo = 0.0;
    uint32_t sunClockBrushId = 0;
    int sunClockBrushFrame = -1;
    bool sunPlaying = false;
    double sunPlayedAt = 0.0;
    float sunPlaySpeed = 1.0f;
    bool sunPlayLoop = true;
    uint32_t sunStepCount = 0; // mirrored from the scene, for SunStudyViewOf
    // The multiple-shadows interval: an index into the section's list, 0 = every
    // step (the study's own timestep), the last = AM / PM. 1 hour by default, as
    // on the web page.
    int sunFanInterval = 5; // duration-weighted morning / evening by default
    int sunStudyTimestepMinutes = 0;
    std::vector<uint16_t> sunStepMinutes; // mirrored from the scene
    uint32_t sunNoonStep = 0;             // mirrored, the AM / PM split
    float sunQuantumHours = 0.25f;        // mirrored, the hours one step stands for

    // "Run sun study" (DiligentHudSunRun.cpp): the palette command's inputs.
    int sunRunYear = 2026, sunRunMonth = 3, sunRunDay = 21;
    // What is traced (#152): 0 the single day above, 1 a period from it to
    // sunRunToMonth/Day of the same year, 2 the whole year. Periods are Preview
    // (a middle day per month, weighted) unless sunRunDailyResolved.
    int sunRunPeriod = 0;
    int sunRunToMonth = 9, sunRunToDay = 23;
    bool sunRunDailyResolved = false;
    // Keep every traced day's whole-map bits in RAM for playback (not a file).
    bool sunRunKeepDays = false;
    // The time slice, every mode: whole hours, the end exclusive.
    int sunRunHourFrom = 0, sunRunHourTo = 24;
    bool sunRunBusy = false;
    bool sunRunWasCancelling = false;
    bool visibilityCancelRequested = false;
    int sunRunTimestep = 2;  // stop index into 5 / 10 / 15 / 20 / 30 minutes
    float sunRunGrid = 1.0f; // cell size, metres
    int sunRunPreset = 0;
    int sunRunBackend = 0; // 0 CPU, 1 GPU; kept across runs, never changed by one
    std::vector<std::string> sunRunContext;
    std::vector<std::string> sunRunIgnored;
    // The analysis cylinder; its centre/radius are seeded from the scene once.
    bool sunRunBounded = false;
    bool sunRunShowBounds = true;
    bool sunRunSelected = false;
    bool sunRunContourPressed = false;
    bool sunRunBoundsSeeded = false;
    bool sunRunPickingCentre = false;
    // The cylinder's gumball drag (DiligentHudSunRun.cpp): axis 0/1 an arrow,
    // 3 the plan disc, 4 the radius grip.
    bool sunRunDragging = false;
    int sunRunDragAxis = -1;
    int sunRunHotGrip = -1;
    double sunRunDragPoint[3] = { 0.0, 0.0, 0.0 };
    double sunRunDragParameter[3] = { 0.0, 0.0, 0.0 };
    double sunRunCentre[2] = { 0.0, 0.0 };
    float sunRunRadius = 50.0f;
    double sunRunFloor = 0.0; // world Z of the placement and handle plane
    std::string sunRunSubmitError;

    // Exclusive Analysis / Context / Focus roles. Point mode replaces Analysis
    // with one placed view cone and displays the gradient on Focus instead.
    // Context lives in the viewpoint settings, shared with the Viewpoint tab.
    std::vector<std::string> visibilitySelection;
    std::vector<std::string> visibilityFrom;
    std::vector<std::string> visibilityTo;
    int visibilityOrigin = 0; // 0 surfaces, 1 placed point
    float visibilityGrid = 2.0f;
    int visibilityAimPoints = 32;
    float visibilityConeDegrees = 90.0f;
    std::string visibilitySubmitError;
    // The point is the viewpoint's (one gumball for both tabs); the cone's aim and
    // the point a shown result was run from are point visibility's own.
    double visibilityDirection[3] = { 1.0, 0.0, 0.0 }; // the cone's bearing when it has no target
    // Point visibility: a cone aimed at a target, or a sphere cut to a band of
    // elevations. The target follows Focus's centre until it is moved.
    int visibilityView = 0; // 0 view cone, 1 view sphere
    double visibilityTarget[3] = { 0.0, 0.0, 0.0 };
    bool visibilityTargetSet = false;
    bool visibilityTargetEdited = false;
    std::string visibilityTargetFollowKey;  // the capture and Focus the target last followed
    float visibilitySkyDegrees = 90.0f;     // sphere: the highest elevation seen
    float visibilityGroundDegrees = -90.0f; // sphere: the lowest
    std::string visibilityLiveKey;          // the inputs of the last point run submitted
    // Surface visibility follows its inputs after its first run: a model edit or a
    // changed setting re-runs it (AnalysisLiveRerun.hpp). Off, a change clears it.
    bool visibilityLiveUpdate = true;
    liverun::Follow visibilitySurfaceFollow;
    // The analysis shading's colours, 0xRRGGBBAA, set by the tabs' pickers.
    uint32_t visibilityLowRgba = 0xB84E45FFu;  // not visible
    uint32_t visibilityHighRgba = 0x4B8358FFu; // visible
    // Or a gradient library preset across not visible .. visible (#102); empty: the two colours.
    std::string visibilityGradientPreset;
    std::vector<overlaylayers::ColourStop> visibilityGradientCustom; // kCustomGradientId's stops
    bool visibilityGradientFlipped = false;
    uint32_t viewpointFillRgba = 0xF5C44F80u;
    uint32_t viewpointEdgeRgba = 0xE1A428E6u;    // where a ray reached the radius; the guide circle
    uint32_t viewpointBlockedRgba = 0xEC6240F0u; // where Context stopped it
    // Which Analysis tab has the focus; only its result is shown (AnalysisTabs.hpp).
    analysistabs::Focus analysisFocus;
    // The Planting tab (#278 Stage 1C): its form, run queue and colours.
    planting::PlantingHud planting;
    // What each tint tab (sun, surface, point) last showed, matching
    // analysisFocus.keptStudy, to put back when the tab is opened again.
    std::shared_ptr<const SunStudyAtlasUpload> analysisKept[analysistabs::kTabCount];
    bool viewpointPlacing = false; // the next model click places the shared point
    bool viewpointPlacementMiss = false;
    double viewpointRadiusRange = 0.0; // the radius slider's top; 0 until first drawn
    bool viewpointRadiusHeld = false;
    // Clicking a model element adds it to Context, or removes it (Viewpoint tab).
    bool viewpointPickingContext = false;
    bool viewpointOwnsMouse = false;
    bool viewpointDragging = false;
    int viewpointDragAxis = -1;
    int viewpointHotPart = -1;   // the gumball part under the cursor or dragged (HitGumball's numbering)
    int viewpointDragHandle = 0; // 0 the shared point, 1 the target
    int viewpointHotHandle = 0;
    // Only the selected handle shows its gumball; the other is a marker a click
    // selects. -1: neither, after a click off both.
    int viewpointActiveHandle = 0;
    bool viewpointPressedOff = false; // pressed off every handle: a release in place deselects
    float viewpointPressAt[2] = {};
    bool viewpointPlacingTarget = false; // the next model click places the target
    // Field of view: its bearing follows the target (shared with point visibility's cone).
    bool viewpointFaceTarget = false;
    // A Polyline from Archicad the shared point travels along (Point visibility and
    // Viewpoint), and the point's place on it (0..1 of its length).
    std::shared_ptr<const analysispath::Path> analysisPath;
    uint64_t analysisPathSerial = 0; // the last AnalysisPathSource import taken
    bool analysisPathGone = false;   // deleted in Archicad: kept, no longer followed
    double analysisPathPolled = 0.0; // steady-clock seconds of the last stamp check
    std::string analysisPathError;
    float analysisPathAt = 0.0f;
    // The point's height above the path, a Bezier profile by station, kept on the
    // Polyline as metadata; edited on the path's profile canvas.
    analysisprofile::Profile analysisProfile;
    bool analysisProfileDirty = false;     // edited since it was read or saved
    int analysisProfileAnchor = -1;        // the selected anchor, or -1
    int analysisProfileDrag = -1;          // anchor * 3 + part (0 anchor, 1 out handle, 2 in handle)
    float analysisProfileZ[2] = {};        // the canvas's height range, held while dragging
    double analysisProfileClickAt = -1.0;  // ImGui time of the last press on empty canvas
    float analysisProfileClickPos[2] = {}; // and where it was
    uint64_t analysisProfileSaveSerial = 0;
    uint64_t analysisProfileEdits = 0;  // edits made, so a save names the one it stored
    uint64_t analysisProfileSaving = 0; // `analysisProfileEdits` when the last save was asked for
    std::string analysisProfileNote;
    bool viewpointAlongPath = false;  // a field of view looks the way the path runs
    uint64_t viewpointBakeSerial = 0; // the last ViewpointBake outcome taken
    std::string viewpointBakeNote;
    uint64_t viewpointSeenRevision = 0;
    double viewpointDragPoint[3] = {}, viewpointDragParameter[3] = {};
    float annotationTextHeightMetres = 0.18f;
    float annotationDimensionOffsetMetres = 0.25f;
    float annotationWitnessStartGapMetres = 0.02f;
    float annotationWitnessOverhangMetres = 0.04f;
    float annotationHideBelowPixels = 10.0f;
    float annotationCapAbovePixels = 36.0f;
    bool annotationDimensionsOnHover = true;

    // ---- READ-ONLY ON THE OVERLAY (the click-through rule) -----------------
    //
    // ⚠️ THE OVERLAY'S HUD MUST NOT OFFER A CONTROL IT CANNOT HONOUR.
    // `WS_EX_TRANSPARENT` is all-or-nothing per window (PLAT-RE55): every widget
    // on the overlay DRAWS and NONE of them can be clicked. A checkbox nobody can
    // tick is worse than no checkbox -- it invites the user to try, and the
    // failure looks like the viewer having hung rather than like a window style.
    //
    // So on the overlay the HUD is a READOUT: live numbers, hover coordinates,
    // selected-element facts, and nothing that implies input. The panel keeps the
    // full interactive set. Set by the viewport from its SurfaceMode.
    bool readOnly = false;

    // ---- render quality, ORTHOGONAL to renderMode (PLAT-RE126) -------------
    //
    // ⚠️ DELIBERATELY A SEPARATE AXIS, NOT MORE SceneRenderMode CASES. Quality
    // (how a surface is lit) and mode (whether surfaces or lines are drawn) are
    // independent questions, and the combinations are all wanted -- a fast
    // wireframe and a realistic shaded view are different answers to different
    // questions. Collapsing them is what turned CameraSyncMode into "a set of
    // independent switches wearing an enum costume", which cost a session to
    // untangle; this starts on the right side of that lesson.
    //
    // Mirrors RenderQuality in ViewerSettings.hpp.
    int renderQuality = 0;

    // ---- the environment, as live controls (PLAT-RE51) ---------------------
    //
    // ⚠️ THESE EXIST BECAUSE THE FEATURES COULD NOT BE JUDGED WITHOUT THEM.
    // Every one of them was settled by a rebuild-and-look round trip during
    // 2026-08-17 -- "is it too bright", "does the reflection move", "does the
    // sky rotation reach the diffuse as well as the specular" -- and each round
    // trip is a full build plus a restart of Archicad. They are the same four
    // knobs `Commands/ModelViewer`'s three.js panel puts under Environment, and
    // for the same reason: a rendering feature that cannot be A/B'd live cannot
    // be verified at all.
    //
    // ⚠️ NOT COMMANDABLE OVER THE BUS, on purpose, exactly as renderQuality is
    // not. A second source for one value is how the two start disagreeing; the
    // debug view and render mode already need reconciliation code in the frame
    // loop and that is enough of it.
    bool environmentEnabled = true;
    float environmentIntensity = 1.0f;
    float environmentRotationDegrees = 0.0f;
    // Whether the sky is DRAWN behind the model, not merely lighting it. Forced
    // off on the overlay surface, where an opaque background would hide
    // Archicad's own 3D window.
    bool environmentBackground = true;
    // ⚠️ HOW MUCH ANALYTIC SUN SURVIVES WHEN A SKY IS ACTIVE, and it is a real
    // control rather than a fudge factor with a nice name. An HDR containing a
    // sun disc already carries that light, so adding the analytic sun at full
    // strength double-counts it -- reported live as "too bright" and previously
    // hard-coded to 0.55 with no way to check the number. The right value
    // depends on the sky, which is exactly why it is a slider.
    float sunWithSkyWeight = 0.55f;

    // ---- Realistic grading (PLAT-RE51) -------------------------------------
    //
    // ⚠️ THE HONEST NAME FOR THESE IS "COMPENSATION FOR NON-PBR SOURCE DATA".
    // Realistic was reported as looking barely different from Fast, and the
    // measurement says why: 0.72-0.8% `shining` on nearly every painted surface
    // in this project, which is a roughness of 0.99 and a GGX lobe with no
    // visible highlight. The shading is doing the right thing to numbers that
    // describe a wholly matte building.
    //
    // `reflectance` in particular is what makes GLASS read as glass. A
    // dielectric reflects 4-8% head-on, which is correct and invisible against
    // a 0.7-radiance sky; pushing it past 1 is not physical and is exactly what
    // an architectural viewer wants until the material presets land.
    // ⚠️ MUST MATCH DiligentSceneConstants::gradeParams[0]. The HUD's value is
    // what actually reaches the shader (DiligentViewport -> SetGrading), so a
    // stale default here silently overrides the one next to the tone curve. It
    // moved 0.6 -> 1.2 when AcesFitted replaced the per-channel curve.
    float exposure = 1.2f;
    float reflectance = 1.0f;
    float roughnessBias = 0.0f;

    // ---- the clay override (issue #14 P2, ArchViz/ClayLook.hpp) ---------------
    //
    // Every surface drawn in one neutral material, so a scheme reads by form, shadow
    // and occlusion. Independent of the render mode and quality, like everything in
    // "surfaces"; the Clay preview turns it on with the Architecture lighting.
    // `clayRgba` is sRGB 0xRRGGBBAA as the colour picker edits it; the default is
    // ClayLook's linear default, encoded.
    bool clay = false;
    uint32_t clayRgba = 0xE6E3DEFFu;
    float clayRoughness = 0.8f;
    bool clayKeepGlass = true;

    // ---- the ray-traced style (issue #231, ArchViz/RayTracedView.hpp) -------------------------
    // Progressive path tracing while the view is still; the raster image while it moves. Only
    // honoured on a D3D12 device with inline ray tracing and the bundled DXC.
    bool rayTraced = false;
    int rayTracedMaxSamples = 512;
    int rayTracedBounces = 2;
    float rayTracedBudgetMs = 8.0f; // #231: GPU time a still frame traces for; 0 = one sample a frame
    // #14: the Ray traced image waits this long still, then fades in over the raster image.
    float rayTracedHoldSeconds = 0.2f;
    float rayTracedFadeSeconds = 0.4f; // #14: 0.2 still read as a jump in the light (live check)
    // #232: Rendered's reflections traced on a DXR 1.1 device; SSR everywhere else.
    bool rayTracedReflections = true;

    // ---- technical / hidden-line edges (issue #14 P2, ArchViz/TechnicalEdges.hpp) -----------
    // Borders and creases sharper than `technicalEdgeAngle` over the whole model, never the
    // triangulation. The angle snaps to the pre-built tiers (kTechnicalEdgeAngles); hidden edges
    // are optional and faint. `technicalEdgeRgba` is sRGB 0xRRGGBBAA, near-black by default.
    bool technicalEdges = false;
    uint32_t technicalEdgeRgba = 0x1A1A1AFFu;
    float technicalEdgePixels = 1.25f;
    float technicalEdgeAngle = 30.0f;
    bool technicalEdgeHidden = false;

    // ---- the section plane (issue #14 P2, ArchViz/SectionPlane.hpp) ---------------------------
    // One axis-aligned cut, its position a FRACTION of the model's extent along the axis (0..1),
    // so the slider means the same on any project and Reset is the middle. 2 = Z, the plan cut.
    bool sectionEnabled = false;
    int sectionAxis = 2;
    float sectionPosition = 0.5f;
    bool sectionFlipped = false;
    // The cut's caps and section line (SectionCaps.hpp): on by default -- an open cut is the
    // exception. sRGB 0xRRGGBBAA like the storey slices'.
    bool sectionCaps = true;
    uint32_t sectionCapRgba = 0x4A4A4AFFu;
    uint32_t sectionLineRgba = 0x141414FFu;
    // Model-width line inside the cut, in millimetres; the back faces close the cut even with
    // caps off; the hatch is optional (SectionCapShape).
    float sectionLineMm = 20.0f;
    bool sectionBackFaces = true;
    bool sectionHatch = false;
    uint32_t sectionHatchRgba = 0x1E1E1EFFu;
    float sectionHatchSpacingMm = 150.0f;
    float sectionHatchAngle = 45.0f;

    // ---- RE51.B9 -------------------------------------------------------------
    //
    // ⚠️ AUTO EXPOSURE SHIPS OFF, AND THE CHECKBOX IS THE MEASUREMENT. The
    // estimate (ArchViz/AutoExposure) is computed every frame whether or not it
    // is applied, and the HUD prints what it chose beside the fixed value -- so
    // the first live run says whether middle grey is the right target for this
    // project's materials without risking a single image on the answer. Turning
    // it on by default before that number exists would be guessing in public.
    // ⚠️ ON BY DEFAULT SINCE THE 2026-08-21 LIVE RUN, WHICH IS THE MEASUREMENT
    // THE PREVIOUS DEFAULT WAS WAITING FOR. It shipped OFF for one session
    // because the estimate has a calibration constant -- middle grey -- and
    // nobody had yet compared what it chooses against a render they had looked
    // at. The user's verdict from that run: "autoexposure should be default
    // setting as otherwise scene is too bright and saturated." That is exactly
    // the direction a fixed key errs in when the sky is brighter than the key
    // assumed, and it is the case B9 exists to remove.
    bool autoExposure = true;

    // ---- RE51.C3 -------------------------------------------------------------
    //
    // ⚠️ ON BY DEFAULT AND STILL A TOGGLE, because it is the first thing in the
    // forward path to cost a SECOND GEOMETRY PASS. Contact darkening is the
    // single biggest visible win left in the raster path -- nothing else in the
    // shader knows that a block is SITTING on the ground rather than floating
    // above it -- but doubling the geometry cost of every frame is a real
    // trade on a large project, and it should be one somebody can undo without
    // a rebuild.
    bool ambientOcclusion = true;

    // Scales the darkening only. ⚠️ NOT THE EFFECT'S RADIUS -- C3's acceptance
    // asks for the two to be separable, because "more AO" and "AO that reaches
    // further" are different requests and one slider cannot serve both.
    float ambientOcclusionIntensity = 1.0f;

    // The occlusion radius in world METRES. ⚠️ 0 MEANS "DERIVE IT FROM THE
    // MODEL", which is the default and is not the same as "no radius" -- see
    // DiligentScene::SetAmbientOcclusion. The derived value is printed beside
    // the slider, so moving it off zero starts from what the renderer chose
    // rather than from an arbitrary number.
    float ambientOcclusionRadius = 0.0f;

    // DiligentFX's Atmosphere-sample port. Opt-in until its Z-up/site-altitude
    // convention and cost have been judged in a live Archicad model.
    bool epipolarAtmosphere = false;
    float atmosphereIntensity = 10.0f;
    bool atmosphereLightShafts = true;
    bool atmosphereLightingOnly = false;

    // ---- RE51.C5/C6/C9: shadow settings -----------------------------------
    // Keep the map allocated and gate fitting/sampling. Re-enabling therefore
    // restores shadows without rebuilding GPU resources.
    bool shadowsEnabled = true;
    int shadowResolution = 2048;
    int shadowCascades = 4;
    int shadowMode = int (DiligentShadowMode::Pcf);
    int shadowFilterSize = 3;
    float shadowPartitioning = 0.95f;
    float shadowFilterWorldSize = 0.05f;
    float shadowDepthBias = 0.0005f; // #233: DiligentShadowSettings::fixedDepthBias says why
    float shadowReceiverBiasClamp = 10.0f;
    float shadowCascadeTransition = 0.1f;
    float shadowLightBleeding = 0.1f;
    float shadowVsmBias = 0.0001f;
    float shadowEvsmPositiveExponent = 40.0f;
    float shadowEvsmNegativeExponent = 5.0f;
    bool shadowPcss = true;
    float shadowPcssLightAngularDiameter = 2.0f;
    float shadowPcssBlockerSearch = 2.0f;
    float shadowPcssMaxPenumbra = 1.0f;
    bool shadowVisualizeCascades = false;
    bool shadowOnly = false;

    // ---- RE51.C7: screen-space reflections --------------------------------
    // ⚠️ OFF BY DEFAULT. SSR is a port of DiligentFX's ScreenSpaceReflection,
    // and the first live run is the measurement -- the user's "tree on glass"
    // report is the acceptance test. Defaulting to on would hide whether the
    // effect is helping or hurting on a project that was never seen with it.
    bool screenSpaceReflection = false;
    // Scales how much of the SSR result is blended over the HDR colour.
    float ssrIntensity = 1.0f;
    // Surfaces rougher than this get no SSR. 0.2 = only near-mirrors; 1.0 = all.
    float ssrRoughnessThreshold = 0.2f;
    // #232: the march's quality knobs (DiligentScreenSpaceReflection::SetTuning). Defaults wider
    // than DiligentFX's (0.025, 128), which dropped thin and far hits; live A/B decides.
    float ssrThickness = 0.04f;
    int ssrMaxSteps = 256;

    // ---- RE51.C8: temporal anti-aliasing -----------------------------------
    // Off at start, and turned on once the model has arrived (ArchViz/StartupAntiAliasing.hpp, #14):
    // on from the first frame, every streamed batch reset its history while loading.
    bool temporalAntiAliasing = false;
    StartupAntiAliasing startupAntiAliasing; // when the start view turns it on (render thread)
    // Sub-pixel smoothing of drag navigation (Camera::SetNavigationSmoothing).
    bool navSmoothing = true;
    // What the last orbit turned about, an OrbitAnchorSource (OrbitAnchor.hpp): the HUD says it.
    int orbitAnchor = 0;
    float taaStability = 0.9f;
    // #247/#248: with TAA on, a still camera folds TAA's output into a mean and then stops the
    // jitter (ArchViz/TemporalConvergence). On by default: it changes nothing while moving.
    bool temporalConvergence = true;
    // #248: the edges, outlines, section and tint drawn unjittered over a redrawn depth, so they
    // stand still while the camera moves and while the mean accumulates (TemporalConvergenceSettings).
    bool stableOverlays = true;
    // #247: a converged view stops drawing the scene until the camera or the content changes.
    bool idleWhenConverged = true;
    // #252: Archicad's material textures in the Realistic quality (Rendered, Ray traced).
    bool materialTextures = true;

    // 6500 K and tint 0 are the EXACT identity (AutoExposure.hpp), so these
    // defaults change no image rendered before this existed.
    float bloomStrength = 0.0f;
    float sharpenStrength = 0.0f;
    float whiteBalanceKelvin = 6500.0f;
    float whiteBalanceTint = 0.0f;

    // ---- projection: perspective or axonometric ----------------------------
    //
    // Archicad's own two 3D projections, and the viewer should offer both: a
    // massing study is judged in parallel projection, where equal lengths stay
    // equal and two schemes can be compared, while perspective is for seeing what
    // the building will look like.
    //
    // ⚠️ SWITCHING MUST NOT RE-FRAME THE MODEL. The camera keeps its eye, target
    // and orientation across the change; only the projection differs, with the
    // parallel half-height derived from the CURRENT eye-to-target distance and
    // field of view so the model covers the same part of the screen before and
    // after. A toggle that jumps the view makes the two hard to compare, which is
    // the one thing it exists for.
    //
    // ⚠️ THIS IS ALSO WHAT MAKES PLAT-RE62 REACHABLE from the panel: parallel
    // projection needs a parallel PICK, and before this toggle the only
    // orthographic camera was the plan overlay's.
    bool orthographic = false;
    // ⚠️ A NAMED AXONOMETRIC VIEW, ASKED FOR (issue #88 M3; ViewPresets.hpp). A ViewPreset raised by
    // the HUD and cleared by the frame loop (ViewerPlanMode.cpp `NavigateViewer`) -- the one-shot
    // shape of `planTopView`: the HUD never calls the camera. The preset sets `orthographic` itself;
    // there is no second projection state. `viewPresetOutcome` is the last one's ViewPresetOutcome,
    // for the line under the control. Session only, like the projection.
    int viewPreset = 0;
    int viewPresetOutcome = 0;

    // ---- plan mode: the viewer opened in the floor plan's place --------------
    // ⚠️ THE PLAN VIEW STAYS A PLAN UNLESS THE USER SAYS OTHERWISE (the user, 2026-10-03: a way
    // to restore the top view once rotated, or orbit locked out in the plan view). Set at the
    // start from the camera (DiligentViewportSupport.cpp `StartViewerCamera`), never by the HUD;
    // while it holds, the orbit is a pan unless `planOrbit` is on, and `planTopView` -- a
    // one-shot, cleared by the frame loop -- puts the camera back on the plan.
    bool planMode = false;
    bool planOrbit = false;
    bool planTopView = false;
    // ⚠️ THE PLAN'S CUT, ITS WALLS' OUTLINE AT LEAST (the user, 2026-10-03: the plan view should
    // have wall outlines at least, to see that it works). The model cut at the storey's cut
    // height by the extraction (ExtractionWorker::SetPlanCut), its outline drawn over the plan
    // and its inside filled -- the poche a plan draws a cut wall with. Drawn whatever is in
    // front of it: nothing is, above the cut.
    bool planCutShown = true;
    bool planCutFill = true;
    float planCutWidthPixels = 2.0f;
    uint32_t planCutRgba = 0x1E1E1EFFu;     // near black, as a plan's cut line
    uint32_t planCutFillRgba = 0x3C3C3CA0u; // dark grey, most of the way opaque

    // ---- story slices ------------------------------------------------------
    // Every storey's horizontal cut through the model, boolean-unioned into one
    // outline per level. The heights come from Archicad's own storey settings,
    // read in the extraction pass's acquire slice.
    //
    // ⚠️ THE TOGGLE DOES NOT BUILD THE SET. The cut runs during a FULL extraction
    // pass, and only when it was already wanted when that pass began -- a union
    // over the elements a pass happened to reach is not a rougher outline, it is
    // a clean and confident WRONG one. So switching this on raises
    // `storySlicesNeedRefresh` and the overlay stays as it was until the refresh
    // lands. The HUD says which of those two states it is in, because a checkbox
    // that does nothing for several seconds is otherwise indistinguishable from a
    // broken one.
    bool showStorySlices = false;
    // Raised by the HUD, cleared by the frame loop -- the same one-shot shape as
    // ViewerSettings::frameScene, and for the same reason.
    bool storySlicesNeedRefresh = false;
    // ⚠️ THE FILL IS BUILT WHETHER OR NOT IT IS DRAWN, so this costs nothing to
    // flip. Making it a build-time choice would put a multi-second re-extraction
    // behind a checkbox whose entire purpose is quick comparison.
    bool storySliceFill = false;
    // Defined in ViewerSettings.hpp so exactly one Diligent-free enum exists;
    // StorySliceLayer::OccludedStyle mirrors it and the frame loop converts.
    SliceOccludedStyle storySliceOccluded = SliceOccludedStyle::Dashed;
    float storySliceWidthPixels = 2.0f;
    float storySliceDashPixels = 8.0f; // one full on+off cycle, in pixels
    float storySliceDashDuty = 0.55f;  // the fraction of it that is drawn
    // RGBA, packed like every other colour here: dark grey line, light grey fill.
    //
    // ⚠️ GREY RATHER THAN A HUE, because a section contour is DRAFTING, not a
    // highlight. The building underneath is already full of colour from its own
    // surfaces, and a saturated overlay competes with it -- the eye reads the line
    // as another material instead of as an annotation drawn on top.
    //
    // ⚠️ AND THE FILL'S ALPHA IS LOW ON PURPOSE: it tints the storey rather than
    // hiding the building beneath it. Raising it to opaque turns the overlay into
    // a floor plan that happens to float in 3D, which is a different instrument.
    uint32_t storySliceRgba = 0x3C3C3CFFu;
    uint32_t storySliceFillRgba = 0xC8C8C84Du;

    // ---- the Grasshopper preview overlay -----------------------------------
    // What a definition asked Archicad to show. On by default: a user who wires
    // a Tapioca Preview component and runs a definition has already said what
    // they want, and a switched-off overlay would read as the transport being
    // broken.
    bool showGhPreview = true;
    // ⚠️ THESE COLOURS TAKE EFFECT ON THE NEXT SNAPSHOT, NOT INSTANTLY, and that
    // is the right trade. The colour is baked into the vertices, so honouring a
    // colour change immediately would mean rebuilding every vertex the preview
    // holds -- making a drag of a colour picker as expensive as a re-solve, for a
    // preference nobody changes twice.
    //
    // ⚠️ GREEN RATHER THAN GREY, unlike the storey slices, and for the opposite
    // reason: a section contour is drafting drawn ON the building, while a
    // preview is a RESULT held up AGAINST it. It must not be mistakable for a
    // surface the model actually has.
    uint32_t ghPreviewRgba = 0x4CA64CFFu;
    uint32_t ghPreviewSelectedRgba = 0x2ECC40FFu;
    uint32_t ghPreviewHighlightedRgba = 0xFFD400FFu;
    uint32_t ghPreviewEdgeRgba = 0x1E3A1EFFu;
    float ghPreviewWidthPixels = 2.0f;
    // How much of the flat shading is ambient. High, because the light here is a
    // legibility device rather than a sun: a preview mesh whose far side went
    // black would be a result the user cannot read from half the orbit.
    float ghPreviewAmbient = 0.45f;
    // ---- PLAT-RE151 --------------------------------------------------------
    // Whether the building occludes the preview. ON by default, because a
    // preview that always floats in front of the model is not a neutral
    // starting point -- it is wrong in the ordinary case, and it is the reported
    // bug: a sphere inside a room reads as a sphere stuck to the glass.
    //
    // ⚠️ IT IS STILL A SWITCH, and the off position is a real answer rather than
    // a debug escape. The occlusion is reconstructed from the EXTRACTED model
    // against the SYNCED camera, so during a fast drag the occluding edge lags
    // by however much the camera sync does, and a user who is watching the
    // preview rather than the building would rather see all of it.
    //
    // ⚠️ HUD-ONLY, LIKE `renderQuality`. There is no bus command for it yet, so
    // nothing has to be reconciled against a command each frame -- see the
    // render-mode block in DiligentViewport.cpp for what that costs when two
    // things do set a value.
    bool ghPreviewOcclusion = true;
    // ⚠️ REPORTED BECAUSE ALL THE INTERESTING FAILURES LOOK THE SAME. An empty
    // viewport means "preview off", "nothing was sent", "everything was a kind
    // Tapioca does not draw yet" or "the text has nowhere to go" -- four
    // different problems and one picture. These four numbers are what tells them
    // apart, and they are filled whether or not the overlay is drawn.
    size_t ghPreviewMeshIndices = 0;
    size_t ghPreviewLineVertices = 0;
    size_t ghPreviewLabels = 0;
    size_t ghPreviewDeferredKinds = 0;
    bool ghPreviewTruncated = false;

    // ---- the selected element's properties ---------------------------------
    // ⚠️ SHOWN FOR THE PICK, WHICH IS INSPECTION ONLY. Selecting in the viewer
    // never writes back to Archicad (the panel arms selectionbridge::ToViewer
    // only), so this panel is the entire point of picking here: it is where a
    // click turns into an answer.
    bool showProperties = true;
    // Filled by the viewport before Draw, from the last CLICK pick.
    DiligentScene::ElementInfo selected;

    // ---- the hover callout (PLAT-RE43) -------------------------------------
    // ⚠️ `showCallout` GATES THE HOVER PICK ITSELF, not just the drawing. The
    // callout is fed by a real GPU readback sharing one 8x8 target with clicking,
    // so a hidden callout that kept picking would still cost a readback per few
    // frames and still delay clicks behind it.
    bool showCallout = false;
    // Filled by the viewport BEFORE Draw, from the last hover pick. `valid`
    // false means the cursor is over nothing, which is a real answer.
    DiligentScene::ElementInfo hover;

    // Where the cursor is, in pixels, and where its view ray meets the GROUND
    // PLANE (world z = 0) in metres.
    //
    // ⚠️ IT IS THE GROUND PLANE, NOT THE SURFACE UNDER THE CURSOR, and the label
    // in the callout says so. The surface point would need the depth buffer read
    // back per hover -- a second readback alongside the id pick, on the path that
    // already throttles itself to keep one readback from delaying a click. The
    // ground intersection is exact, free, and is the coordinate a massing study
    // actually asks for; promising the surface point and quietly delivering this
    // one is the failure worth avoiding.
    int32_t cursorX = 0;
    int32_t cursorY = 0;
    bool cursorGroundValid = false; // false when the ray runs parallel to z=0 or away from it
    float cursorGround[3] = { 0.0f, 0.0f, 0.0f };

    // ---- the instruction banner (PLAT-RE111) -------------------------------
    // ⚠️ THIS IS THE ONLY TEXT THE USER CAN READ WHILE NAVIGATING. Archicad's DG
    // palette does not repaint during a navigation drag, so `evp.ui.progress`'s
    // status line is frozen exactly when a measurement run needs to say what to
    // do -- and the log is read afterwards, far too late. The overlay renders
    // every frame regardless, so the HUD is the one surface that can carry a
    // live instruction and a live countdown. Set over the bus; empty hides it.
    std::string instruction;
    // Seconds left, or negative for "no countdown". Recomputed per frame from a
    // deadline held by the viewport, so it ticks in real time rather than in
    // whatever steps a Python caller manages to send.
    double instructionSecondsRemaining = -1.0;
};

annotation::DimensionStyle AnnotationDimensionStyle (const HudState& state);

class DiligentHud final {
  public:
    DiligentHud ();
    ~DiligentHud ();
    DiligentHud (const DiligentHud&) = delete;
    DiligentHud& operator= (const DiligentHud&) = delete;

    // ⚠️ THE FORMATS, NOT A SWAP CHAIN. In OVERLAY mode there is no `ISwapChain`
    // at all -- the composition path wraps back buffers it did not create -- so
    // asking one for its SwapChainDesc would work in the palette and be null on
    // the overlay. Both are raw `Diligent::TEXTURE_FORMAT` values, from
    // DiligentViewportTarget.
    bool Init (Diligent::IRenderDevice* device, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
               std::string& error);
    void Shutdown ();
    bool IsReady () const;

    // One frame. `input` is the SAME snapshot the camera is about to read;
    // `state.wantsMouse` comes back true when the pointer is over a panel, and
    // the caller must then not let the camera consume the same click.
    void Draw (Diligent::IDeviceContext* context, uint32_t width, uint32_t height, const InputSnapshot& input,
               const DiligentSceneStats& scene, const ProjectedDrawList& annotations, const float viewProj[16],
               HudState& state, bool showControls = true);

    // A SCREENSHOT's legend strip: the sun study legend laid out across a
    // width x height strip the caller has bound and cleared white, at `scale`
    // times the panel's text size so it reads the same on a 2x image. No input,
    // no panels; the next Draw restores the panel's style.
    void DrawCaptureLegend (Diligent::IDeviceContext* context, uint32_t width, uint32_t height, float scale,
                            const DiligentSceneStats& scene, const HudState& state, int captionRow = -1,
                            Diligent::ITextureView* preview = nullptr);
    // The strip's height for `scale`: three lines and a thin margin.
    uint32_t CaptureLegendHeight (float scale) const;
    // Exposed surfaces' screenshot strip (SurfaceTakeoffShot.hpp): the area table
    // laid out like the legend. Returns the height the table NEEDED, which can
    // exceed `height` when names wrap; the caller draws it again that tall.
    uint32_t DrawCaptureTable (Diligent::IDeviceContext* context, uint32_t width, uint32_t height, float scale,
                               const surfacetakeoff::ShotTable& table);
    // A first guess at that height: every name on one line.
    uint32_t CaptureTableHeight (float scale, size_t rows, size_t footerLines) const;

  private:
    struct Impl;
    Impl* impl_;
};

// The "sun study" section of the viewport panel, in DiligentHudSunStudy.cpp:
// the hours range, its legend, and the role legend. Draws nothing unless a
// study is on screen.
void DrawSunStudyHudSection (HudState& state, const DiligentSceneStats& scene);
// The Analysis page's Planting tab, in DiligentHudPlanting.cpp (#278 Stage 1C):
// the run form, layers, classes, areas, inspector and report row. While it is
// open it drives the shared sun tint; ReleasePlantingDisplay hands the tint back
// to the Sun tab's own settings. ServicePlantingRuns advances its height queue
// and is safe to call more than once a frame.
void DrawPlantingHudSection (HudState& state, const DiligentSceneStats& scene);
void ReleasePlantingDisplay (HudState& state);
void ServicePlantingRuns (HudState& state);
// Open Layout Builder on the Planting Suitability page (#278): up to
// kPlantingMaxTiles kept layers, lowest first, each with its display, its class
// shares and an area row. Does nothing while another capture is open.
void OpenPlantingBuilder (HudState& state);
// The capture legend's colour column for a planting map: class swatches with
// their ranges and the unavailable hatch. Inside the legend strip's table.
void DrawPlantingCaptureColours (const HudState& state);
// The screenshot's legend strip, two halves (#156): on the left the location
// (place and north) on one line and the analysis period (date or period,
// traced hours, the shadows' day) on the next; on the right the colour legend
// -- the gradient and its hour steps -- from the same painter and view state
// the panel uses. Fills the width x height display.
void DrawSunStudyCaptureLegend (const HudState& state, const DiligentSceneStats& scene, uint32_t width,
                                uint32_t height);
// Its "Run sun study" form, in DiligentHudSunRun.cpp: date, timestep, cell
// size, roles and the analysis cylinder; plus the cylinder in the view and the
// click that places its centre.
void DrawSunStudyRunControls (HudState& state, const SunStudyOverlayStatus& study);
bool DrawSunStudyRunAction (HudState& state);
// The machine-limits readout's inputs (#117): the NEXT RUN from this form, and
// the shown `study` apart, with its backend only if this panel's runner ran it.
void FillSunStudyLimitInputs (const HudState& state, const SunStudyOverlayStatus& study,
                              evp::sunstudy::LimitReportInputs& inputs);
// The finished period's view, in DiligentHudSunPeriod.cpp (#152): quantity
// toggles with their own colours, the month timeline, the threshold, and the
// hovered point's year. Draws nothing unless the shown study is a period.
void DrawSunStudyPeriodView (HudState& state);
// The Shadows view of a period: pick the day whose shadows are shown.
void DrawSunStudyShadowDate (HudState& state);
// The study point (DiligentHudSunPoint.cpp, #152): the view's right-click
// menu that places it, its sphere over the model, its samples in `studyId`
// (refreshed when the study or the radius changes), the panel's radius row
// (false with a one-line hint when there is no point), and a single day's
// diagram of when its cells were lit.
void DrawSunStudyPointMenu (HudState& state);
void DrawSunStudyPointOverlay (HudState& state, const float viewProj[16], uint32_t width, uint32_t height);
// The study point's 2D grip: press on it and drag; the point follows the
// cursor over the scene's surfaces. Before navigation, which it holds off.
void ServiceSunStudyPointGrip (HudState& state, const InputSnapshot& input, uint32_t width, uint32_t height,
                               const float rayOrigin[3], const float rayDirection[3]);
bool RefreshSunStudyPointSamples (HudState& state, const std::string& studyId);
// The lifted point's day (sunPointHeight > 0), traced once per position, height and result.
bool RefreshSunStudyLiftedPoint (HudState& state, const std::string& studyId, uint64_t resultVersion);
bool DrawSunStudyPointHeader (HudState& state, const std::string& studyId);
void DrawSunStudyPointDay (HudState& state, const std::string& studyId, uint64_t resultVersion);
void DrawSunStudyObstructionControls (HudState& state, const std::string& studyId);
// Place (or move) the study point at a measured surface point.
void PlaceSunStudyPoint (HudState& state, const double at[3]);
// The sun path over the model (DiligentHudSunPath.cpp), when sunPathShown.
void DrawSunStudySunPath (HudState& state, const float viewProj[16], uint32_t width, uint32_t height);
// Refresh against the actual displayed result before drawing any chart/panel.
void RefreshSunStudySunPathData (HudState& state, const std::string& shownStudyId);
// Display-only status/help; never a sun/date manipulation control.
void DrawSunStudySunPathStatus (HudState& state, const std::string& studyId);
// Run a single day at `month`/`day` with the run form's other settings; the
// form keeps its own period and date.
void RunSunStudyDay (HudState& state, int month, int day, uint64_t* acceptedRun = nullptr);
void DrawSunStudyBoundsOverlay (HudState& state, const float viewProj[16], uint32_t width, uint32_t height);
void ServiceSunStudyCentrePick (HudState& state, const InputSnapshot& input, const float origin[3],
                                const float direction[3]);
// Before navigation reads the press, like the viewpoint gumball.
void ServiceSunStudyBoundsGumball (HudState& state, const InputSnapshot& input, const float viewProj[16],
                                   uint32_t width, uint32_t height, const float rayOrigin[3],
                                   const float rayDirection[3]);

// The inspector's two halves. SERVICE runs in the frame loop with the cursor's
// world ray (CPU raycast through the snapshot's cached BVH, then the study
// store); the TOOLTIP draws at the cursor when the inspector is in that mode.
class Camera;
class DiligentScene;
struct SunStudyViewSettings;
// The HUD state the frame loop hands to DiligentScene::SetSunStudyView.
SunStudyViewSettings SunStudyViewOf (const HudState& state);
// Once a frame, in DiligentHudAnalysisView.cpp: follow a newly shown study to its
// Analysis tab, and hand the scene the tint view with the tint suppressed on
// every other tab.
void ApplyAnalysisView (DiligentScene& scene, HudState& state);
// After the preview, in the same file: the viewpoint isovist, occluded by the
// model. Shown only on the Viewpoint tab while the viewpoint is.
void UpdateAndDrawAnalysisOverlay (DiligentScene& scene, Diligent::IDeviceContext* context, const HudState& state,
                                   const float viewProj[16], uint32_t width, uint32_t height, uint32_t colorFormat,
                                   uint32_t depthFormat, bool modelIsDrawn, const Camera& camera);
// After analysis: single-day exact obstruction parts and whole-object wires.
void UpdateAndDrawObstructionOverlay (DiligentScene& scene, Diligent::IDeviceContext* context, HudState& state,
                                      const float viewProj[16], uint32_t width, uint32_t height, uint32_t colorFormat,
                                      uint32_t depthFormat, bool modelIsDrawn);
// The frame loop's one call for the analysis channels above, in that order.
void UpdateAndDrawAnalysisOverlays (DiligentScene& scene, Diligent::IDeviceContext* context, HudState& state,
                                    const float viewProj[16], uint32_t width, uint32_t height, uint32_t colorFormat,
                                    uint32_t depthFormat, bool modelIsDrawn, const Camera& camera,
                                    Diligent::ITextureView* color, Diligent::ITextureView* depth);
// The frame loop's one call for everything drawn over the model, in this order: the
// preview, the analysis channels, then the #201 diagram -- which only the viewer's own
// surfaces draw (never the Archicad overlay, whose source slabs it cannot hide).
void UpdateAndDrawModelOverlays (DiligentScene& scene, Diligent::IDeviceContext* context, HudState& state,
                                 const float viewProj[16], uint32_t width, uint32_t height, uint32_t colorFormat,
                                 uint32_t depthFormat, bool modelIsDrawn, const Camera& camera, SurfaceMode surface,
                                 Diligent::ITextureView* color, Diligent::ITextureView* depth);
void ServiceSunStudyInspector (HudState& state, const DiligentScene& scene, const float origin[3],
                               const float direction[3]);
void DrawSunStudyInspectorTooltip (const HudState& state, const InputSnapshot& input, uint32_t width, uint32_t height);

namespace viewpointstudy {
struct Settings;
}
struct PointVisibilityGuide; // ArchViz/ViewpointOverlayGeometry.hpp
namespace viewerhud {
// The viewpoint settings hold the Context (and point) all view-analysis tabs share.
// A HUD edit configures through this so it is never mistaken for a command's.
void ConfigureViewpoint (HudState& state, viewpointstudy::Settings settings);
bool DrawSharedContextToggle (viewpointstudy::Settings& settings);
// The shared point's path: Import, Replace and Delete buttons for the Archicad
// Polyline, drawn on the row of the button before them; then the path's controls
// -- the point's place along it, and its height. True when they moved the point
// in `settings` (and, with `steer`, a field of view's bearing); the caller configures.
void DrawAnalysisPathButtons (HudState& state);
// Once a frame, whichever page is open: takes imports, saves and the followed
// Polyline's edits in Archicad, and moves the shared point with its path.
void FollowAnalysisPath (HudState& state);
bool DrawAnalysisPathControls (HudState& state, viewpointstudy::Settings& settings, bool steer);
// The target -- point visibility's cone target, and what a target-facing field
// of view faces -- is shown and movable on those two tabs.
bool ShowsTargetPoint (const HudState& state);
// The view point's and the target's colours, so the two never read as one.
constexpr uint32_t kViewPointRgba = 0xF5C44FFFu;   // yellow
constexpr uint32_t kTargetPointRgba = 0x50BEEBFFu; // blue
// DiligentHudControls.cpp. A swatch that opens a colour picker; `alpha` adds the opacity bar.
bool ColourPicker (const char* label, uint32_t& rgba, bool alpha);
// A choice among options: a row of buttons below four short options, a list box
// when one is long, a combo from four up. Returns true when `value` changed.
bool Choice (const char* label, int& value, const char* const options[], int count);
// A 0..range slider whose range follows its value, re-chosen on release
// (AdaptiveSliderRange); `held` is the caller's, kept between frames.
bool AdaptiveSlider (const char* label, double& value, double& range, bool& held, double minimum, double maximum,
                     const char* format);
// The smallest 1, 2 or 5 x 10^k at least twice `value`: 20 -> 50, 50 -> 100.
double AdaptiveSliderRange (double value);
void ServiceAnalysisInteractions (HudState& state, const DiligentScene& scene, const InputSnapshot& input,
                                  const float origin[3], const float direction[3]);
// Point visibility's cone or sphere guide, for the depth-tested analysis
// overlay; false when the tab is not showing one.
bool PointVisibilityGuideOf (const HudState& state, PointVisibilityGuide& guide);
void DrawViewpointHudSection (HudState& state);
void ServiceViewpointInteractions (HudState& state, const InputSnapshot& input, const float viewProj[16],
                                   uint32_t width, uint32_t height, const float rayOrigin[3],
                                   const float rayDirection[3]);
void PlaceViewpointFromPick (HudState& state, const DiligentScene& scene, const InputSnapshot& input,
                             const float rayOrigin[3], const float rayDirection[3]);
void DrawViewpointOverlay (const HudState& state, const float viewProj[16], uint32_t width, uint32_t height);
} // namespace viewerhud

} // namespace archviz
} // namespace geomsrv

#endif
