#ifndef EVP_ARCHVIZ_DILIGENTSCENEIMPL_HPP
#define EVP_ARCHVIZ_DILIGENTSCENEIMPL_HPP

// ArchViz/DiligentSceneImpl — the private state DiligentScene's three
// translation units share.
//
// ⚠️ THIS HEADER IS NOT PART OF THE INTERFACE, and the split is the reason it
// exists. `DiligentScene.hpp` is deliberately Diligent-FREE so the palette side
// can hold a scene without pulling in Diligent's headers; this one is the
// opposite, and only the scene's own .cpp files may include it. If a caller
// outside ArchViz needs something here, it belongs on `DiligentScene` as a
// method instead.
//
// The scene is one class over three files because it crossed the ~1,000-line
// cap, and the seam is what the pieces need from each other rather than where
// the middle happened to be:
//
//   DiligentScene.cpp          shaders, pipeline states, lifecycle
//   DiligentSceneGeometry.cpp  the element map, Consume, bounds, stats
//   DiligentSceneDraw.cpp      the passes: shadow map, main, overlay
//
// Everything they share is here, and nothing else is.

#include "ArchViz/DiligentScene.hpp"
#include "ArchViz/SunStudyCylinderContour.hpp"

#include "ArchViz/DiligentAmbientOcclusion.hpp"
#include "ArchViz/DiligentEpipolarLightScattering.hpp"
#include "ArchViz/DiligentPointCloudLayer.hpp"
#include "ArchViz/GhPreviewLayer.hpp"
#include "ArchViz/StorySliceLayer.hpp"
#include "ArchViz/DiagramLayer.hpp"
#include "ArchViz/DiagramLayout.hpp"
#include "ArchViz/DiligentScreenSpaceReflection.hpp"
#include "ArchViz/DiligentTemporalAntiAliasing.hpp"
#include "ArchViz/DiligentShaders.hpp" // DiligentSceneConstants, for UploadConstants below
#include "ArchViz/DiligentDepthRange.hpp"
#include "ArchViz/DiligentFrameFlashWatch.hpp"
#include <algorithm>
#include <future>
#include <memory>
#include "ArchViz/DiligentShadowMap.hpp"
#include "ArchViz/EnvironmentMap.hpp"
#include "ArchViz/SunShadowMath.hpp"
#include "ArchViz/SelectionHighlightStyle.hpp"
#include "ArchViz/SunStudyOverlay.hpp"

#include <windows.h>
#include <d3d11.h> // Must precede any Diligent D3D11 interop header (Probe 1a).
#include <Buffer.h>
#include <DeviceContext.h>
#include <GraphicsTypes.h>
// ⚠️ NO <MapHelper.hpp>. It lives in Diligent-GraphicsTools, a module the .apx
// does not link and would not otherwise need; IDeviceContext::MapBuffer is the
// same two calls without the dependency, and it is what
// archive/experiments/TransparencyProbe/src/PatternRenderer.cpp already does.
#include <PipelineState.h>
#include <RefCntAutoPtr.hpp>
#include <RenderDevice.h>
#include <Shader.h>
#include <ShaderResourceBinding.h>
#include <TextureView.h>

#include "Components/interface/GBuffer.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <cmath>
#include <string>
#include <vector>

namespace geomsrv {
namespace archviz {

using Diligent::RefCntAutoPtr;

// `kOpaqueAlpha` (the transparent-pass threshold) comes from MaterialTable.hpp
// -- one definition, so the two renderers cannot disagree about which surfaces
// blend.

constexpr int kCullModeCount = 3;
// EQUAL, LESS_EQUAL and ALWAYS -- see SunStudyDepthMode for why all three exist.
constexpr int kSunDepthModeCount = 3;
constexpr int kShadowModeCount = 4;

inline int ShadowModeIndex (DiligentShadowMode mode)
{
    const int index = int (mode) - int (DiligentShadowMode::Pcf);
    return index >= 0 && index < kShadowModeCount ? index : 0;
}
// Keep the render-target elements contiguous. GBuffer::Bind uses an element's
// index as its MRT slot by default, while depth is selected as the DSV and the
// motion target remains cleared-only until RE51.C2 supplies real vectors.
constexpr Diligent::Uint32 kGBufferNormal = 0;
constexpr Diligent::Uint32 kGBufferAlbedo = 1;
constexpr Diligent::Uint32 kGBufferRoughness = 2;
constexpr Diligent::Uint32 kGBufferMaterialData = 3;
constexpr Diligent::Uint32 kGBufferDepth = 4;
constexpr Diligent::Uint32 kGBufferMotion = 5;
constexpr Diligent::Uint32 kGBufferGeometryMask = (1u << kGBufferNormal) | (1u << kGBufferAlbedo) |
                                                  (1u << kGBufferRoughness) | (1u << kGBufferMaterialData) |
                                                  (1u << kGBufferDepth) | (1u << kGBufferMotion);

// ⚠️ THE MOTION TARGET'S ELEMENT INDEX IS 5 AND ITS MRT SLOT IS 4, AND WITHOUT
// THIS TABLE THEY WOULD DISAGREE. GBuffer::Bind defaults an element's MRT slot
// to its own index, but element 4 is the DEPTH buffer, which becomes the DSV and
// consumes no colour slot -- so motion would be bound at slot 5 while the pixel
// shader writes SV_TARGET4, and the vectors would land in nothing at all. The
// array lists the slot for each RENDER-TARGET element in mask order; depth is
// absent because Bind does not advance the cursor for it.
constexpr Diligent::Uint32 kGBufferRTIndices[5] = { 0, 1, 2, 3, 4 };

// ⚠️ IDs START AT 1, AND 0 IS RESERVED FOR "NOTHING". The pick target is cleared
// to zero, so a pixel of 0 means the ray missed every element -- "you clicked the
// sky". An element numbered 0 would be indistinguishable from empty space and
// would be selected every time the user clicked past the building.
constexpr uint32_t kNoPickId = 0;

// The three cull modes, as Diligent's rasterizer states.
//
// ⚠️ THESE MIRROR bgfx's D3D11 MAPPING EXACTLY, AND THAT IS THE POINT. bgfx
// sets `FrontCounterClockwise = false` and then maps BGFX_STATE_CULL_CW to
// D3D11_CULL_FRONT and CULL_CCW to D3D11_CULL_BACK (renderer_d3d11.cpp,
// s_cullMode). So "CW" does not mean "clockwise faces are front" -- it means
// cull whatever is clockwise ON SCREEN. Reproducing the mapping rather than
// reasoning it out afresh means the Diligent viewer shows the same faces as the
// bgfx one on the same setting, which is the only way "the port changed the
// picture" stays separable from "the port broke culling".
inline Diligent::CULL_MODE ToDiligentCull (CullMode cull)
{
    switch (cull) {
        case CullMode::Cw:
            return Diligent::CULL_MODE_FRONT;
        case CullMode::Ccw:
            return Diligent::CULL_MODE_BACK;
        case CullMode::None:
            return Diligent::CULL_MODE_NONE;
    }
    return Diligent::CULL_MODE_FRONT;
}

// The pipeline-state array index for a cull mode. ⚠️ THIS ORDER AND THE LOOP IN
// Init ARE ONE CONTRACT: index 0 is Ccw, 1 is Cw, 2 is None. Disagreeing does
// not fail, it draws the wrong faces.
inline int CullIndex (CullMode cull)
{
    switch (cull) {
        case CullMode::Ccw:
            return 0;
        case CullMode::Cw:
            return 1;
        case CullMode::None:
            return 2;
    }
    return 1;
}

// The cull mode an inverted-hull silhouette needs: the OTHER one.
//
// ⚠️ IT MUST TRACK THE VISIBLE PASS'S SETTING RATHER THAN BEING A CONSTANT.
// The hull works by drawing exactly the faces the visible pass throws away; with
// CullMode::None nothing is thrown away, so there is no hull to draw and the
// outline would paint a solid expanded copy of the model over the model. None
// stays None and the outline pass skips it.
inline CullMode InverseCull (CullMode cull)
{
    switch (cull) {
        case CullMode::Cw:
            return CullMode::Ccw;
        case CullMode::Ccw:
            return CullMode::Cw;
        case CullMode::None:
            return CullMode::None;
    }
    return CullMode::Ccw;
}

// How a selected, hovered or analysed element is marked: SelectionHighlightStyle.hpp.

struct Entry {
    std::string guid; // empty for a static mesh
    RefCntAutoPtr<Diligent::IBuffer> vertexBuffer;
    RefCntAutoPtr<Diligent::IBuffer> indexBuffer;
    RefCntAutoPtr<Diligent::IBuffer> wireEdgeBuffer;
    // #14: the world length of the edges each crease tier draws, for the technical edges' density
    // fade (TechnicalEdges.hpp). Measured with the wire masks, at upload.
    TechnicalEdgeLengths technicalEdgeLengths;
    // #252: the texture coordinates (float2 per vertex) at vertex slot 1, for the shaded mesh
    // pipelines; zeros for an entry Archicad gave none. Every entry has one (CreateUvBuffer).
    RefCntAutoPtr<Diligent::IBuffer> uvBuffer;
    // ---- the sun study side car (one SunFaceMap per RENDERED triangle) ------
    // Null unless a study named this element. ⚠️ BOUND BY THE TINT PASS ONLY:
    // no other pass declares it, so an element without one costs nothing and the
    // ordinary vertex format is untouched.
    RefCntAutoPtr<Diligent::IBuffer> sunFaceBuffer;
    // What the upload's SOURCE mesh hashed to. The study's side buffer is
    // matched against this before it is accepted -- see MeshGroups.hpp.
    uint64_t topologyHash = 0;
    Diligent::Uint32 vertexCount = 0;
    Diligent::Uint32 indexCount = 0;
    bool indices32 = true;
    std::vector<MaterialRange> ranges;
    uint32_t transparentRanges = 0;
    uint32_t unmappedRanges = 0;
    size_t gpuBytes = 0;
    // Stable for as long as the entry lives; handed to the pick pass as a colour
    // and mapped back on readback. ⚠️ NOT THE INDEX IN `elements` -- that moves
    // when swap-and-pop removes an element, and a pick already in flight would
    // then resolve to whichever element took its place.
    uint32_t pickId = kNoPickId;
    bool selected = false;
    uint8_t analysisRole = 0; // 0 none, 1 Focus, 2 Analysis (SetAnalysisHighlight), 3 Obstruction
    bool seenThisBatch = false;
    // #201 Diagram Mode's source policy: presentation only. A hidden element stays uploaded,
    // selected and named; every pass that draws, casts, occludes or picks skips it.
    bool hidden = false;
    bool hasBounds = false;
    float boundsMin[3] = { 0.0f, 0.0f, 0.0f };
    float boundsMax[3] = { 0.0f, 0.0f, 0.0f };
    // The element's triangles kept on the CPU for the section caps (#14 P2, SectionCaps.hpp).
    // Shared, so a cap build in flight keeps its snapshot alive past an upsert or a removal.
    std::shared_ptr<const SectionMesh> sectionMesh;
};

// ---- the three draw helpers, shared by the forward and G-buffer passes ------
//
// ⚠️ THEY LIVE HERE BECAUSE TWO TRANSLATION UNITS DRAW THE SAME GEOMETRY, and
// they must do it identically. DiligentSceneDraw renders the image the user
// sees; DiligentSceneGBuffer renders the same triangles into the G-buffer that
// the occlusion and the debug views read. A second copy of "how a range is
// bound and drawn" would be free to drift, and the symptom of that drift is
// occlusion that does not line up with the shading it darkens -- which reads as
// a projection bug rather than as two copies of one loop.
inline void UploadConstants (Diligent::IDeviceContext* context, Diligent::IBuffer* buffer,
                             const DiligentSceneConstants& constants)
{
    Diligent::PVoid mapped = nullptr;
    context->MapBuffer (buffer, Diligent::MAP_WRITE, Diligent::MAP_FLAG_DISCARD, mapped);
    if (mapped != nullptr) {
        *static_cast<DiligentSceneConstants*> (mapped) = constants;
        context->UnmapBuffer (buffer, Diligent::MAP_WRITE);
    }
}

inline void BindMesh (Diligent::IDeviceContext* context, const Entry& e)
{
    // #252: slot 1 is the texture coordinates; a pipeline that does not declare it ignores it.
    Diligent::IBuffer* vertexBuffers[2] = { e.vertexBuffer, e.uvBuffer };
    const Diligent::Uint64 offsets[2] = { 0, 0 };
    context->SetVertexBuffers (0, e.uvBuffer != nullptr ? 2 : 1, vertexBuffers, offsets,
                               Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                               Diligent::SET_VERTEX_BUFFERS_FLAG_RESET);
    context->SetIndexBuffer (e.indexBuffer, 0, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

// #252: the mesh SRB's dynamic albedo map. Bound on every draw, a 1x1 white when the range has no
// texture, because a dynamic variable left unset fails Diligent's validation inside Archicad.
inline void BindAlbedo (Diligent::IShaderResourceBinding* srb, Diligent::ITextureView* view)
{
    if (srb != nullptr && view != nullptr)
        if (Diligent::IShaderResourceVariable* variable =
                srb->GetVariableByName (Diligent::SHADER_TYPE_PIXEL, "g_albedoMap"))
            variable->Set (view);
}

// What the mesh draws last set and committed, so a range commits only what changed.
//
// ⚠️ COMMIT ONLY WHAT CHANGED. On D3D12 every CommitShaderResources takes fresh descriptors for the
// SRB's DYNAMIC variables (AO, shadow map, albedo) from a heap shared by every frame in flight.
// Committing per range (#252) took three per range: a 15,000-element model exhausted it while
// loading and the driver crashed in CommitRootTables (2026-11-21). The constants are a dynamic
// buffer every draw re-binds by itself (Diligent's PrepareForDraw), so a range with the same
// pipeline, the same binding and no new texture needs no commit; an untextured range samples no
// texture (textureParams.x gates it), so whatever is bound serves it. Reset() wherever anything
// else sets a pipeline between two mesh draws.
struct MeshBinding {
    Diligent::IPipelineState* pso = nullptr;
    Diligent::IShaderResourceBinding* srb = nullptr;
    Diligent::ITextureView* albedo = nullptr;
    void Reset ()
    {
        *this = MeshBinding {};
    }
    // True when it committed.
    bool Use (Diligent::IDeviceContext* context, Diligent::IPipelineState* wantPso,
              Diligent::IShaderResourceBinding* wantSrb, Diligent::ITextureView* wantAlbedo, bool textured)
    {
        if (wantPso != pso) {
            context->SetPipelineState (wantPso);
            pso = wantPso;
            srb = nullptr;
        }
        if (wantSrb == srb && !(textured && wantAlbedo != albedo))
            return false;
        BindAlbedo (wantSrb, wantAlbedo);
        context->CommitShaderResources (wantSrb, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        srb = wantSrb;
        albedo = wantAlbedo;
        return true;
    }
};

inline void DrawEntryRange (Diligent::IDeviceContext* context, const Entry& e, const MaterialRange& r)
{
    Diligent::DrawIndexedAttribs draw;
    draw.NumIndices = r.indexCount;
    draw.FirstIndexLocation = r.firstIndex;
    draw.IndexType = e.indices32 ? Diligent::VT_UINT32 : Diligent::VT_UINT16;
    draw.Flags = Diligent::DRAW_FLAG_VERIFY_ALL;
    context->DrawIndexed (draw);
}

// #252: the shaded mesh pipelines' samplers, mutable variables and vertex layout, built once
// (DiligentSceneMeshResources.cpp). [0] is the PCF shadow representation, [1] the filterable one.
struct MeshPipelineResources {
    Diligent::SamplerDesc shadow, filterableShadow, env, albedo;
    Diligent::ImmutableSamplerDesc samplers[2][3];
    Diligent::ShaderResourceVariableDesc variables[2][3];
    Diligent::LayoutElement texturedLayout[4];
};
const MeshPipelineResources& MeshResources ();

// #252: the entry's texture-coordinate buffer, Archicad's where `uvs` has two per vertex.
bool CreateUvBuffer (Diligent::IRenderDevice* device, Entry& entry, const std::vector<float>& uvs,
                     uint32_t vertexCount);
// #252 diagnostic: logs the first textured elements' coordinate ranges and their most squeezed
// triangles, from the uploaded data itself (DiligentSceneMeshResources).
void LogUvRange (const std::string& guid, const std::vector<float>& vertices, const std::vector<uint32_t>& indices,
                 const std::vector<float>& uvs, uint32_t& logged);

// Vertex and index buffers for one mesh, replacing whatever the entry held.
// Shared by the element upserts and by the static/overlay meshes.
bool CreateMeshBuffers (Diligent::IRenderDevice* device, const char* name, Entry& entry, const void* vertices,
                        size_t vertexBytes, const void* indices, size_t indexBytes, std::string& error);

// The ray-traced style's GPU objects, defined in DiligentSceneRayTraced.cpp.
struct RayTracedGpu;

} // namespace archviz
} // namespace geomsrv

struct geomsrv::archviz::DiligentScene::Impl {
    // ⚠️ KEPT SO A DEFERRED LOAD CAN CREATE RESOURCES. The environment map is
    // loaded on the RENDER thread, frames after the bus asked for it, and the
    // device is not otherwise in scope there. It is a borrowed raw pointer, not
    // a RefCntAutoPtr, deliberately: the viewport owns the device and outlives
    // the scene, and taking a strong reference here is precisely the mistake
    // PLAT-RE39 spent a session on -- a second strong reference kept the device
    // alive past its own teardown and the viewport could then only be opened once.
    Diligent::IRenderDevice* device = nullptr;
    RefCntAutoPtr<Diligent::IShader> vs;
    RefCntAutoPtr<Diligent::IShader> ps[kShadowModeCount];
    RefCntAutoPtr<Diligent::IShader> shadowVs;
    RefCntAutoPtr<Diligent::IBuffer> constants;
    // One PSO per cull mode, twice: opaque and blended. A PSO is immutable, so
    // a state toggle is a different object rather than a state change -- the
    // whole stateless-design difference from bgfx::setState.
    RefCntAutoPtr<Diligent::IPipelineState> opaquePso[kShadowModeCount][kCullModeCount];
    RefCntAutoPtr<Diligent::IPipelineState> blendPso[kShadowModeCount][kCullModeCount];
    RefCntAutoPtr<Diligent::IShaderResourceBinding> opaqueSrb[kShadowModeCount][kCullModeCount];
    RefCntAutoPtr<Diligent::IShaderResourceBinding> blendSrb[kShadowModeCount][kCullModeCount];
    // The pick pass. A THIRD set rather than a reuse of the opaque one, because
    // a PSO records the formats it renders into and the pick target is an 8x8
    // RGBA8_UNORM, not the swap chain's sRGB back buffer.
    RefCntAutoPtr<Diligent::IShader> flatPs;
    RefCntAutoPtr<Diligent::IPipelineState> pickPso[kCullModeCount];
    RefCntAutoPtr<Diligent::IShaderResourceBinding> pickSrb[kCullModeCount];
    // The selection silhouette (PLAT-RE41) and the wireframe (PLAT-RE42). Both
    // are the flat pixel shader over the swap chain's formats; they differ in the
    // vertex shader and the rasterizer, so they are two PSO sets rather than one
    // with a flag.
    RefCntAutoPtr<Diligent::IShader> outlineVs;
    RefCntAutoPtr<Diligent::IPipelineState> outlinePso[kCullModeCount];
    RefCntAutoPtr<Diligent::IShaderResourceBinding> outlineSrb[kCullModeCount];
    // ⚠️ ONE WIREFRAME PSO, NOT THREE. Lines have no facing to cull -- culling a
    // wireframe removes half of every closed surface's edges, which reads as a
    // broken mesh rather than as a cull setting. CULL_MODE_NONE always.
    RefCntAutoPtr<Diligent::IPipelineState> wirePso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> wireSrb;
    RefCntAutoPtr<Diligent::IShader> wireVs;
    RefCntAutoPtr<Diligent::IShader> wireHs;
    RefCntAutoPtr<Diligent::IShader> wireDs;
    RefCntAutoPtr<Diligent::IShader> wireGs;
    RefCntAutoPtr<Diligent::IShader> wirePs;
    RefCntAutoPtr<Diligent::IPipelineState> semanticWirePso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> semanticWireSrb;
    bool semanticWireSupported = false;

    // ---- the selection's own pipelines (#118), DiligentScenePso.cpp ----------
    // Built on the first frame anything is marked, and once: a failure latches
    // (`initFailed`) and the marks fall back to the outline rings alone.
    struct SelectionPipelines {
        // Depth only, at the visible pass's cull, so a TRANSPARENT marked element
        // has the depth its outline hull and its hidden edges are measured
        // against. Glass writes none, and without it the whole expanded hull
        // shows through the glass as a solid fill.
        RefCntAutoPtr<Diligent::IPipelineState> depthPso[kCullModeCount];
        RefCntAutoPtr<Diligent::IShaderResourceBinding> depthSrb[kCullModeCount];
        // The selection's edges: [kVisibleEdges] tests LESS_EQUAL, [kHiddenEdges]
        // GREATER -- the two halves of one wire, split by the same depth test.
        // Neither writes depth. Face-aware (`semantic`) where the device has the
        // tessellated wire, so only the element's real edges are drawn and not its
        // triangulation; the plain fill-mode wire otherwise.
        RefCntAutoPtr<Diligent::IPipelineState> edgePso[2];
        RefCntAutoPtr<Diligent::IShaderResourceBinding> edgeSrb[2];
        bool semantic = false;
        bool initFailed = false;
        // #14: the Technical view's visible edges, with the coplanar test (kArchVizTechnicalEdgePS),
        // and the copy of the depth it reads. Optional: without them the selection's PSO draws them.
        RefCntAutoPtr<Diligent::IShader> technicalPs;
        RefCntAutoPtr<Diligent::IShader> edgeStripGs; // kArchVizWireGS with ARCHVIZ_EDGE_FINS (#14)
        RefCntAutoPtr<Diligent::IPipelineState> technicalPso;
        RefCntAutoPtr<Diligent::IShaderResourceBinding> technicalSrb;
        RefCntAutoPtr<Diligent::ITexture> technicalDepth;
    };
    // #14: the frame's final targets, which the line overlays draw into (UnjitterOverlays).
    Diligent::ITextureView* overlayColor = nullptr;
    Diligent::ITextureView* overlayDepth = nullptr;
    static constexpr int kVisibleEdges = 0;
    static constexpr int kHiddenEdges = 1;
    SelectionPipelines selectionPipelines;

    // ---- PLAT-RE151: the occlusion depth prepass ----------------------------
    // ⚠️ BUILT LAZILY, NOT IN Init, so the failure LATCHES rather than retrying
    // the HLSL compiler every frame. See DiligentSceneOcclusion.cpp, which owns
    // both the pipeline and the pass; the rule for when the pass runs is in the
    // pure OcclusionPrepass.hpp.
    RefCntAutoPtr<Diligent::IPipelineState> occlusionDepthPso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> occlusionDepthSrb;
    bool occlusionDepthInitFailed = false;

    // ---- the sun study tint (DiligentSceneSunStudy.cpp) ---------------------
    //
    // ⚠️ ONE PSO PER CULL MODE AND NOTHING ELSE. The pass draws AFTER the HDR
    // resolve, straight into the swap chain, so there is no second render-target
    // format to build a parallel set for -- and the tint then reads the same
    // colour whether or not the frame took the HDR path, which a diagnostic must.
    // The formats Init was given. ⚠️ KEPT SO A LAZILY BUILT PASS THAT DRAWS INTO
    // THE FRAME LOOP'S OWN BINDING CAN COMPILE AGAINST THEM. The occlusion
    // prepass takes its formats from its caller because it runs in the OVERLAY's
    // binding, which is not the scene's; the tint draws into exactly the target
    // the opaque PSOs above were built for, so taking anything else would be a
    // second source of truth for one format.
    uint32_t initColorFormat = 0;
    uint32_t initDepthFormat = 0;

    RefCntAutoPtr<Diligent::IShader> sunTintPs;
    RefCntAutoPtr<Diligent::IPipelineState> sunTintPso[kSunDepthModeCount][kCullModeCount];
    // ⚠️ ONE SRB PER CULL MODE, SHARED ACROSS THE DEPTH MODES. An SRB belongs to a
    // pipeline's RESOURCE LAYOUT, and all nine of these declare the identical
    // layout -- the depth state is not a resource. Three copies would be three
    // things to keep bound in step for no benefit.
    RefCntAutoPtr<Diligent::IShaderResourceBinding> sunTintSrb[kCullModeCount];
    bool sunTintInitFailed = false;
    // The study itself. The texture is the atlas; the CPU-side record is kept so
    // a HUD, a stat line or a later progressive refresh can say WHICH study is
    // on screen. ⚠️ REPLACING IT RELEASES THE OLD TEXTURE AND EVERY ELEMENT'S
    // side buffer, because a side buffer outliving its atlas indexes into the
    // new one with the old one's tiles.
    // ⚠️ THE CPU PAYLOAD IS KEPT, NOT CONSUMED AND DROPPED, AND THAT IS WHAT
    // MAKES THE OVERLAY A FEATURE RATHER THAN A ONE-SHOT. A study is pushed by a
    // command on another thread whenever the user asks; the ELEMENTS it binds to
    // come and go on their own schedule -- a study can arrive before the first
    // extraction has produced any, and every later full rebuild replaces all of
    // them. Without the payload there is nothing to re-bind from, so the tint
    // would survive exactly until the next extraction and then vanish with no
    // error anywhere. Holding it costs the atlas image (256 KB on the live test
    // model) and one SunFaceMap per triangle.
    //
    // ⚠️ AND IT IS WHAT THE CHEAP VALUE-ONLY UPDATE WILL NEED. The triangle
    // records and the permutation are invariant for the lifetime of one study;
    // only the texels change as the analysis converges.
    std::shared_ptr<const SunStudyAtlasUpload> sunStudyPayload;
    RefCntAutoPtr<Diligent::ITexture> sunAtlasTexture;
    Diligent::ITextureView* sunAtlasSRV = nullptr;
    std::string sunStudyId;
    uint64_t sunStudyVersion = 0;
    uint32_t sunAnalysisKind = 0;
    uint32_t sunAtlasWidth = 0;
    uint32_t sunAtlasHeight = 0;
    float sunHoursMax = 1.0f;
    uint32_t sunDebugMode = 0;
    uint32_t sunDepthMode = 0;
    float sunQuantumHours = 0.25f;
    // The hours range the HUD shows, and whether the rest is hidden. ⚠️ HUD-ONLY
    // STATE, so it survives a study being replaced: a person reading "more than
    // 2.5 h" must not have the filter reset by a follower rerun.
    float sunFilterLo = 0.0f;
    float sunFilterHi = 24.0f;
    bool sunFilterHide = false;
    bool sunTintSuppressed = false; // SunStudyViewSettings::suppressed
    uint32_t visibilityLowRgba = 0xB84E45FFu, visibilityHighRgba = 0x4B8358FFu;
    overlaylayers::ColourStop visibilityRamp[overlaylayers::kMaxStops] = {};
    int visibilityRampCount = 0;
    float sunBlueThreshold = -1.0f;
    uint32_t sunFirstShadowStep = 0;
    uint32_t sunEndShadowStep = 0xffffffffu;
    // The shadow views' per-step bits: a Texture2DArray<uint>, one slice per 32
    // steps, the hours atlas's texels.
    RefCntAutoPtr<Diligent::ITexture> sunStepTexture;
    Diligent::ITextureView* sunStepSRV = nullptr;
    uint32_t sunStepCount = 0;
    uint32_t sunNoonStep = 0;
    std::vector<uint16_t> sunStepMinutes;
    // The study's sun per packed step (SunStudyAtlasUpload::stepSuns).
    std::vector<std::array<float, 3>> sunStepSuns;
    uint64_t sunSampleCount = 0;
    double sunAnalysedArea = 0.0;
    bool sunPatchDomain = false;
    // The HUD's view choice (-1 = as commanded) and the single shadow's step.
    int sunViewOverride = -1;
    uint32_t sunViewStep = 0;
    uint32_t sunFanMask[3] = { 0u, 0u, 0u };
    uint32_t sunFanCount = 0;
    uint32_t sunHatchBandMask = 0; // SunStudyViewSettings::hatchBandMask
    bool sunInterpolateCells = false;
    // The hours view's display postprocess, HUD-only like the filter above.
    bool sunShadowOverlay = false;
    uint32_t sunLowSunRgba = 0x1F5FD1FFu;
    uint32_t sunShadowRgba = 0x00000073u;
    // The shadow views' colours (#116): SunStudyViewSettings' five, in order.
    uint32_t sunShadowPalette[5] = { 0xEDE8DBFFu, 0x4770CCFFu, 0xE8E8E6FFu, 0x796AB1FFu, 0xDF9792FFu };
    int sunBandCount = 0;
    float sunBandEdges[11] = {};
    overlaylayers::ColourStop sunRamp[overlaylayers::kMaxStops] = {};
    int sunRampCount = 0;
    // ---- what the last drawn frame actually did with the overlay ------------
    // ⚠️ LIFETIME COUNTERS, NOT PER-FRAME FLAGS. The question they answer is "did
    // the overlay ever fail to draw something it should have", and a flag that
    // resets every frame cannot be caught by a caller polling at human speed --
    // which is exactly the shape of the fault they exist to find (one dark frame
    // during navigation).
    uint64_t sunTintFrames = 0;        // frames the tint pass actually ran
    uint64_t sunTintElementsDrawn = 0; // elements tinted, summed over frames
    // An element with geometry the scene is drawing, whose side buffer is NOT
    // bound this frame. ⚠️ THIS IS THE COUNTER THAT SEPARATES A LIFECYCLE BUG
    // FROM A SHADER BUG. If a visible glitch coincides with this rising, the
    // overlay lost a binding for a frame; if it does not, the fault is in the
    // depth state or in the pass underneath.
    uint64_t sunFramesSkippedIncompleteBinding = 0;
    // How many elements the study named, and how many actually attached. ⚠️ BOTH
    // NUMBERS, because "the tint is missing" and "the tint is on the wrong
    // surfaces" are different faults and only the pair separates them: a study
    // that named six elements and attached two did not fail quietly, it refused
    // four topology hashes.
    size_t sunElementsNamed = 0;
    size_t sunElementsAttached = 0;
    // Elements the study named that the scene has not received yet. ⚠️ A
    // DIFFERENT NUMBER FROM THE REFUSALS and it must stay one: this one resolves
    // itself at the next EndBatch, the refusals never will.
    size_t sunElementsAbsent = 0;
    size_t sunRefusedTriangleCount = 0;
    size_t sunRefusedTopologyHash = 0;
    // ⚠️ THESE TWO DO NOT RESET WITH THE STUDY. They are lifetime counters for
    // this viewport, because the question they answer -- "is something uploading
    // this atlas more often than the analysis produces one?" -- is meaningless
    // against a number that goes back to zero whenever the study is replaced.
    uint64_t sunAtlasUploads = 0;
    uint64_t sunAtlasBytesUploaded = 0;
    // Why the last study offered was not taken, whole. Empty when it was.
    std::string sunRejection;

    std::unique_ptr<Diligent::GBuffer> gBuffer;
    RefCntAutoPtr<Diligent::IShader> gBufferPs;
    RefCntAutoPtr<Diligent::IShader> fullScreenVs;
    RefCntAutoPtr<Diligent::IShader> gBufferDebugPs;
    RefCntAutoPtr<Diligent::IShader> ambientOcclusionDebugPs;
    RefCntAutoPtr<Diligent::IPipelineState> gBufferPso[kCullModeCount];
    RefCntAutoPtr<Diligent::IShaderResourceBinding> gBufferSrb[kCullModeCount];
    RefCntAutoPtr<Diligent::IPipelineState> gBufferDebugPso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> gBufferDebugSrb;
    RefCntAutoPtr<Diligent::IPipelineState> ambientOcclusionDebugPso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> ambientOcclusionDebugSrb;
    RefCntAutoPtr<Diligent::IShader> envBackgroundVs;
    RefCntAutoPtr<Diligent::IShader> envBackgroundPs;
    RefCntAutoPtr<Diligent::IPipelineState> envBackgroundPso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> envBackgroundSrb;
    // ---- the HDR scene-colour target and its resolve pass --------------------
    //
    // ⚠️ THE HDR PSOs ARE THE SAME SHADERS AS THE LDR ONES, only the RTV format
    // differs (RGBA16_FLOAT instead of the swap chain's sRGB). A PSO records its
    // render-target formats at creation time, so a format change is a new object
    // rather than a state toggle. The mesh pixel shader branches on
    // g_frameControl.x to skip Grade() when writing into HDR; the resolve PS
    // applies Grade() once when copying HDR back to the swap chain.
    RefCntAutoPtr<Diligent::IShader> resolvePs;
    RefCntAutoPtr<Diligent::IShader> coveragePs;
    RefCntAutoPtr<Diligent::IShader> accumulatePs;
    RefCntAutoPtr<Diligent::IShader> ssrCompositePs;
    RefCntAutoPtr<Diligent::IPipelineState> hdrOpaquePso[kShadowModeCount][kCullModeCount];
    RefCntAutoPtr<Diligent::IPipelineState> hdrBlendPso[kShadowModeCount][kCullModeCount];
    RefCntAutoPtr<Diligent::IShaderResourceBinding> hdrOpaqueSrb[kShadowModeCount][kCullModeCount];
    RefCntAutoPtr<Diligent::IShaderResourceBinding> hdrBlendSrb[kShadowModeCount][kCullModeCount];
    RefCntAutoPtr<Diligent::IPipelineState> hdrEnvBackgroundPso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> hdrEnvBackgroundSrb;
    RefCntAutoPtr<Diligent::IPipelineState> resolvePso;
    RefCntAutoPtr<Diligent::IShaderResourceBinding> resolveSrb;
    RefCntAutoPtr<Diligent::ITexture> hdrColorTexture;
    Diligent::ITextureView* hdrColorRTV = nullptr;
    Diligent::ITextureView* hdrColorSRV = nullptr;
    uint32_t hdrWidth = 0;
    uint32_t hdrHeight = 0;

    // ---- RE51.C8: coverage, so TAA can resolve it -------------------------
    // ⚠️ A WHOLE TEXTURE FOR ONE CHANNEL, AND IT IS NOT WASTE. DiligentFX's TAA
    // reads Texture2D<float3> and writes its history weight into alpha, so the
    // coverage that lives in the HDR target's alpha cannot pass through it
    // where it is. kArchVizCoveragePS broadcasts it into RGB here and TAA's
    // SECOND accumulation buffer resolves it beside the radiance. Only ever
    // allocated on the HDR path with TAA on; see EnsureCoverageTarget.
    Diligent::RefCntAutoPtr<Diligent::ITexture> coverageTexture;
    Diligent::ITextureView* coverageRTV = nullptr;
    Diligent::ITextureView* coverageSRV = nullptr;
    uint32_t coverageWidth = 0;
    uint32_t coverageHeight = 0;
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> coveragePso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> coverageSrb;
    // The accumulated coverage the resolve should read, or null when TAA did
    // not produce one this frame -- in which case the resolve falls back to the
    // raw HDR alpha, which is correct precisely because no jitter was applied.
    Diligent::ITextureView* taaCoverageView = nullptr;

    // ---- RE51.C7: the SSR composite, which must land BEFORE TAA -----------
    // ⚠️ A SECOND HDR TARGET, BECAUSE A PASS CANNOT READ AND WRITE ONE TEXTURE.
    // The composite reads the scene colour and writes the same image with the
    // reflections folded in; TAA then accumulates THAT. Only allocated when SSR
    // is actually running -- see EnsureSsrCompositeTarget.
    Diligent::RefCntAutoPtr<Diligent::ITexture> ssrCompositeTexture;
    Diligent::ITextureView* ssrCompositeRTV = nullptr;
    Diligent::ITextureView* ssrCompositeSRV = nullptr;
    uint32_t ssrCompositeWidth = 0;
    uint32_t ssrCompositeHeight = 0;
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> ssrCompositePso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> ssrCompositeSrb;
    // ---- RE51.C7: the SSR composition PSO and state --------------------------
    //
    // ⚠️ THE COMPOSITION HAPPENS IN THE RESOLVE PASS, NOT AS A SEPARATE PASS.
    // The resolve PS samples the HDR colour, the SSR radiance, and the G-buffer
    // roughness, blends SSR over HDR based on confidence and roughness, then
    // applies Grade() and writes to the swap chain. One pass, no extra targets.
    //
    // ⚠️ `ssrView` IS NON-NULL ONLY BETWEEN PrepareScreenSpaceReflection AND
    // THE Draw THAT CONSUMES IT. It points into the SSR pass's own texture,
    // which that pass owns and may reallocate on resize, so it is never held
    // across a frame boundary -- same contract as `aoView`.
    Diligent::ITextureView* ssrView = nullptr;
    bool ssrEnabled = false;
    float ssrIntensity = 1.0f;
    float ssrRoughnessThreshold = 0.2f;
    // A 1x1 black RGBA16_FLOAT texture bound to the resolve's g_ssrColor when
    // SSR is off, so the shader variable is always assigned and the SRB is
    // valid. ⚠️ SAME LESSON AS THE AO FALLBACK: a DYNAMIC variable left unset
    // is a validation failure inside Archicad's process.
    RefCntAutoPtr<Diligent::ITexture> ssrFallback;
    // A 1x1 R16_FLOAT at 1.0 (fully rough) bound to g_gbufferRoughness when SSR
    // is off, so the shader's `roughness < 1.0` check skips the SSR branch.
    RefCntAutoPtr<Diligent::ITexture> ssrRoughnessFallback;
    DiligentAmbientOcclusion ambientOcclusion;
    DiligentEpipolarLightScattering epipolarLightScattering;
    bool atmosphereEnabled = false;
    bool atmosphereLightShafts = true;
    bool atmosphereLightingOnly = false;
    float atmosphereIntensity = 10.0f;
    DiligentScreenSpaceReflection screenSpaceReflection;
    DiligentTemporalAntiAliasing temporalAntiAliasing;
    DiligentPointCloudLayer pointCloud;
    // ---- the storey section overlay ----------------------------------------
    // ⚠️ THE PENDING SET IS HELD HERE RATHER THAN UPLOADED ON ARRIVAL, because
    // Consume has a device but no context (see DiligentScene::DrawStorySlices).
    // `storySlicesDirty` rather than "is the pointer null": an EMPTY set is a
    // real answer -- the storeys were read and the planes missed the model --
    // and it must replace the previous one rather than leave it on screen.
    StorySliceLayer storySlices;
    std::unique_ptr<StorySliceUpload> pendingStorySlices;
    bool storySlicesDirty = false;
    bool storySliceInitFailed = false;
    uint32_t storeySliceCount = 0;
    double storeySliceAreaM2 = 0.0;
    // ---- the plan view's cut: the same kind of set, drawn only in plan mode ----
    StorySliceLayer planCut;
    std::unique_ptr<StorySliceUpload> pendingPlanCut;
    bool planCutDirty = false;
    bool planCutInitFailed = false;
    bool planCutReceived = false; // a pass has cut it: an empty set is then an answer
    double planCutAreaM2 = 0.0;

    // ---- the section plane's caps (#14 P2, DiligentSceneSection.cpp) -----------------------
    struct SectionCaps {
        // Drawn in this order: the poche (its hatch composed per pixel, #251), the section line.
        // Layer 1 held the hatch as strips; the viewer no longer builds it.
        StorySliceLayer layers[3];
        bool initFailed = false;
        // The back faces as the cut (SectionCapStyle::backFaces), indexed by the VISIBLE pass's
        // cull and built with its inverse, like the outline hull. Built on first use.
        RefCntAutoPtr<Diligent::IPipelineState> backPso[kCullModeCount];
        RefCntAutoPtr<Diligent::IShaderResourceBinding> backSrb[kCullModeCount];
        bool backFailed = false;
        SectionCapStyle style;
        // The plane as SetSectionPlane last placed it, in world metres.
        bool planeEnabled = false;
        SectionAxis axis = SectionAxis::Z;
        float coordinate = 0.0f;
        bool flipped = false;
        // What is drawn, and what is being cut. 0 = nothing built yet.
        uint64_t builtKey = 0;
        SectionAxis builtAxis = SectionAxis::Z;
        uint64_t inFlightKey = 0;
        SectionAxis inFlightAxis = SectionAxis::Z;
        std::future<SectionCapResult> inFlight;
        SectionCapCounts counts;
    };
    SectionCaps sectionCaps;

    // ---- the ray-traced display style (issue #231, DiligentSceneRayTraced.cpp) -------------------
    // `gpu` is built on first use and dropped on any refusal, which latches in `failed`/`failure`
    // until the device is replaced.
    struct RayTraced {
        RayTracedSettings settings;
        RayTracedAccumulator accumulator;
        RayTracedBudget budget; // #231: samples per frame from the measured GPU cost
        RayTracedStats stats;
        std::shared_ptr<RayTracedGpu> gpu;
        bool failed = false;
        std::string failure;
    };
    RayTraced rayTraced;

    // ⚠️ ONE METHOD RATHER THAN FIVE LINES AT THE CALL SITE, because the call
    // site is DiligentScene.cpp -- a file the architecture gate has FROZEN at its
    // current size. Teardown that belongs together should live together anyway;
    // this just makes the rule and the taste agree.
    void ShutdownStorySlices ()
    {
        storySlices.Shutdown ();
        pendingStorySlices.reset ();
        storySlicesDirty = false;
        storySliceInitFailed = false;
        storeySliceCount = 0;
        storeySliceAreaM2 = 0.0;
        // The plan view's cut goes with them: the same kind of layer, the same teardown.
        planCut.Shutdown ();
        pendingPlanCut.reset ();
        planCutDirty = false;
        planCutInitFailed = false;
        planCutReceived = false;
        planCutAreaM2 = 0.0;
        // The section caps are the same kind of layer. ⚠️ A build in flight is waited for: it
        // holds only its own snapshot, but its result must not land on a torn-down layer.
        if (sectionCaps.inFlight.valid ())
            sectionCaps.inFlight.wait ();
        for (StorySliceLayer& layer : sectionCaps.layers)
            layer.Shutdown ();
        for (int i = 0; i < kCullModeCount; ++i) {
            sectionCaps.backPso[i].Release ();
            sectionCaps.backSrb[i].Release ();
        }
        sectionCaps.backFailed = false;
        sectionCaps.inFlight = {};
        sectionCaps.initFailed = false;
        sectionCaps.builtKey = 0;
        sectionCaps.inFlightKey = 0;
        sectionCaps.counts = SectionCapCounts {};
        // The traced view's GPU objects go with the device; a refusal is not a verdict on the next one.
        rayTraced.gpu.reset ();
        rayTraced.accumulator.Reset ();
        rayTraced.failed = false;
        rayTraced.failure.clear ();
    }

    // ---- the Grasshopper preview overlay -----------------------------------
    // ⚠️ THE LAYER IS THE ONLY THING TORN DOWN WITH THE VIEWPORT. What the
    // definition previewed lives in Preview/GhPreviewCache, on the CPU, and is
    // deliberately NOT touched here: closing the 3D window frees the GPU
    // resources and the next window rebuilds the same preview from the same
    // snapshot, without asking Grasshopper for anything. A viewport that owned
    // the preview would make "close the viewer" silently mean "lose your preview
    // until you re-solve".
    //
    // `ghPreviewGeneration` is what decides when to rebuild: GhPreviewCache
    // stamps a monotonic generation on every snapshot it publishes, so an
    // unchanged preview costs a pointer compare per frame rather than a rebuild.
    GhPreviewLayer ghPreview;
    uint64_t ghPreviewGeneration = 0;
    bool ghPreviewInitFailed = false;
    size_t ghPreviewDeferredKinds = 0;
    bool ghPreviewTruncated = false;

    void ShutdownGhPreview ()
    {
        ghPreview.Shutdown ();
        ghPreviewGeneration = 0;
        ghPreviewInitFailed = false;
        ghPreviewDeferredKinds = 0;
        ghPreviewTruncated = false;
    }

    // ---- the analysis overlay (DiligentSceneAnalysisOverlay.cpp) ---------------
    // The viewpoint isovist, through its own preview layer. `analysisOverlayKey`
    // names what is uploaded; 0 is nothing.
    GhPreviewLayer analysisOverlay;
    uint64_t analysisOverlayKey = 0;
    bool analysisOverlayInitFailed = false;

    void ShutdownAnalysisOverlay ()
    {
        analysisOverlay.Shutdown ();
        analysisOverlayKey = 0;
        analysisOverlayInitFailed = false;
    }

    // Exact sun obstructions have their own content slot and GPU resources.
    GhPreviewLayer obstructionOverlay;
    uint64_t obstructionOverlayKey = 0;
    bool obstructionOverlayInitFailed = false;
    void ShutdownObstructionOverlay ()
    {
        obstructionOverlay.Shutdown ();
        obstructionOverlayKey = 0;
        obstructionOverlayInitFailed = false;
    }

    // The sun path (#179): fine, arc and bold line widths, one layer each.
    GhPreviewLayer sunPathLayers[3];
    GhPreviewLayer cylinderLayer;
    RefCntAutoPtr<Diligent::ITexture> cylinderDepth;
    CylinderContourKey cylinderKey;
    std::vector<CylinderSegment> cylinderSegments;
    uint64_t sunPathKey = 0;
    bool sunPathInitFailed = false;
    void ShutdownSunPathOverlay ()
    {
        cylinderLayer.Shutdown ();
        cylinderDepth.Release ();
        cylinderKey = {};
        cylinderSegments.clear ();
        for (GhPreviewLayer& layer : sunPathLayers)
            layer.Shutdown ();
        sunPathKey = 0;
        sunPathInitFailed = false;
    }

    // The planting scheme (#278): crowns, then same-species lines; then the Fit
    // tab's envelope at the cursor, uploaded on its own key so a hover never
    // re-uploads the scheme and the size map.
    GhPreviewLayer plantingSchemeLayers[4];
    uint64_t plantingSchemeKey = 0, plantingEnvelopeKey = 0;
    bool plantingSchemeInitFailed = false;
    void ShutdownPlantingSchemeOverlay ()
    {
        for (GhPreviewLayer& layer : plantingSchemeLayers)
            layer.Shutdown ();
        plantingSchemeKey = plantingEnvelopeKey = 0;
        plantingSchemeInitFailed = false;
    }

    // ---- the exploded diagram (#201, DiligentSceneDiagram.cpp) -----------------
    // The publication lives in DiagramModel, on the CPU; only the GPU copy dies with the
    // viewport. `diagramGeneration` names what is uploaded (0: nothing).
    DiagramLayer diagram;
    uint64_t diagramGeneration = 0;
    bool diagramInitFailed = false;
    // The spacing on screen, eased toward the view's; all gaps 0 while nothing is shown, so a
    // view explodes from the assembled building. `diagramPlan` is the publication's plan at
    // that spacing -- what is drawn and what a click picks against.
    diagram::Spacing diagramShown = ZeroSpacing ();
    std::shared_ptr<const diagram::LayoutPlan> diagramPlan;
    std::shared_ptr<const void> diagramPlanFor; // the publication diagramPlan was spaced from
    diagram::Spacing diagramPlanSpacing;
    uint64_t diagramLastTick = 0; // GetTickCount64 of the last diagram frame
    static diagram::Spacing ZeroSpacing ()
    {
        diagram::Spacing zero;
        zero.storeyGap = 0;
        return zero;
    }
    std::function<void (int32_t, int32_t, float[3], float[3])> cursorRay; // this frame's camera
    void ShutdownDiagram ()
    {
        diagram.Shutdown ();
        diagramGeneration = 0;
        diagramInitFailed = false;
        diagramShown = ZeroSpacing ();
        diagramPlan.reset ();
        diagramPlanFor.reset ();
        diagramLastTick = 0;
    }
    // Every overlay layer drawn over the model, torn down together with the viewport.
    void ShutdownModelOverlays ()
    {
        ShutdownGhPreview ();
        ShutdownAnalysisOverlay ();
        ShutdownObstructionOverlay ();
        ShutdownSunPathOverlay ();
        ShutdownPlantingSchemeOverlay ();
        ShutdownDiagram ();
    }
    Diligent::ITextureView* taaView = nullptr;
    bool taaEnabled = false;
    float taaStability = 0.9f;
    // ⚠️ REPORTED BECAUSE THE FALLBACK IS SILENT. Draw falls back to the raw
    // HDR target whenever the TAA pass returns nothing, and the raw target is
    // the JITTERED one -- so a TAA that never runs does not look like a missing
    // effect, it looks like the renderer developed a shake. These two say which
    // of those is happening without needing a debug view.
    bool taaResolvedThisFrame = false;
    float taaJitterInUse[2] = { 0.0f, 0.0f };

    // ---- #247/#248: the still-camera mean (ArchViz/TemporalConvergence) ------
    // TAA's output and its resolved coverage folded into one RGBA32_FLOAT running mean
    // (rgb radiance, a coverage) with a constant blend factor, so the mean needs no second
    // target and no clear: the first sample's weight is 1. ⚠️ 32-BIT, NOT 16: at 1/64 a half
    // float's ten mantissa bits round each step and the mean drifts.
    TemporalConvergence temporalConvergence;
    TemporalActivityLog temporalActivity; // #14: the still image every 10 s, for the log
    TemporalConvergenceSettings temporalConvergenceSettings;
    // The content key folded in while Draw runs; see TemporalConvergence.hpp. Both are defined in
    // DiligentSceneTemporal.cpp: the frame constants and settings, then one call per drawn range
    // (`range`/`surface` null for a helper mesh drawn whole).
    // BeginFrameContent folds in the constants, the settings and every range the frame will draw
    // (resolved surface included) BEFORE anything is drawn, so an idle frame can be checked
    // against it; `earlyKey` is that value. What only drawing can tell (whether AO, SSR and the
    // atmosphere actually ran, the point splats drawn) is folded in by StepTemporalConvergence.
    ContentKey frameContent;
    uint64_t earlyKey = 0;
    void BeginFrameContent (const DiligentSceneConstants& constants, const ClayLook& look, bool drawSurfaces);
    void NoteDrawnContent (const Entry& entry, const MaterialRange* range, const DrawnSurface* surface);
    // #247 idle: `idleEligible` is set on a converged frame whose every enabled effect ran, with
    // `idleKey` its early key and `resolveConstants` what its resolve uploaded; `idleThisFrame` is
    // decided in PrepareTemporalAntiAliasingFrame (converged, camera unchanged) and lets the
    // shadow map, the G-buffer prepass and Draw skip their work (PresentIdleFrame).
    // #252: the material textures on the GPU, keyed by SurfaceMaterial::textureKey (the table's own
    // images; SyncAlbedoTextures), the 1x1 white bound when a range has none, the HUD toggle, and
    // the mesh VS compiled with ARCHVIZ_UV for the shaded pipelines.
    std::map<uint64_t, RefCntAutoPtr<Diligent::ITexture>> albedoTextures;
    RefCntAutoPtr<Diligent::ITexture> albedoFallback;
    bool materialTexturesEnabled = true;
    RefCntAutoPtr<Diligent::IShader> vsTextured;
    Diligent::ITextureView* AlbedoFor (const SurfaceMaterial& material, const ClayLook& look,
                                       DiligentSceneConstants& constants) const;
    // Whether surfaces show their textures at all this frame: the raster (AlbedoFor) and the traced
    // passes (#231) ask the same question, so the two styles never disagree about a surface.
    bool TexturesShown (const ClayLook& look) const
    {
        return materialTexturesEnabled && !look.enabled && renderQuality == RenderQuality::Realistic;
    }
    // #252 diagnostic, per textured range (one with a textureKey) as AlbedoFor answers it:
    // [0] bound its image, [1] named an image the GPU does not hold, [2] gated off (quality,
    // clay, study model, HUD toggle). Counted this frame; the last drawn frame's totals are
    // what the HUD and the log show (NoteTextureLane; an idle frame draws no range).
    mutable uint32_t textureLane[3] = {};
    uint32_t textureLaneDrawn[3] = {};
    uint32_t textureLaneLogged[3] = { ~0u, ~0u, ~0u };
    uint32_t uvElementsLogged = 0;
    void NoteTextureLane ();
    Diligent::ITextureView* AlbedoFallbackView () const
    {
        return albedoFallback != nullptr ? albedoFallback->GetDefaultView (Diligent::TEXTURE_VIEW_SHADER_RESOURCE)
                                         : nullptr;
    }
    bool idleEligible = false;
    bool idleThisFrame = false;
    bool idleLastFrame = false;
    bool atmosphereRan = false;
    uint64_t idleKey = 0;
    // The last frame's key inputs, so a still image that restarts on content says which one moved
    // (the log line in StepTemporalConvergence; #247 live: "jitter and stop" for minutes at start).
    uint64_t lastEarlyKey = 0;
    // #14 white-flash diagnostic (NoteLightChange): last frame's light lanes, and the log budget.
    std::vector<float> lightSignature;
    DiligentFrameFlashWatch frameFlash; // #14: DiligentScene::WatchFrameFlash
    int64_t lightLogSecond = -1;
    int lightLogLines = 0;
    void NoteLightChange (const DiligentSceneConstants& constants, const ClayLook& look, bool drawSurfaces);
    bool lastAoRan = false, lastSsrRan = false, lastAtmosphereRan = false;
    size_t lastPointDraws = 0;
    DiligentSceneConstants resolveConstants;
    // The sample pass is built on the first still frame, like the selection pipelines, and a
    // failure is latched: the mean is then simply never used.
    bool accumInitFailed = false;
    float ssrTuning[2] = { 0.0f, 0.0f }; // thickness, max steps, for the content key
    Diligent::RefCntAutoPtr<Diligent::ITexture> accumTexture;
    Diligent::ITextureView* accumRTV = nullptr;
    Diligent::ITextureView* accumSRV = nullptr;
    uint32_t accumWidth = 0;
    uint32_t accumHeight = 0;
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> accumPso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> accumSrb;
    // #248: the unjittered depth the overlays test against (DiligentScene::UnjitterOverlays), one
    // depth-only pipeline per cull index, built on first use; a failure latches. The flag says this
    // frame's depth was redrawn unjittered, so the viewport's own overlays switch camera too.
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> stableDepthPso[3];
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> stableDepthSrb[3];
    bool stableDepthInitFailed = false;
    bool overlaysUnjittered = false;
    DiligentDepthRange depthRange;
    uint32_t gBufferWidth = 0;
    uint32_t gBufferHeight = 0;
    uint32_t gBufferFrameIndex = 0;
    bool gBufferFrameValid = false;

    std::vector<Entry> elements;      // Archicad geometry, keyed by GUID
    std::vector<Entry> staticMeshes;  // the debug cube, until geometry lands
    std::vector<Entry> overlayMeshes; // the gnomon: screen corner, not world

    MaterialTable materials;
    SceneCaptureCommit capture;
    bool inFullBatch = false;

    // The selected set, KEPT rather than only applied.
    //
    // ⚠️ THE ELEMENTS ARRIVE AFTER THE SELECTION AS OFTEN AS BEFORE IT: the user
    // selects a stair on the floor plan and THEN opens the viewport, and the
    // bridge only pushes when Archicad's selection CHANGES. Without this the
    // stair extracts a second later, unselected, and the tint simply never
    // appears -- indistinguishable from the bridge not working at all.
    std::vector<std::string> selectionGuids;

    // The visibility roles outlined, KEPT for the same reason as the selection:
    // an element extracted after the roles were set must still be outlined.
    std::vector<std::string> focusGuids, analysisGuids;
    // The sun study's blockers (#167): role 3, drawn as a selection in pink.
    std::vector<std::string> obstructionGuids;

    uint8_t AnalysisRoleOf (const std::string& guid) const
    {
        for (const std::string& g : focusGuids)
            if (g == guid)
                return 1;
        for (const std::string& g : analysisGuids)
            if (g == guid)
                return 2;
        for (const std::string& g : obstructionGuids)
            if (g == guid)
                return 3;
        return 0;
    }

    bool IsSelectedGuid (const std::string& guid) const
    {
        for (const std::string& g : selectionGuids) {
            if (g == guid)
                return true;
        }
        return false;
    }

    // The element under the cursor, as a pick id. 0 = none. See
    // DiligentScene::SetHoverId: it is not part of `selectionGuids` and must
    // never become part of it.
    uint32_t hoverId = kNoPickId;

    float sun[3] = { 0.0f, 0.0f, 1.0f };
    float ambient = 0.35f;
    bool sunApplied = false;
    EnvironmentUpload lastEnvironment; // #14: the last applied, so an identical re-read is not a change
    bool sunBelowHorizon = false;
    // The HUD's override. See DiligentScene.hpp -- it exists to settle whether
    // Archicad's sunAngXY is measured from +X or from project north.
    // Project north, CCW from +X, degrees -- carried only so the compass bearing
    // can be reported. It never enters the sun VECTOR; see ExtractionThread.
    float northDegrees = 90.0f;
    // The place and moment the stored sun belongs to, carried through for the
    // HUD. Nothing here enters a lighting calculation -- see
    // EnvironmentUpload's ⚠️ on why the STORED angles are the ones used.
    float latitudeDegrees = 0.0f;
    float longitudeDegrees = 0.0f;
    float siteAltitudeMetres = 0.0f;
    uint16_t year = 0, month = 0, day = 0, hour = 0, minute = 0;
    bool summerTime = false;
    bool haveComputedSun = false;
    float computedAzimuthDegrees = 0.0f;
    float computedAltitudeDegrees = 0.0f;
    bool sunOverride = false;
    float sunOverrideAzimuth = 135.0f;
    float sunOverrideAltitude = 45.0f;

    // The tint pass's mode: the HUD's view over the commanded one, and
    // visibility whenever a visibility result is shown.
    uint32_t SunTintMode () const
    {
        return sunAnalysisKind == 1 ? uint32_t (SunStudyDebugMode::Visibility)
                                    : (sunViewOverride >= 0 ? uint32_t (sunViewOverride) : sunDebugMode);
    }

    // Whether the sun study's matte-white display model replaces the materials (#230).
    // ⚠️ SCENE STATE ONLY, NO DEBUG VIEW: the passes that prepare the frame (shadow
    // casters, AO depth, G-buffer) do not know it, so a diagnostic view during a study
    // shows them the study model -- what the study's image is lit and occluded by. The
    // forward pass additionally requires the final view, as it always did.
    // #14: the view-depth range the last frames showed (DiligentDepthRange read back, widened and
    // quantised by VisibleShadowDepthRange), written to `out`; null when none is current -- TAA,
    // whose G-buffer depth it reduces, did not run last frame. DiligentSceneGBuffer.cpp.
    const float* SeenDepth (Diligent::IDeviceContext* context, const float projection[16], float out[2]);

    bool StudyModelShown () const
    {
        const uint32_t mode = sunViewOverride >= 0 ? uint32_t (sunViewOverride) : sunDebugMode;
        return sunAtlasSRV != nullptr && sunElementsAttached > 0 && !sunTintInitFailed && (mode == 0 || mode >= 5);
    }

    // The look every pass resolves surfaces through: the study model over the HUD's clay.
    ClayLook SurfaceLook (bool studyModel) const
    {
        return studyModel ? StudyModelLook () : clay;
    }

    // The step the single shadow shows, when it is shown and its sun is known.
    // ⚠️ THE STUDY'S SUN, NOT THE HOST'S: the preview's outline must be cast by
    // the date, place and time the study measured, or it disagrees with the
    // cells it refines.
    bool StudyShadowSun (float out[3]) const
    {
        if (sunAtlasSRV == nullptr || sunStepSRV == nullptr ||
            SunTintMode () != uint32_t (SunStudyDebugMode::SingleShadow) || sunStepCount == 0 ||
            sunStepSuns.size () != sunStepCount)
            return false;
        const uint32_t step = (std::min) (sunViewStep, sunStepCount - 1);
        if (step < sunFirstShadowStep || step >= (std::min) (sunEndShadowStep, sunStepCount))
            return false;
        const auto& sun = sunStepSuns[step];
        if (!(sun[2] > 0.0f))
            return false; // below the horizon: no shadow map to cast
        out[0] = sun[0];
        out[1] = sun[1];
        out[2] = sun[2];
        return true;
    }

    // The sun the shader should use this frame: the single shadow's study step,
    // else Archicad's, or the override.
    void EffectiveSun (float out[3]) const
    {
        if (StudyShadowSun (out))
            return;
        if (!sunOverride) {
            out[0] = sun[0];
            out[1] = sun[1];
            out[2] = sun[2];
            return;
        }
        constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
        const float azimuth = sunOverrideAzimuth * kDegToRad;
        const float altitude = sunOverrideAltitude * kDegToRad;
        const float horizontal = std::cos (altitude);
        out[0] = horizontal * std::cos (azimuth);
        out[1] = horizontal * std::sin (azimuth);
        out[2] = std::sin (altitude);
    }

    DiligentShadowMap shadowMap;
    bool shadowsEnabled = true;

    // The HDR sky. ⚠️ ALLOCATED AT INIT AND NEVER REPLACED, so the static
    // binding made at pipeline-creation time stays valid across loads --
    // EnvironmentMap.hpp explains why that constrains its size.
    EnvironmentMap environment;
    // Applied to the sky's radiance; 0 disables the environment path
    // without unloading it, which is what makes an A/B possible in one run.
    float environmentIntensity = 1.0f;
    bool environmentEnabled = true;
    float environmentRotationRadians = 0.0f;
    // Whether the sky is DRAWN behind the model, as opposed to only lighting
    // it. ⚠️ SEPARATE FROM environmentEnabled, and it has to be: the viewport
    // also runs as a DirectComposition overlay ON TOP of Archicad's own 3D
    // window, where an opaque sky would hide the very thing being annotated.
    // The frame loop turns this off for that surface mode.
    bool environmentBackground = true;
    // How much analytic sun survives beside an active sky. See the HUD slider.
    float sunWithSkyWeight = 0.55f;
    // Realistic-quality grading: exposure into the ACES curve, a multiplier on
    // both specular terms, and a bias added to every material's roughness.
    //
    // ⚠️ 1.2, AND IT HAD DRIFTED FROM DiligentHud::exposure UNTIL 2026-08-21.
    // The tone curve moved from Narkowicz's per-channel ACES to Hill's fit, and
    // 1.2 is the pre-scale at which the two agree on neutral grey to within
    // 0.002; the HUD's copy moved with it and this one did not. It was invisible
    // because the HUD calls SetGrading on its first frame and overwrites this,
    // so the number here only decides what a frame drawn BEFORE the HUD exists
    // looks like -- and a headless render (PLAT-RE52) has no HUD at all, so it
    // would have rendered every image at half the exposure of the interactive
    // viewport. These two are ONE value in two places; move them together.
    float exposure = 1.2f;
    float reflectance = 1.0f;
    float roughnessBias = 0.0f;
    // Issue #14 P2: off by default, so a scene no HUD has set draws its own materials.
    ClayLook clay;
    // Issue #14 P2: off by default, like clay.
    TechnicalEdgeStyle technicalEdges;
    float wireColor[4] = { kWireframeColor[0], kWireframeColor[1], kWireframeColor[2], kWireframeColor[3] };
    // Issue #14 P2: the section plane every upload stamps (DiligentSceneConstants::sectionPlane).
    // (0,0,0,1) = no section, the default and the overlay's.
    float sectionPlane[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

    // ⚠️ THE ONE WAY THE SCENE'S PASSES UPLOAD THEIR CONSTANTS. Each pass builds its own local
    // DiligentSceneConstants, so a field that must reach EVERY pass -- the section plane -- is
    // stamped here rather than set in thirteen places, one of which would be forgotten and would
    // draw the cut-away half back into the shadows, the AO or the id buffer.
    void Upload (Diligent::IDeviceContext* context, DiligentSceneConstants& c)
    {
        for (int k = 0; k < 4; ++k)
            c.sectionPlane[k] = sectionPlane[k];
        UploadConstants (context, constants, c);
    }
    // RE51.B9. `autoExposure` gates whether `exposure` above is used at all;
    // `lastAutoExposure` is what the estimate CHOSE this frame and is reported
    // whether or not it was applied -- see DiligentScene::SetAutoExposure.
    // ⚠️ true, AND IT MUST MATCH DiligentHud::autoExposure. Same trap as
    // `exposure` two lines up: the HUD overwrites this on its first frame, so
    // the value here only decides what a HUD-less render does -- and a headless
    // still (PLAT-RE52) that metered differently from the viewport would be the
    // exposure drift all over again, in a place nobody looks.
    bool autoExposureEnabled = true;

    // ---- RE51.C3 ------------------------------------------------------------
    // ⚠️ `aoView` IS NON-NULL ONLY BETWEEN PrepareAmbientOcclusion AND THE Draw
    // THAT CONSUMES IT. It points into the AO pass's own texture, which that
    // pass owns and may reallocate on resize, so it is never held across a
    // frame boundary -- Draw clears it after binding.
    bool aoEnabled = true;
    float aoIntensity = 1.0f;
    // <= 0 means "derive from the model's bounds"; see SetAmbientOcclusion.
    float aoRadius = 0.0f;
    // What that derivation (or the override) actually produced last frame.
    float aoRadiusInUse = 0.0f;
    Diligent::ITextureView* aoView = nullptr;

    // ⚠️ A 1x1 WHITE TEXTURE MEANING "NOTHING IS OCCLUDED", AND IT IS NOT A
    // CONVENIENCE. `g_ambientOcclusion` is a DYNAMIC shader variable, so it has
    // to be assigned on every SRB before CommitShaderResources -- and there are
    // frames with no occlusion to assign: the first ones, before geometry
    // arrives; any frame with the effect switched off; and any frame where the
    // AO pass declined. Committing an unbound dynamic variable is a validation
    // failure inside Archicad's process, which is exactly the class of fault
    // that took it down once already.
    //
    // ⚠️ AND IT IS *WHITE*, WHICH IS THE SECOND HALF. An unbound texture reads
    // as ZERO, and zero occlusion means FULLY occluded -- the whole model black.
    // Binding white makes the failure mode "no effect" instead of "no image",
    // so the constant gate in g_gradeParams.w becomes a second line of defence
    // rather than the only one.
    RefCntAutoPtr<Diligent::ITexture> aoFallback;

    // ---- RE51.C2 ------------------------------------------------------------
    // Last frame's view-projection. ⚠️ SEEDED FROM THE FIRST FRAME'S OWN MATRIX
    // rather than left as the identity -- see DiligentSceneConstants::
    // prevViewProj for what an identity previous camera does to every temporal
    // effect on frame one.
    float prevViewProj[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    bool havePrevViewProj = false;
    float lastAutoExposure = 0.0f;
    float lastSceneLuminance = 0.0f;
    float bloomStrength = 0.0f;
    float sharpenStrength = 0.0f;
    float whiteBalanceKelvin = 6500.0f;
    float whiteBalanceTint = 0.0f;
    // The view ray basis for the background pass, world space. See
    // DiligentSceneConstants::envRayRight for the convention.
    float cameraRayRight[3] = { 0.0f, 0.0f, 0.0f };
    float cameraRayUp[3] = { 0.0f, 0.0f, 0.0f };
    float cameraRayForward[3] = { 1.0f, 0.0f, 0.0f };
    // A load requested over the bus, consumed by the frame loop.
    // ⚠️ THE BUS THREAD MUST NOT TOUCH THE DEVICE CONTEXT, so the path is
    // parked here and the RENDER thread does the work -- the same shape
    // every other cross-thread request in this viewer uses.
    std::string pendingEnvironmentPath;
    bool environmentLoadPending = false;
    std::string environmentError;

    SceneRenderMode renderMode = SceneRenderMode::Shaded;
    // 1 = no subdivision; see DiligentHud.hpp's wireTessellation for why that is
    // the default and why the floor is 1 rather than 0.
    float wireTessellation = 1.0f;
    float wireLineWidth = 1.25f;
    // ⚠️ Fast BY DEFAULT, and the overlay never leaves it: the overlay's frame
    // budget belongs to Archicad, and it exists to be compared AGAINST
    // Archicad's shading rather than to out-render it.
    RenderQuality renderQuality = RenderQuality::Fast;
    // The viewport, in pixels, as of the last Draw. Only the silhouette needs it
    // -- its offset is expressed in pixels and has to become NDC somewhere.
    uint32_t viewportWidth = 0;
    uint32_t viewportHeight = 0;

    bool ready = false;
    size_t drawCalls = 0;
    size_t meshCommits = 0; // resource commits among the mesh draws (each takes D3D12 descriptors)
    // ⚠️ MONOTONIC FOR THE LIFE OF THE SCENE, never reused. Recycling the id of a
    // removed element would let a pick issued before the removal resolve to the
    // element that inherited the number.
    uint32_t nextPickId = kNoPickId + 1;

    // The hidden-source policy (#201): sorted GUIDs, null for none. Applied to every
    // element when it changes and to each element as it is uploaded.
    std::shared_ptr<const std::vector<std::string>> hiddenGuids;
    bool IsHidden (const std::string& guid) const
    {
        return hiddenGuids && std::binary_search (hiddenGuids->begin (), hiddenGuids->end (), guid);
    }
    void ApplyHidden (std::shared_ptr<const std::vector<std::string>> guids)
    {
        if (guids == hiddenGuids)
            return;
        hiddenGuids = std::move (guids);
        for (Entry& e : elements)
            e.hidden = IsHidden (e.guid);
    }

    Entry* Find (const std::string& guid)
    {
        for (Entry& e : elements) {
            if (e.guid == guid)
                return &e;
        }
        return nullptr;
    }
};

#endif
