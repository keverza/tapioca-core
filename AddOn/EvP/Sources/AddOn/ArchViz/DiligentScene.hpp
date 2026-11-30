#ifndef EVP_ARCHVIZ_DILIGENTSCENE_HPP
#define EVP_ARCHVIZ_DILIGENTSCENE_HPP

// ArchViz/DiligentScene — the Diligent port of SceneCache.
//
// Consumes `SceneCmdQueue` exactly as `SceneCache` does: one vertex/index
// buffer pair per element keyed by GUID, one draw per MATERIAL RANGE, opaque
// before transparent. The reasoning behind every one of those choices lives in
// `SceneCache.hpp`/`.cpp` and is NOT repeated here — it did not change with the
// renderer. What changed is only how each step is spelled.
//
// ⚠️ THE FOUR THINGS THAT MUST NOT BE LOST IN THE TRANSLATION, because each
// produces a plausible-looking picture rather than a failure:
//
//   ONE DRAW PER MATERIAL RANGE. Drawing an element in one call paints every
//   surface in the first material's colour. That is the whole reason MeshGroups
//   exists, and it looks like a styling choice.
//
//   32-BIT INDICES. A curtain wall or a detailed stair passes 65,535 vertices
//   easily; a 16-bit buffer wraps silently and draws triangles between
//   unrelated corners, which reads as a bad extraction.
//
//   TRANSPARENT RANGES DO NOT WRITE DEPTH. A pane of glass that writes depth
//   hides the whole room behind it. Unsorted blending merely looks slightly
//   wrong; this cannot delete the building.
//
//   THE MATERIAL TABLE MUST PRECEDE ITS UPSERTS. The pool is renumbered on
//   every rebuild, so an element drawn against the previous table is the right
//   building in another material's colours.
//
// ⚠️ RENDER THREAD ONLY. Diligent permits resource creation from any thread,
// unlike bgfx, but nothing here is synchronised and the context certainly is
// not.
//
// ⚠️ THE HEADER IS Diligent-FREE on purpose: the palette side and the state
// command hold one of these without pulling in Diligent's headers.

#include "ArchViz/ArchVizVertex.hpp"
#include "ArchViz/ClayLook.hpp"
#include "ArchViz/RayTracedView.hpp"
#include "ArchViz/SectionCaps.hpp"
#include "ArchViz/SectionPlane.hpp"
#include "ArchViz/TechnicalEdges.hpp"
#include "ArchViz/TemporalConvergence.hpp"
#include "ArchViz/DiligentShadowMap.hpp"
#include "ArchViz/SceneCmdQueue.hpp"
#include "ArchViz/GhPreviewLayer.hpp"  // GhPreviewLayer::DrawParams
#include "ArchViz/StorySliceLayer.hpp" // StorySliceLayer::DrawParams
#include "ArchViz/Uniforms.hpp"
#include "ArchViz/ViewerMemory.hpp"
#include "ArchViz/ViewerSettings.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Diligent {
struct IRenderDevice;
struct IDeviceContext;
struct ITextureView;
struct SamplerDesc;
} // namespace Diligent

namespace geomsrv {
namespace archviz {

class Camera;
struct SunCylinder;
struct SunPathSceneGeometry; // ArchViz/SunPathScene.hpp
namespace planting {
struct PlantingSchemeGeometry; // ArchViz/PlantingSchemeScene.hpp
}
namespace diagram {
struct DiagramView; // ArchViz/DiagramView.hpp
}

// Defined in DiligentShaders.hpp, which this header deliberately does not pull
// in: it carries every shader source string in the renderer.
struct DiligentSceneConstants;

// What the renderer has actually done with a sun study.
//
// ⚠️ THIS EXISTS BECAUSE "SHOWN" WAS A PRODUCER-SIDE FICTION. Tapioca.ShowSunStudy
// builds the side cars and pushes them into SceneCmdQueue; that push SUCCEEDS
// whether a viewport is running, starting, tearing down, or was never opened at
// all -- the queue is a singleton and a command with no consumer simply waits in
// it until something calls Clear(). So the verb could report "6 elements handed
// to the viewer" for a study that was never drawn, and the only honest record of
// what happened lived on the render thread.
//
// On 2026-09-15 that is exactly what happened: five studies were pushed, the
// viewport was started two minutes later by an unrelated offscreen capture whose
// own startup clears the queue, and the smoke log said PASS five times over a
// model that had never been tinted. Nothing in the picture, and nothing in the
// command's answer, said so.
//
// Every field here is written by the render thread and read through the
// viewport's stats snapshot. THE PAIR `elementsNamed` / `elementsAttached` IS THE
// DIAGNOSIS, like `materials`/`materialMisses` above it: named-and-none-attached
// is a refusal, named-and-some-attached is a partially tinted building, and zero
// named means no study ever arrived.
struct SunStudyOverlayStatus {
    // Empty means no study is resident. ⚠️ NOT THE SAME AS "the last one was
    // refused" -- `rejection` says that, and a refusal deliberately leaves the
    // id so a caller can see WHICH study was turned away.
    std::string studyId;
    uint64_t version = 0;
    uint32_t analysisKind = 0; // SunStudyAtlasUpload::analysisKind
    uint32_t atlasWidth = 0;
    uint32_t atlasHeight = 0;
    // What the COMMAND asked to show, and the day the shadow views can scrub:
    // step count (0 = no per-step bits), solar noon, each step's minute of day.
    uint32_t debugMode = 0;
    uint32_t stepCount = 0;
    uint32_t noonStep = 0;
    std::vector<uint16_t> stepMinutes;
    float quantumHours = 0.25f;
    // The study's size, for the machine-limits readout.
    uint64_t sampleCount = 0;
    double analysedArea = 0.0;
    bool patchDomain = false;
    bool preview = false;
    size_t elementsNamed = 0;
    size_t elementsAttached = 0;
    // Why the others were turned away, split because the two mean different
    // things: a triangle-count mismatch is a different extraction, a hash
    // mismatch is the same triangle count reordered or retopologised.
    size_t refusedTriangleCount = 0;
    size_t refusedTopologyHash = 0;
    // How many times an atlas image has actually been handed to the GPU, and how
    // many bytes went with it. ⚠️ THE COUNTER IS THE ONLY WAY TO SEE A PER-FRAME
    // UPLOAD, which costs nothing visible and everything measurable.
    uint64_t atlasUploads = 0;
    uint64_t atlasBytesUploaded = 0;
    // The depth mode the tint pass is using -- see SunStudyDepthMode.
    uint32_t depthMode = 0;
    // Frames the tint pass ran, and elements tinted across them.
    uint64_t tintFrames = 0;
    uint64_t tintElementsDrawn = 0;
    // ⚠️ THE ONE COUNTER THAT SEPARATES A LIFECYCLE FAULT FROM A SHADING ONE. It
    // rises when the scene draws an element whose side buffer is not bound --
    // i.e. the model is on screen and its tint is not, for that frame.
    uint64_t framesSkippedIncompleteBinding = 0;
    // Empty when the resident study was accepted whole. Otherwise a sentence
    // saying what was wrong with the last one offered.
    std::string rejection;
    // An atlas is resident AND at least one element is bound to it, so the tint
    // pass has something to draw. This is the flag that answers "is it on".
    bool drawing = false;
};

struct DiligentSceneStats {
    size_t elements = 0;
    size_t triangles = 0;
    size_t vertices = 0;
    size_t gpuBytes = 0;
    size_t pending = 0;
    size_t drawCalls = 0;
    size_t meshCommits = 0; // of those draws, how many committed resources (D3D12 descriptors)
    // ⚠️ THESE TWO TOGETHER ARE THE DIAGNOSIS FOR A WHITE BUILDING, which is
    // otherwise indistinguishable from a white building: 0 materials = the
    // table never arrived; N materials with misses = the pool was renumbered
    // under us.
    size_t materials = 0;
    size_t materialMisses = 0;
    // #252: materials naming a texture, the images on the GPU, and the last drawn frame's
    // textured ranges: bound, naming an image the GPU lacks, gated off (Impl::textureLane).
    size_t texturedMaterials = 0;
    size_t textureImages = 0;
    uint32_t texturedRanges[3] = {};
    size_t transparentRanges = 0;
    size_t pointLayers = 0;
    size_t pointNodes = 0;
    size_t points = 0;
    size_t visiblePoints = 0;
    size_t pointGpuBytes = 0;
    size_t pointDrawCalls = 0;
    // ---- the storey slices (the section overlay) ---------------------------
    // ⚠️ THE PAIR IS THE DIAGNOSIS, exactly like `materials`/`materialMisses`
    // above. `storeySlices` > 0 with `storeySliceVertices` 0 cannot happen;
    // `storeySlices` 0 while the toggle is on means the extraction pass never
    // pushed a set -- either the storey read failed, or the pass that would have
    // built it was partial. Neither is visible in the picture, which shows
    // nothing in both cases and in the "the planes miss the model" case too.
    size_t storeySlices = 0; // storeys that actually produced an outline
    size_t storeySliceVertices = 0;
    size_t storeySliceFillVertices = 0;
    double storeySliceAreaM2 = 0.0;
    bool storeySliceLayerReady = false;
    // The plan view's cut (ExtractionWorker::SetPlanCut): whether a pass has cut it -- false is
    // "not yet", not "nothing there" -- its outline's vertices and the area it encloses.
    bool planCutReceived = false;
    size_t planCutVertices = 0;
    double planCutAreaM2 = 0.0;
    // The section plane's caps (SectionCaps.hpp): closed, open and refused, for the HUD.
    SectionCapCounts sectionCaps;
    // The ray-traced style (#231): state, samples, and why it cannot run when it cannot.
    RayTracedStats rayTraced;
    // #14: what the scene holds, GPU and CPU, and the traced build's cost (ViewerMemory.hpp).
    ViewerMemory memory;
    // ⚠️ `sunApplied` false means no SetEnvironment ever arrived and the shader
    // is running on a hardcoded default -- indistinguishable from a real sun by
    // eye, and the first thing to check when the model reads flat.
    // The sun study overlay, as the render thread has it. See the struct.
    SunStudyOverlayStatus sunStudy;
    bool sunApplied = false;
    bool sunBelowHorizon = false;
    float sun[3] = { 0.0f, 0.0f, 1.0f };
    float ambient = 0.35f;
    // The sun ACTUALLY IN USE, as angles, and whether it came from the HUD
    // rather than from Archicad. ⚠️ Reported separately from `sun` so a log can
    // never claim Archicad's sun while showing an overridden one.
    bool sunOverridden = false;
    // ⚠️ TWO AZIMUTHS, AND CONFUSING THEM IS THE WHOLE HISTORY OF THIS FEATURE.
    //   sunAzimuthDegrees   MODEL space, counterclockwise from +X. This is
    //                       sunAngXY, it is what the shader's vector encodes,
    //                       and it is reported in [-180, 180].
    //   sunBearingDegrees   COMPASS, clockwise from geographic north, [0, 360).
    //                       `northDegrees - sunAzimuthDegrees`. This is the one
    //                       Archicad's dialogs show, so it is the only one a
    //                       user can compare a number against.
    // A live report of "Archicad says 240, the viewer says -120" was these two
    // quantities, unlabelled, in different ranges -- so both are carried now and
    // both are labelled wherever they are printed.
    float sunAzimuthDegrees = 0.0f;
    float sunBearingDegrees = 0.0f;
    float northDegrees = 90.0f;
    float sunAltitudeDegrees = 0.0f;
    // ⚠️ THE PLACE AND MOMENT THE SUN CAME FROM, so "the viewer's sun is wrong"
    // can be told apart from "the viewer is reading a different project's place
    // settings" without opening a log. The angles above are Archicad's STORED
    // ones; `computed*` is what this date and place would imply, carried purely
    // so a project whose sun was typed by hand names itself.
    float latitudeDegrees = 0.0f;
    float longitudeDegrees = 0.0f;
    float siteAltitudeMetres = 0.0f;
    uint16_t year = 0, month = 0, day = 0, hour = 0, minute = 0;
    bool summerTime = false;
    bool haveComputedSun = false;
    float computedAzimuthDegrees = 0.0f;
    float computedAltitudeDegrees = 0.0f;
    // ⚠️ `shadowReady` false with `shadowFitted` true means the map exists but
    // the sun's frustum could not be fitted this frame (no bounds, or a
    // degenerate sun) -- the scene then renders UNSHADOWED, which is the correct
    // fallback and is otherwise indistinguishable from shadows being switched
    // off. `shadowResolution` 0 means the map was never created at all.
    bool shadowReady = false;
    bool shadowFitted = false;
    uint32_t shadowResolution = 0;
    float shadowTexelMetres = 0.0f;
    uint32_t shadowCascades = 0;
    uint32_t shadowMode = 0;
    int shadowFilterSize = 0;

    // ---- the HDR environment ------------------------------------------------
    // ⚠️ `environmentAverage` IS NOT DECORATION. A sky that loads, resamples and
    // uploads perfectly but happens to be black renders EXACTLY like a texture
    // that was never bound, and no debug view separates them. One number does.
    // `environmentError` is the only place a deferred load's failure survives,
    // since SetEnvironmentMap returns before the load is attempted.
    bool environmentLoaded = false;
    bool environmentActive = false; // loaded AND enabled AND intensity > 0
    uint32_t environmentMipLevels = 0;
    float environmentAverage[3] = { 0.0f, 0.0f, 0.0f };
    std::string environmentPath;
    std::string environmentError;
    // ---- RE51.B6: whether the mip chain is a real GGX prefilter -------------
    // ⚠️ NOTHING ON SCREEN SEPARATES THESE. A prefiltered chain and a
    // box-filtered one are both "a blurrier sky at higher roughness"; the only
    // way to know which one a reflection is reading is to ask.
    // `environmentPrefilterError` names the fallback's reason and is empty when
    // the prefilter ran.
    bool environmentPrefiltered = false;
    uint32_t environmentPrefilteredMips = 0;
    double environmentPrefilterMs = 0.0;
    std::string environmentPrefilterError;

    // ---- RE51.B9: the exposure the light implies ----------------------------
    // ⚠️ REPORTED EVEN WHEN NOT APPLIED. `autoExposureEnabled` says whether it
    // reached the shader; `autoExposure` and `sceneLuminance` are computed every
    // frame regardless, so one live run produces the number that decides whether
    // middle grey is the right target for this project.
    bool autoExposureEnabled = false;
    float autoExposure = 0.0f;
    float sceneLuminance = 0.0f;
    float appliedExposure = 0.0f;
    // ⚠️ THE MANUAL VALUE, REPORTED EVEN WHILE AUTO IS DRIVING. Without it the
    // drift check has nowhere to look: `appliedExposure` is the estimate once
    // auto is on, and the two defaults that drifted apart once already
    // (DiligentHud::exposure and DiligentSceneImpl::exposure) would go
    // unwatched for exactly as long as auto stayed enabled.
    float fixedExposure = 0.0f;
    float whiteBalanceGains[3] = { 1.0f, 1.0f, 1.0f };
    // The mean linear reflectance of the surface pool -- the auto exposure's
    // other input, and the one that comes from the model rather than the sky.
    float meanAlbedo = 0.0f;

    // ---- RE51.C3: the occlusion radius actually in effect, in world metres ---
    // ⚠️ REPORTED BECAUSE IT IS DERIVED. A radius the renderer chose from the
    // model's bounds is invisible from outside, and it is the first number to
    // suspect when the contact shadows are too subtle or the whole image dims.
    float aoRadiusMetres = 0.0f;

    // ---- RE51.C8: whether temporal anti-aliasing actually ran ---------------
    // ⚠️ THE PAIR IS THE DIAGNOSIS, like `materials`/`materialMisses` above.
    // Jitter is applied to the projection by a pass that runs BEFORE the one
    // that resolves it, and the resolve falls back to the raw jittered target
    // without saying so. `taaJitterPixels` non-zero with `taaResolved` false is
    // therefore the exact signature of "the image shakes and TAA is not fixing
    // it" -- and it is otherwise indistinguishable, by eye, from TAA running
    // badly. Both zero with the toggle on means the jitter never reached
    // rasterisation, which is a different fault with a different cause.
    bool taaResolved = false;
    // RE51.C7. ⚠️ THE PAIR IS THE DIAGNOSIS, like taaResolved/taaJitterPixels.
    // Depth history without colour history means SSR is sampling the CURRENT
    // frame for every reflection and can never converge -- reflections still
    // appear, so nothing in the picture says so.
    bool ssrDepthHistory = false;
    bool ssrColorHistory = false;
    float taaJitterPixels[2] = { 0.0f, 0.0f };
    // #247/#248: the still-camera mean (ArchViz/TemporalConvergence). Converged with jitter
    // non-zero is impossible by construction; seeing it means the jitter came from elsewhere.
    TemporalStatus temporal;

    // ---- RE51.B2: how far the substance join actually got --------------------
    // ⚠️ COVERAGE IS THE WHOLE MEASUREMENT AND IT IS NOT A SUCCESS RATE.
    // BuildingMaterialSignal refuses whenever its two signals disagree, and
    // SubstanceJoin refuses again whenever a surface is shared across
    // substances -- so a low number is a property of the project's attributes
    // and of how its surfaces are reused, not a failure. What WOULD be a failure
    // is zero with a non-empty pool, which says the element-index join is wrong.
    // The per-substance breakdown is what separates those two.
    size_t substanceNamed = 0;
    // Indexed by Substance's own enum values, so index 0 is the refusals.
    size_t substanceCounts[7] = {};
    // How many elements draw highlighted. ⚠️ THIS IS THE ONE NUMBER THAT
    // SEPARATES "the bridge never delivered the selection" from "the tint is not
    // visible": a selection of three in Archicad and 0 here is the former, 3
    // here and nothing on screen is the latter, and by eye they are one symptom.
    size_t selected = 0;
};

class DiligentScene final {
  public:
    DiligentScene ();
    ~DiligentScene ();
    DiligentScene (const DiligentScene&) = delete;
    DiligentScene& operator= (const DiligentScene&) = delete;

    // Compiles the shaders and builds the pipeline states. The two formats come
    // from the swap chain: a PSO records the formats it renders into, so a
    // mismatch fails at creation rather than at draw time. `error` carries the
    // reason on false -- an alert cannot.
    bool Init (Diligent::IRenderDevice* device, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
               std::string& error);
    void Shutdown ();
    bool IsReady () const;

    // A mesh that is not an Archicad element: the debug cube, the axis gnomon.
    // Kept separate from the element map so a real extraction
    // does not remove them and they need no GUID. Drawn with the material
    // colour white, so their own vertex colours come through unchanged.
    bool AddStaticMesh (Diligent::IRenderDevice* device, const char* name, const ArchVizVertex* vertices,
                        size_t vertexCount, const uint16_t* indices, size_t indexCount, std::string& error);
    void ClearStaticMeshes ();

    // An OVERLAY mesh is drawn by DrawOverlay and by nothing else: the axis
    // gnomon, which belongs in a corner of the screen at a fixed size rather
    // than in the world.
    //
    // ⚠️ IT IS A SEPARATE LIST BECAUSE A WORLD-SPACE GNOMON DOES NOT WORK, and
    // that was found the expensive way: a two-metre gnomon at the project origin
    // is, in an ordinary project, INSIDE THE GROUND FLOOR SLAB. The first live
    // run of the real model reported it simply absent, and "buried in the
    // geometry" and "never uploaded" look identical from outside.
    bool AddOverlayMesh (Diligent::IRenderDevice* device, const char* name, const ArchVizVertex* vertices,
                         size_t vertexCount, const uint16_t* indices, size_t indexCount, std::string& error);

    // Drain up to `maxCommands` from SceneCmdQueue and apply them.
    //
    // ⚠️ BOUNDED, AND THAT IS THE POINT. A full extraction queues thousands of
    // elements; uploading them all in one frame stops the viewer presenting for
    // a second and takes that second out of Archicad's UI thread too. Returns
    // how many it applied.
    size_t Consume (Diligent::IRenderDevice* device, size_t maxCommands, Diligent::IDeviceContext* context = nullptr);
    std::shared_ptr<const Snapshot> CommittedCapture () const;

    // Everything visible, opaque pass then transparent pass. `viewProj` is
    // MatrixMath's row-major product, uploaded unchanged (DiligentShaders.hpp
    // explains why that is the transpose the shader wants).
    //
    // ⚠️ `eye` IS NOT DERIVED HERE. The pixel shader needs the camera position
    // to decide which side of a face it is looking at; Camera already has it
    // exactly, and re-deriving a value someone holds is how the two quietly
    // stop agreeing.

    // Fill the sun's depth buffer from the current geometry and sun.
    //
    // ⚠️ CALL IT BEFORE BINDING THE MAIN RENDER TARGETS, and expect it to leave
    // NOTHING bound: it swaps the render targets to the shadow map and unbinds
    // them again. Returns false when there was nothing to fit a frustum to, in
    // which case Draw renders unshadowed rather than wrong.
    bool RenderShadowMap (Diligent::IDeviceContext* context, const float view[16], const float projection[16]);
    // Disabling clears the current fit so Draw cannot sample the previous
    // frame's shadow while leaving the map resource ready for re-enabling.
    void SetShadowsEnabled (bool enabled);
    void SetShadowSettings (const DiligentShadowSettings& settings);

    // ⚠️ `colorTarget` AND `depthTarget` ARE PARAMETERS BECAUSE THIS FUNCTION
    // NOW BINDS THEM ITSELF, AND IT DOES THAT BECAUSE NOT DOING SO PRODUCED A
    // GREY VIEWPORT ON 2026-08-21. Draw used to inherit whatever the frame loop
    // had bound. That held for as long as nothing in between rebound anything
    // -- and then TWO passes inside this very call started doing exactly that:
    // the ambient-occlusion prepass (RE51.C3), which renders the G-buffer and
    // ends with SetRenderTargets(0, ...), and the environment prefilter
    // (RE51.B6), which renders into the environment map's own mip chain when an
    // HDR arrives. After either one, every subsequent draw in the frame went
    // nowhere. Nothing errored: the geometry simply stopped appearing while the
    // G-buffer debug views -- which bind their own target at the end -- kept
    // working perfectly, which is what made it look like a shading fault rather
    // than a binding one.
    //
    // ⚠️ THE DEPTH VIEW IS NOT CLEARED HERE. The frame loop clears it once,
    // deliberately, before navigation; clearing it again would discard the
    // shadow pass's and the prepass's contribution to this frame's ordering.
    void Draw (Diligent::IDeviceContext* context, Diligent::ITextureView* colorTarget,
               Diligent::ITextureView* depthTarget, const float view[16], const float proj[16],
               const float viewProj[16], const float motionViewProj[16], const float eye[3], const float jitter[2],
               CullMode cull, int debugView, float nearClip, float farClip, float focusDistance, uint32_t frameIndex,
               bool surfaceFocus = false, float surfaceContextOpacity = 0.38f, bool surfaceWhiteModel = false);

    // Render opaque geometry into the shader-readable normal/depth G-buffer,
    // then resolve one channel to the viewport target.
    void DrawGBufferDebug (Diligent::IDeviceContext* context, Diligent::ITextureView* colorTarget, const float view[16],
                           const float proj[16], const float viewProj[16], const float eye[3], float nearClip,
                           float farClip, float focusDistance, bool perspective, uint32_t frameIndex, CullMode cull,
                           int debugView);

    // Shaded, wireframe, or both. ⚠️ WIREFRAME IS AN OVERLAY REQUIREMENT, NOT A
    // STYLE -- see SceneRenderMode in ViewerSettings.hpp for why.
    void SetRenderMode (SceneRenderMode mode);
    SceneRenderMode RenderMode () const;
    void SetWireframeSettings (float tessellationFactor, float lineWidthPixels);
    // The HUD's side of the sun study tint: the hours range (outside it drawn
    // neutral, or not at all), a view chosen over the commanded one, and the
    // single shadow's step. RENDER THREAD, from the HUD.
    void SetSunStudyView (const SunStudyViewSettings& view);
    // The study the tint is drawing, or empty. RENDER THREAD.
    std::string ShownSunStudyId () const;
    // Its SunStudyAtlasUpload::analysisKind: 0 the sun study, 1 visibility.
    uint32_t ShownAnalysisKind () const;
    // What it is drawing from, whole (no incremental base): an Analysis tab keeps
    // it to put back on screen. RENDER THREAD.
    std::shared_ptr<const SunStudyAtlasUpload> ShownAnalysisPayload () const;
    bool RestoreAnalysisPayload (Diligent::IRenderDevice* device, Diligent::IDeviceContext* context,
                                 const SunStudyAtlasUpload& study);

    // How well surfaces are lit. ⚠️ A SEPARATE AXIS FROM RenderMode, not more
    // cases of it -- ViewerSettings.hpp says why, and it is the CameraSyncMode
    // lesson applied before rather than after the fact. It needs no new PSO: the
    // quality rides in the constant buffer and the pixel shader branches on it,
    // so switching costs one uniform rather than a pipeline rebuild.
    void SetRenderQuality (RenderQuality quality);
    RenderQuality GetRenderQuality () const;

    // ---- the HDR environment (PLAT-RE51) -----------------------------------
    //
    // ⚠️ THE LOAD IS DEFERRED TO THE RENDER THREAD, so this returns immediately
    // and CANNOT report whether the file was readable. Ask
    // `DiligentSceneStats::environmentError` a frame or two later -- the bus
    // thread has no device context, and doing the file read here is how a
    // renderer acquires a crash that reproduces only on slow disks.
    //
    // An empty path unloads.
    void SetEnvironmentMap (const char* path);
    // Intensity multiplies the sky's radiance; rotation turns it about Z, in
    // DEGREES at this boundary (radians in the constant buffer).
    void SetEnvironmentSettings (bool enabled, float intensity, float rotationDegrees);

    // Whether the loaded sky is also DRAWN behind the model. ⚠️ MUST BE FALSE
    // ON THE COMPOSITION OVERLAY: there the viewport is a transparent layer over
    // Archicad's own 3D window, and an opaque sky hides it completely.
    void SetEnvironmentBackground (bool enabled);

    // 0..1: how much of the analytic sun survives when an HDR sky is active.
    // An HDR with a visible sun disc already carries that light, so the two
    // double-count at full strength — see the HUD's `sun beside the sky`.
    void SetSunWithSkyWeight (float weight);

    // Realistic-quality grading. `exposure` is the pre-scale into the ACES
    // curve (0.6 reproduces the previously hard-coded look), `reflectance`
    // multiplies both specular terms (1 = physical), `roughnessBias` is added
    // to every material's roughness (negative = glossier).
    //
    // ⚠️ THESE COMPENSATE FOR SOURCE DATA, NOT FOR THE SHADER. See
    // DiligentSceneConstants::gradeParams: Archicad's surfaces are Blinn-Phong
    // percentages, and this project's read as matte almost everywhere.
    void SetGrading (float exposure, float reflectance, float roughnessBias);

    // The clay material override (issue #14 P2, ArchViz/ClayLook.hpp). Applied per draw
    // range in BOTH the forward and the G-buffer pass, so SSR and AO see the same surfaces
    // the image does. The sun study's own white model takes precedence while it is shown.
    void SetClayLook (const ClayLook& clay);

    // The model-wide technical / hidden-line edges (issue #14 P2, ArchViz/TechnicalEdges.hpp),
    // drawn by DrawLineOverlays before the selection's own edges.
    void SetTechnicalEdges (const TechnicalEdgeStyle& style);

    // The wireframe's line colour (the HUD's picker), straight into the overlay target as
    // kWireframeColor was; its default.
    void SetWireColor (const float rgba[4]);

    // The movable section plane (issue #14 P2, ArchViz/SectionPlane.hpp), placed against this
    // scene's own bounds every call. Stamped into every pass's constants (Impl::Upload).
    void SetSectionPlane (const SectionPlaneState& state);
    // The section's caps and section line (ArchViz/SectionCaps.hpp): cut on a worker from the
    // elements' retained triangles whenever the plane or the geometry changes, drawn by
    // DrawLineOverlays first, so edges and the selection draw over the poche.
    void SetSectionCapStyle (const SectionCapStyle& style);

    // The ray-traced display style (issue #231, ArchViz/RayTracedView.hpp): off unless set, and only
    // ever on a D3D12 device with inline ray tracing and the bundled DXC. The status says which.
    void SetRayTraced (const RayTracedSettings& settings);
    RayTracedStats RayTracedStatus () const;
    // Why this device cannot trace, or empty when it may try (the HUD greys the style out on it).
    std::string RayTracingRefusal () const;

    // ---- RE51.B9: the finishing controls that follow the LIGHT ---------------

    // Auto exposure. When on, `SetGrading`'s exposure is IGNORED and the value
    // is derived from the scene's own light each frame (ArchViz/AutoExposure).
    //
    // ⚠️ ON BY DEFAULT SINCE THE 2026-08-21 LIVE RUN. It shipped off for one
    // session because the estimate has a calibration constant and nobody had
    // compared what it chooses against a render they had looked at. That run
    // settled it: the fixed key was reported as "too bright and saturated",
    // which is what a fixed key does when the sky is brighter than the key
    // assumed. Both values are still reported every frame (Stats::autoExposure
    // beside Stats::fixedExposure) so the comparison stays available.
    void SetAutoExposure (bool enabled);

    void SetFinishing (float bloom, float sharpen);

    // White balance, as the temperature of the light being CORRECTED FOR.
    // 6500 K and tint 0 is the exact identity -- see AutoExposure.hpp.
    void SetWhiteBalance (float kelvin, float tint);

    // Physically based aerial perspective and sun shafts from DiligentFX's
    // epipolar scattering pass. It runs only on the Realistic HDR final path.
    void SetAtmosphere (bool enabled, float intensity, bool lightShafts, bool lightingOnly);

    // The camera's view-ray basis, for the sky background. Supplied rather than
    // derived because the scene has no camera — only the frame loop does.
    // `right` and `up` must already carry the projection plane's half-extent,
    // and are ZERO in a parallel projection.
    void SetCameraRays (const float right[3], const float up[3], const float forward[3]);

    // The surface's size in pixels, for the ONE thing that needs it: the
    // selection silhouette's offset is expressed in pixels and has to become NDC
    // somewhere. ⚠️ CALL IT BEFORE Draw ON ANY FRAME THE SIZE MAY HAVE CHANGED;
    // a stale size makes the outline the wrong thickness rather than absent,
    // which is much harder to notice.
    void SetViewportSize (uint32_t width, uint32_t height);

    // Override the sun with an explicit azimuth and altitude, in DEGREES.
    //
    // ⚠️ THIS EXISTS TO SETTLE A CONVENTION, not to be a lighting control. The
    // viewport's sun did not match Archicad's 3D window on the first live run
    // against a real project, and the two candidate readings of `sunAngXY`
    // (measured CCW from +X in model space, or measured from PROJECT NORTH)
    // differ by exactly the project's `north` -- which is invisible in any
    // project whose north is zero, and produces an entirely plausible shadow
    // either way. A guess cannot be falsified by looking, so the HUD offers the
    // angle directly and the user turns it until the shadows agree.
    //
    // `azimuth` is CCW from +X (east) looking down; `altitude` is above the
    // horizon. Passing enabled=false returns to Archicad's own computed sun.
    void SetSunOverride (bool enabled, float azimuthDegrees, float altitudeDegrees);

    // The overlay meshes only, with their own view-projection — the caller has
    // already set a small corner viewport and cleared its depth. Unshadowed and
    // unaffected by the sun: an orientation reference that changes brightness
    // with the time of day is a worse reference.
    void DrawOverlay (Diligent::IDeviceContext* context, const float viewProj[16], const float eye[3]);

    // The storey section overlay: every storey's cut, unioned, as a contour and
    // an optional low-opacity fill.
    //
    // ⚠️ IT UPLOADS LAZILY, HERE, rather than in `Consume`. Consume is handed a
    // device but no CONTEXT, and a vertex buffer cannot be filled without one --
    // the same deferred shape the environment map uses, and for the same reason.
    // The pending set is stashed by Consume and drained on the first draw after
    // it arrives.
    //
    // ⚠️ AND IT IS NOT GATED ON `offscreen`, unlike the plan anchors. A headless
    // capture is the whole reason the layer exists on the Diligent side -- a
    // massing feasibility study renders one and needs the storey contours in it.
    // ⚠️ IT ALSO INITIALISES THE LAYER, ON FIRST USE, which is why it takes the
    // target's formats. A PSO records what it renders into, so the layer cannot
    // be built until they are known -- and taking them here rather than caching
    // them at Init means a target rebuilt at a new format cannot leave the
    // overlay compiled against the old one. A failure is logged once and leaves
    // `storeySliceLayerReady` false; it never fails the scene, because the
    // overlay is an annotation on a building that renders fine without it.
    void DrawStorySlices (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t surfaceWidth,
                          uint32_t surfaceHeight, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                          const StorySliceLayer::DrawParams& params);
    // The plan view's cut, the same way: its own layer, its own pending set (SetPlanCut).
    void DrawPlanCut (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t surfaceWidth,
                      uint32_t surfaceHeight, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                      const StorySliceLayer::DrawParams& params);

    // ---- PLAT-RE151: occlusion for overlay content -------------------------
    // Rasterises the extracted model into the bound DEPTH buffer and writes no
    // colour at all, so that whatever draws next -- the Grasshopper preview
    // above all -- disappears where a wall of Archicad's building is in front
    // of it. Returns true when it actually drew.
    //
    // ⚠️ IT OCCLUDES AGAINST ARCHICAD'S *MODEL*, NOT AGAINST ARCHICAD'S
    // *PIXELS*, and there was no third option. Archicad's own depth buffer is
    // not reachable: even the Present hook, which owns Archicad's back buffer,
    // gets the swap chain and not the depth-stencil view Archicad drew with, and
    // capturing that would mean detouring OMSetRenderTargets on Archicad's own
    // context. The extraction worker already holds the model, so this
    // RECONSTRUCTS the occluding surface from the synced camera instead. The
    // limit that follows is real and must be stated rather than hidden: the
    // occlusion is only as good as the extraction and the camera match, and
    // camera lag puts the occlusion edge wrong by exactly the lag everything
    // else in the overlay already has.
    //
    // ⚠️ CALL IT IMMEDIATELY BEFORE THE CONTENT IT MUST OCCLUDE, and after the
    // scene. It writes into the frame's shared depth buffer, so a pass that runs
    // between the two and clears depth (DrawCornerGnomon does, deliberately)
    // undoes it.
    //
    // ⚠️ IT DECIDES FOR ITSELF WHETHER TO RUN, from OcclusionPrepass.hpp's pure
    // rule -- most importantly it is a NO-OP in the shaded modes, where the
    // opaque pass has already put the same depth in the same buffer. Calling it
    // unconditionally is correct and is what the frame loop does.
    bool DrawOcclusionDepth (Diligent::IDeviceContext* context, const float viewProj[16], bool enabled,
                             bool modelIsDrawn, uint32_t colorBufferFormat, uint32_t depthBufferFormat);

    // What a Grasshopper definition asked Archicad to show.
    //
    // ⚠️ IT PULLS FROM Preview/GhPreviewCache ITSELF RATHER THAN BEING HANDED A
    // SNAPSHOT. The producer is GhBridge's IO thread and the consumer is this
    // one; they have no object in common but the cache, and threading a snapshot
    // from one to the other would put the Grasshopper bridge in the renderer's
    // headers. The cache publishes immutable snapshots for exactly this.
    //
    // ⚠️ AND IT REBUILDS ONLY WHEN THE SNAPSHOT'S GENERATION MOVES. An unchanged
    // preview costs one integer compare per frame; orbiting, zooming and panning
    // change the CAMERA, which is `viewProj`, and cost nothing here at all. That
    // is the whole reason this layer holds no camera of its own -- navigation is
    // the viewport's, and a preview that had to be rebuilt when the view moved
    // would make a drag as expensive as a re-solve.
    //
    // ⚠️ IT INITIALISES THE LAYER ON FIRST USE, which is why it takes the
    // target's formats: a PSO records what it renders into, so taking them here
    // rather than caching them means a target rebuilt at a new format cannot
    // leave the overlay compiled against the old one. A failure is logged ONCE
    // and never fails the scene -- a preview is an annotation on a building that
    // renders fine without it.
    void DrawGhPreview (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t surfaceWidth,
                        uint32_t surfaceHeight, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                        const GhPreviewStyle& style, const GhPreviewLayer::DrawParams& params);

    // #201: the exploded massing diagram, after the model and depth-tested against it. `view`
    // is everything it reads (DiagramView.hpp): the live viewer fills it from DiagramModel,
    // RenderBench from a capture; null draws nothing and the next view explodes from the
    // assembled building again. Geometry uploads on a new publication only; the shown
    // spacing eases toward the view's with frame time, which moves translations, not bytes.
    struct DiagramFrameStats {
        uint64_t uploads = 0; // geometry uploads since the layer started
        size_t uploadedBytes = 0, draws = 0;
        size_t lineDraws = 0; // outlines and corner connectors
        double shownGap = 0;  // the shared storey gap on screen, m
    };
    DiagramFrameStats DrawDiagram (Diligent::IDeviceContext* context, const float viewProj[16],
                                   uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                                   const diagram::DiagramView* view);
    // The frame camera's world ray through a render-target pixel (Camera::CursorRay), set each
    // frame by SetDiligentCameraRays so the scene can pick the diagram exactly on the CPU.
    using CursorRayFn = std::function<void (int32_t px, int32_t py, float origin[3], float direction[3])>;
    void SetCursorRay (CursorRayFn ray);
    // #201: an exact CPU pick of the diagram at a click's pixel, against the frame being drawn.
    // True when a storey took the click: it becomes the diagram's selection and the model's is
    // cleared. False (Diagram Mode off, or a miss) leaves the click to the model's id pass;
    // a miss also clears the diagram's selection. Hidden source never wins: it is not drawn.
    bool PickDiagram (int32_t px, int32_t py);

    // For the HUD. `labels` non-zero while nothing is drawn is the answer to
    // "my text panel shows nothing"; `deferredKinds` is the answer to "my points
    // and planes never appear".
    void GhPreviewStats (size_t& meshIndices, size_t& lineVertices, size_t& labels, size_t& deferredKinds,
                         bool& truncated) const;

    // The analysis overlay: world-space drawables (the viewpoint isovist) drawn
    // depth-tested against the model, through a preview layer of its own.
    // `replacement` uploads new content named `key`; nullptr redraws what `key`
    // already names. Key 0 hides it. Call it after the scene, like the preview:
    // it lays down the model's occlusion depth itself when the pass did not.
    uint64_t AnalysisOverlayKey () const;
    void DrawAnalysisOverlay (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t surfaceWidth,
                              uint32_t surfaceHeight, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                              const GhPreviewDrawables* replacement, uint64_t key, bool modelIsDrawn,
                              const Camera& camera);

    // Dedicated exact-obstruction channel; key 0 hides without touching analysis.
    void DrawObstructionOverlay (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t surfaceWidth,
                                 uint32_t surfaceHeight, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                                 const GhPreviewDrawables* replacement, uint64_t key, bool modelIsDrawn);

    // The sun path (#179) as depth-tested scene geometry, so the model hides
    // what is behind it and lines keep a constant pixel width. Uploaded only
    // when `key` changes; key 0 hides it.
    void DrawSunCylinder (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t width, uint32_t height,
                          uint32_t colorFormat, uint32_t depthFormat, const SunCylinder* cylinder, bool selected,
                          Diligent::ITextureView* color, Diligent::ITextureView* depth);
    bool HitSunCylinder (const Camera& camera, const float viewProj[16], uint32_t width, uint32_t height, int x,
                         int y) const;
    void DrawSunPathOverlay (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t surfaceWidth,
                             uint32_t surfaceHeight, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                             const SunPathSceneGeometry* replacement, uint64_t key, bool modelIsDrawn);

    // A placed planting scheme (#278): translucent crown cylinders and the
    // lines joining each species, depth-tested like the sun path. Uploaded only
    // when `key` changes; key 0 hides it. `envelope` (the Fit tab's crowns at
    // the cursor) is uploaded only when `envelopeKey` changes; 0 hides it.
    void DrawPlantingSchemeOverlay (Diligent::IDeviceContext* context, const float viewProj[16], uint32_t surfaceWidth,
                                    uint32_t surfaceHeight, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                                    const planting::PlantingSchemeGeometry* replacement, uint64_t key,
                                    const planting::PlantingSchemeGeometry* envelope, uint64_t envelopeKey,
                                    bool modelIsDrawn);

    // ---- picking (PLAT-RE34) -----------------------------------------------
    // The same geometry, drawn as FLAT ID COLOURS into DiligentPickBuffer's id
    // target.
    //
    // ⚠️ `viewProj` IS THE DISPLAYED IMAGE'S NOMINAL, UNJITTERED CAMERA, and
    // that is the fix PLAT-RE136 is. It used to be a second matrix aimed at the cursor by
    // DiligentPickBuffer::Aim, which put two descriptions of one camera in the
    // code; every reported picking fault was the two disagreeing. Hand this the
    // nominal camera used to present the frame and pixel (x, y) of the id buffer
    // is pixel (x, y) of the picture, in every projection and at every DPI.
    //
    // ⚠️ THE CULL MODE MUST BE THE ONE Draw USED. A pick pass that culls
    // differently from the visible pass can resolve a click to the BACK face of
    // a surface the user cannot see, which reads as picking selecting a random
    // element behind the building.
    //
    // ⚠️ ONE DRAW PER ELEMENT, not per material range: the id is a property of
    // the element, so splitting by range would multiply the pass's cost by the
    // material count for an identical picture.
    void DrawIds (Diligent::IDeviceContext* context, const float viewProj[16], CullMode cull);

    // What the viewer knows about one element, for the hover callout.
    //
    // ⚠️ EVERYTHING HERE IS DERIVED FROM THE GEOMETRY THE RENDERER ALREADY HOLDS,
    // AND THAT IS A DELIBERATE LIMIT. An element's TYPE, layer, ID and storey all
    // live behind ACAPI, which the render thread may never call (CLAUDE.md) --
    // reaching them would mean a MainThreadGate hop per hover, i.e. ~3 ms of
    // Archicad's UI thread every time the mouse moves. Bounds, height and
    // triangle counts answer "is the viewer holding the same object Archicad
    // is", which is what an overlay comparison actually asks; a type name is a
    // separate feature with a separate cost (PLAT-RE45).
    struct ElementInfo {
        bool valid = false;
        std::string guid;
        bool selected = false;
        float boundsMin[3] = { 0.0f, 0.0f, 0.0f };
        float boundsMax[3] = { 0.0f, 0.0f, 0.0f };
        size_t triangles = 0;
        size_t vertices = 0;
        size_t materialRanges = 0;
        bool hasTransparency = false;
    };

    // By pick id (what the GPU readback gives) and by GUID (what the selection
    // bridge speaks). Both return `valid == false` for something no longer in the
    // scene, which is ORDINARY -- a live sync can remove an element between the
    // hover and the readback.
    ElementInfo InfoForId (uint32_t id) const;
    ElementInfo InfoForGuid (const std::string& guid) const;

    // The GUID an id colour maps back to. Empty for 0 (the cleared background --
    // "you clicked the sky") and for an id no longer in the scene, which is
    // ORDINARY rather than an error: the readback lands a few frames after the
    // click and a live sync may have removed the element in between.
    std::string GuidForId (uint32_t id) const;

    // Which elements draw highlighted. WHOLE SET, replacing -- Archicad's
    // selection is a set, and a delta protocol would have to survive a dropped
    // message to stay in step with it.
    void SetSelection (const std::vector<std::string>& guids);

    // The visibility roles to outline: Focus and Analysis, each in its own
    // colour. WHOLE SETS, like the selection; equal sets cost a compare, so the
    // HUD may call it every frame. Outline only -- no tint, no selection.
    void SetAnalysisHighlight (const std::vector<std::string>& focus, const std::vector<std::string>& analysis);
    // The sun study's blocking elements (#167), drawn as a selection is --
    // outline and edges -- in the obstruction colour. Whole set; equal sets
    // cost a compare. Focus and Analysis roles win over it.
    void SetObstructionHighlight (const std::vector<std::string>& blockers);

    // Which element the cursor is over, as a PICK ID rather than a GUID, and 0
    // for none. It gets its own silhouette so the user can see what a click
    // would take before making it (PLAT-RE136).
    //
    // ⚠️ AN ID, NOT A GUID, AND DELIBERATELY. The hover changes several times a
    // second; the id is what the readback already produced, and turning it into
    // a GUID here would mean a string lookup and a string copy per mouse move
    // for a value only ever compared back against the same id. It also makes
    // "the element vanished from the scene" a non-event: an id no element
    // carries simply outlines nothing.
    //
    // ⚠️ THE HOVER IS NOT A SELECTION and must never become one. It draws an
    // outline and nothing else -- no tint, no `selected` flag, no entry in
    // `selectionGuids`, so moving the mouse across the viewport cannot alter
    // what the properties panel describes or what the bridge would write back.
    void SetHoverId (uint32_t id);
    uint32_t HoverId () const;

    // The element the properties panel describes. Empty when nothing is selected.
    std::string PrimarySelectedGuid () const;
    size_t SelectionCount () const;
    std::vector<std::string> SelectedGuids () const;

    // The whole scene's AABB, elements only. False when no element has arrived:
    // framing an empty scene points the camera at the origin, which reads as
    // "the model failed to load" even when it simply has not arrived yet.
    bool SceneBounds (float outMin[3], float outMax[3]) const;
    // The selected elements' AABB, the same way. False when nothing selected has bounds.
    bool SelectionBounds (float outMin[3], float outMax[3]) const;

    DiligentSceneStats Stats () const;
    // #14 white-frame diagnostic (DiligentFrameFlashWatch): after Draw, on the targets it drew into.
    void WatchFrameFlash (Diligent::IDeviceContext* context, Diligent::ITextureView* target,
                          Diligent::ITextureView* depth, uint64_t frameIndex);
    // #14: the memory report alone, without the rest of Stats -- for the archviz.log line written
    // after a texture sync and a ray-traced build.
    ViewerMemory MemoryReport () const;

    // ---- RE51.C3: ambient occlusion in the ORDINARY path --------------------

    // Run the G-buffer geometry prepass and GTAO, and keep the result for the
    // next `Draw` to multiply into its ambient term.
    //
    // ⚠️ THIS IS A SECOND GEOMETRY PASS, AND IT IS THE FIRST TIME THE FORWARD
    // PATH HAS PAID FOR ONE. Every earlier G-buffer use was debug-only,
    // deliberately, so ordinary rendering stayed single-pass. Contact darkening
    // cannot be had without depth and normals for the whole frame, so the trade
    // is now made -- and it is made VISIBLY, behind an HUD toggle, rather than
    // by quietly doubling the cost of every frame.
    //
    // ⚠️ CALL IT BEFORE Draw, NOT AFTER. Calling it after would darken the NEXT
    // frame with THIS frame's occlusion, which under orbit reads as the shading
    // lagging the camera and is easy to mistake for a temporal effect.
    //
    // ⚠️ IT LEAVES NO RENDER TARGET BOUND, AND Draw REBINDS ITS OWN *BECAUSE OF
    // THIS*. Draw used to inherit the frame loop's binding; this prepass ends
    // with SetRenderTargets(0, ...) so the G-buffer can be sampled, and the
    // first live run after it landed rendered a GREY VIEWPORT with no geometry
    // and no error at all -- while the G-buffer debug views, which bind their
    // own target at the end, kept working perfectly. Do not "simplify" Draw
    // back to inheriting its targets.
    void PrepareAmbientOcclusion (Diligent::IDeviceContext* context, const float view[16], const float proj[16],
                                  const float viewProj[16], const float motionViewProj[16], const float eye[3],
                                  const float jitter[2], float nearClip, float farClip, float focusDistance,
                                  uint32_t frameIndex, CullMode cull);

    // Forget any prepared occlusion, so the next Draw shades without it. ⚠️ THE
    // FRAME LOOP MUST CALL THIS WHENEVER IT SKIPS THE PREPASS, or Draw keeps
    // multiplying in a texture that describes an older camera.
    void ClearAmbientOcclusion ();

    // ---- RE51.C2: real motion vectors ---------------------------------------
    //
    // Hand this frame's view-projection over to be the NEXT frame's previous
    // one. ⚠️ CALL IT ONCE, AFTER EVERY PASS THAT USED THIS FRAME'S CAMERA.
    // Calling it early makes a frame's motion vectors zero against itself, which
    // is silent -- temporal effects simply stop reprojecting and nothing on
    // screen says so until something moves fast.
    //
    // ⚠️ AND CALL IT ON EVERY PATH, INCLUDING THE DEBUG VIEWS. A frame that
    // skips it leaves the previous matrix two frames stale, so the next motion
    // vector is twice as long as the truth -- which reads as a temporal effect
    // over-shooting rather than as a missed call.
    void AdvanceFrame (const float viewProj[16]);

    // `intensity` scales the darkening only -- 0 is off, 1 is the effect at the
    // strength GTAO computed. ⚠️ SEPARATED FROM THE EFFECT'S OWN STRENGTH on
    // purpose: the breakdown's acceptance for C3 asks for exactly this, because
    // "more AO" and "a wider AO radius" are different requests and one slider
    // cannot serve both.
    // `radiusMetres` <= 0 means DERIVE IT FROM THE MODEL. ⚠️ THAT IS THE DEFAULT
    // AND IT MATTERS: DiligentFX's own default is 1.0 world unit, which is a
    // scale-free guess -- right for a scene measured in single metres, and a few
    // pixels wide on a thirty-metre massing block. The first live run reported
    // exactly that: "AO darkens whole scene, but soft contact shadow is not
    // visible".
    //
    // ⚠️ THE DERIVED VALUE IS A HEURISTIC, NOT A MEASUREMENT, and the slider is
    // the instrument that settles it. See DiligentSceneStats::aoRadiusMetres --
    // whatever is in effect is reported every frame, so one run with the slider
    // swept says whether the radius was the whole story or only half of it.
    void SetAmbientOcclusion (bool enabled, float intensity, float radiusMetres);

    // ---- RE51.C7: screen-space reflections ----------------------------------
    //
    // ⚠️ `intensity` scales how much of the SSR result is blended over the HDR
    // scene colour. 0 is off; 1 is the effect at full confidence.
    // `roughnessThreshold` gates which surfaces spawn rays: a surface rougher
    // than this gets no SSR, which is correct because a rough surface's
    // reflection is a diffuse blur that screen-space rays cannot represent.
    void SetScreenSpaceReflection (bool enabled, float intensity, float roughnessThreshold);
    // #232: the SSR march's thickness and step budget (DiligentScreenSpaceReflection::SetTuning).
    void SetScreenSpaceReflectionTuning (float thickness, uint32_t maxSteps);
    void ClearScreenSpaceReflection ();
    void PrepareScreenSpaceReflection (Diligent::IDeviceContext* context, const DiligentSceneConstants& constants,
                                       const float view[16], const float proj[16], const float viewProj[16],
                                       const float motionViewProj[16], const float eye[3], const float jitter[2],
                                       float nearClip, float farClip, float focusDistance, uint32_t frameIndex);

    // ---- RE51.C8: temporal anti-aliasing on genuine history ----------------
    void SetTemporalAntiAliasing (bool enabled, float stability);
    // `view` and `projection` are the UNJITTERED camera: with the projection they are the
    // still-camera mean's camera key (#247/#248), and a converged mean turns the jitter off here.
    void PrepareTemporalAntiAliasingFrame (Diligent::IDeviceContext* context, uint32_t frameIndex, const float view[16],
                                           const float projection[16], float jitteredProjection[16], float jitter[2]);
    void ResetTemporalAntiAliasingHistory ();
    // #247/#248: fold TAA's output into a mean while the camera and scene hold still, and present
    // the mean (ArchViz/TemporalConvergence). Needs TAA; off by itself when TAA does not run.
    void SetTemporalConvergence (const TemporalConvergenceSettings& settings);
    // #248: true when this frame's depth was redrawn without the jitter after the resolve; the
    // viewport's overlays then draw with the unjittered camera to match.
    bool OverlaysUnjittered () const;
    // #252: Archicad's material textures in the Realistic quality (Rendered, Ray traced). On by default.
    void SetMaterialTextures (bool enabled);

  private:
    void ApplySunStudy (Diligent::IRenderDevice* device, Diligent::IDeviceContext* context,
                        std::unique_ptr<SunStudyAtlasUpload> study);
    struct Impl;

    // Resize the G-buffer to the viewport and rebind the debug SRB. False when
    // any target failed to allocate, in which case nothing may sample them.
    bool EnsureGBufferTargets ();

    // Resize the offscreen HDR scene-colour target to the viewport and rebind
    // the resolve SRB. False when the target could not be allocated, in which
    // case Draw falls back to the LDR path. ⚠️ RENDER THREAD ONLY -- it creates
    // a GPU texture.

    // Implemented in DiligentScenePso.cpp, with the offscreen targets it feeds.
    bool CreateResolvePipelines (Diligent::IRenderDevice* device, uint32_t colorBufferFormat,
                                 const Diligent::SamplerDesc& envSampler, std::string& error);
    bool CreateSemanticWirePipeline (Diligent::IRenderDevice* device, uint32_t colorBufferFormat,
                                     uint32_t depthBufferFormat, std::string& error);
    bool CreateSelectionPipelines (Diligent::IRenderDevice* device, uint32_t colorBufferFormat,
                                   uint32_t depthBufferFormat, std::string& error);
    // The section's back-face pass, built on first use (DiligentSceneSection.cpp).
    bool CreateSectionBackPipelines (std::string& error);
    // DiligentSceneRayTraced.cpp: TraceView (the style), TraceReflections (#232), TraceSkyLight (#233).
    bool TraceSkyLight (Diligent::IDeviceContext* context, const DiligentSceneConstants& constants,
                        const float viewProj[16], const float eye[3], uint32_t frameIndex);
    bool CreateRayTracedPipeline (std::string& error);
    bool BuildRayTracedScene (Diligent::IDeviceContext* context, uint64_t key, std::string& error);
    bool PrepareRayTracedFrame (Diligent::IDeviceContext* context, const DiligentSceneConstants& constants,
                                const float viewProj[16], const float eye[3], uint32_t width, uint32_t height,
                                struct RayTracedConstants& c, uint64_t& key);
    void LatchRayTracingFailure (const std::string& why);
    Diligent::ITextureView* TraceReflections (Diligent::IDeviceContext* context,
                                              const DiligentSceneConstants& constants, const float viewProj[16],
                                              const float eye[3], Diligent::ITextureView* depth,
                                              Diligent::ITextureView* normal, Diligent::ITextureView* roughness,
                                              uint32_t frameIndex, float roughnessThreshold);
    Diligent::ITextureView* TraceView (Diligent::IDeviceContext* context, const DiligentSceneConstants& constants,
                                       const float viewProj[16], const float eye[3], Diligent::ITextureView* raster);
    Diligent::ITextureView* FadeInTraced (Diligent::IDeviceContext* context, struct RayTracedConstants& c,
                                          Diligent::ITextureView* traced, Diligent::ITextureView* raster, float weight);
    // ---- the sun study tint, all of it in DiligentSceneSunStudy.cpp ---------
    //
    // ⚠️ BUILT LAZILY ON THE FIRST STUDY, like the occlusion prepass and for
    // the same reason: nobody who never runs a sun study should pay an HLSL
    // compile for it, and a failure must LATCH rather than retry every frame.
    bool CreateSunStudyPipeline (Diligent::IRenderDevice* device, uint32_t colorBufferFormat,
                                 uint32_t depthBufferFormat, std::string& error);
    // Forget it. ⚠️ ALSO CALLED ON A FULL GEOMETRY BATCH: a side buffer is
    // indexed by triangle, so geometry that changed under a study leaves every
    // face reading a neighbour's tile -- which draws as a result.
    void ClearSunStudy ();
    // Bind (or re-bind) the resident study to whatever elements the scene holds
    // NOW. ⚠️ IDEMPOTENT AND CALLED AGAIN AT EVERY EndBatch, because the elements
    // a study describes are replaced wholesale by each extraction while the study
    // itself is unchanged. Re-validating per element -- by GUID and by index hash
    // -- is what tells a re-extraction of the SAME model (re-attach) apart from a
    // model that has actually changed (refuse, and say so).
    void AttachSunStudy (Diligent::IRenderDevice* device);
    // The tint pass itself. Drawn over the resolved image with depth EQUAL, so
    // it colours exactly the pixels the shaded pass produced.
    void DrawSunStudyTint (Diligent::IDeviceContext* context, DiligentSceneConstants& constants, CullMode cull);
    // The wireframe, the selection's edges and the silhouettes, in
    // DiligentSceneOverlayPasses.cpp. ⚠️ Draw() still decides WHEN it runs:
    // these are the marks that say where a thing ends, so the pass order is the
    // contract and it stays where it can be read in one place. `nearClip` is the
    // frame's near plane, which sizes the selection edges' depth pull.
    // The section plane's back faces and caps, rebuilt off-thread when stale (DiligentSceneSection.cpp).
    void DrawSectionCaps (Diligent::IDeviceContext* context, DiligentSceneConstants& constants, CullMode cull);
    void DrawLineOverlays (Diligent::IDeviceContext* context, DiligentSceneConstants& constants, CullMode cull,
                           bool drawWireframe, float nearClip);
    // Implemented in DiligentSceneOcclusion.cpp beside its one caller. ⚠️ NOT
    // CALLED FROM Init: it is built on first use so a compile failure latches
    // instead of retrying every frame, and so the pass compiles against the
    // formats of the target that is actually bound.
    bool CreateOcclusionDepthPipeline (Diligent::IRenderDevice* device, uint32_t colorBufferFormat,
                                       uint32_t depthBufferFormat, std::string& error);
    bool EnsureHdrTarget ();

    bool EnsureCoverageTarget ();
    bool EnsureSsrCompositeTarget ();
    // #247/#248, DiligentSceneTemporal.cpp: the still-camera mean's pipeline (built lazily) and
    // target, one step of it after TAA, and the teardown of TAA and the mean together.
    // StepTemporalConvergence returns the view the resolve should present (the mean), or null to
    // present TAA's output as before.
    bool EnsureTemporalMeanPipeline ();
    bool EnsureAccumTarget ();
    void ShutdownTemporal ();
    Diligent::ITextureView* StepTemporalConvergence (Diligent::IDeviceContext* context,
                                                     Diligent::ITextureView* taaColor, size_t pointDraws);
    // #247 idle: a converged, unchanged frame presents the mean over a depth-only redraw and
    // returns true; Draw then skips the scene passes and draws only what follows the resolve.
    bool PresentIdleFrame (Diligent::IDeviceContext* context, DiligentSceneConstants& constants,
                           Diligent::ITextureView* colorTarget, Diligent::ITextureView* depthTarget, CullMode cull,
                           bool drawSurfaces);
    // The opaque set, depth-only, with whatever camera the constants buffer holds.
    void DrawStableDepth (Diligent::IDeviceContext* context, CullMode cull, Diligent::ITextureView* depthTarget);
    // #248: on a jittered frame, redraw the opaque depth unjittered and switch `constants.viewProj`
    // to the unjittered camera for the passes after the resolve.
    bool EnsureStableDepthPipelines ();
    // #252, DiligentSceneMeshResources.cpp: the material table's images onto the GPU.
    void SyncAlbedoTextures (Diligent::IRenderDevice* device);
    Diligent::ITextureView* CopyTechnicalEdgeDepth (Diligent::IDeviceContext* context); // #14
    void UnjitterOverlays (Diligent::IDeviceContext* context, DiligentSceneConstants& constants, CullMode cull,
                           Diligent::ITextureView* colorTarget, Diligent::ITextureView* depthTarget, bool drawSurfaces);
    // The opaque geometry, into the G-buffer's MRTs. The SSR call follows with
    // transparent glass receivers without clearing, after AO has consumed the
    // opaque-only buffers.
    void RenderGBufferGeometry (Diligent::IDeviceContext* context, const float viewProj[16],
                                const float motionViewProj[16], const float eye[3], CullMode cull,
                                bool appendTransparent = false, bool glassOnly = false);

    void RememberScreenSpaceReflectionFrame (Diligent::IDeviceContext* context, Diligent::ITextureView* resolved);

    // RE51.C7. Composites SSR into the HDR colour and returns the texture the
    // rest of the frame must read. See the definition for why it is not part of
    // the resolve any more.
    Diligent::ITextureView* CompositeScreenSpaceReflection (Diligent::IDeviceContext* context,
                                                            DiligentSceneConstants& constants,
                                                            Diligent::ITextureView* sourceColor);

    Diligent::ITextureView* ExecuteAtmosphere (Diligent::IDeviceContext* context, Diligent::ITextureView* sourceColor,
                                               const float view[16], const float proj[16], const float viewProj[16],
                                               const float eye[3], float nearClip, float farClip, uint32_t frameIndex);

    Diligent::ITextureView* ExecuteTemporalAntiAliasing (Diligent::IDeviceContext* context,
                                                         Diligent::ITextureView* sourceColor, const float view[16],
                                                         const float proj[16], const float viewProj[16],
                                                         const float motionViewProj[16], const float eye[3],
                                                         const float jitter[2], float nearClip, float farClip,
                                                         float focusDistance, uint32_t frameIndex);

    // The occlusion radius in world metres: the HUD's override, or derived from
    // the model's bounds when that is zero. ⚠️ ONE DERIVATION, TWO CALLERS --
    // the ordinary prepass and the AO debug view. Two copies would let the view
    // that exists to DIAGNOSE the occlusion show a different occlusion from the
    // one being applied, which is the worst possible way for a debug view to be
    // wrong.
    float AmbientOcclusionRadius () const;
    std::unique_ptr<Impl> impl_;
};

} // namespace archviz
} // namespace geomsrv

#endif
