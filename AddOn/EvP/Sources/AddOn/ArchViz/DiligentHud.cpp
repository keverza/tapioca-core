#include "ArchViz/DiligentHud.hpp"
#include "ArchViz/DiligentHudNames.hpp"
#include "ArchViz/DiligentHudSections.hpp"
#include "ArchViz/DiligentHudShell.hpp"
#include "ArchViz/DiligentHudVilnius.hpp"
#include "ArchViz/HudShell.hpp"
#include "ArchViz/SceneTextFont.hpp" // the overlays' bundled font: the viewer's HUD is in it too
#include "ArchViz/AnnotationHudControls.hpp"
#include "ArchViz/DiligentScene.hpp"
#include "ArchViz/DiligentShaders.hpp"
#include "ArchViz/ImGuiContextLock.hpp" // ImGui's one global context: every use under its lock
#include "ArchViz/InputRingBuffer.hpp"
#include "ArchViz/ViewportCursor.hpp"
#include <algorithm>
#include <cstdio>
#include "ArchViz/ImGuiGraphInteractionLab.hpp"
#include "ArchViz/SceneTextLiveCheck.hpp"
#include "ArchViz/SurfaceTakeoffShot.hpp"
#include "ArchViz/TapiocaUI/Demo/WidgetGallery.hpp"

#include <windows.h>
#include <d3d11.h> // Must precede any Diligent D3D11 interop header (Probe 1a).

#include <imgui.h>

#include <ImGuiDiligentRenderer.hpp>
#include <ImGuiImplDiligent.hpp> // for ImGuiDiligentCreateInfo

#include <DeviceContext.h>
#include <RenderDevice.h>
#include <SwapChain.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace geomsrv {
namespace archviz {

namespace {

// ImGui's mouse button numbering, against InputRingBuffer's bitmask.
int ToImGuiButton (uint8_t button)
{
    if (button == kMouseLeft)
        return 0;
    if (button == kMouseRight)
        return 1;
    return -1;
}

} // namespace

struct DiligentHud::Impl {
    ImGuiContext* context = nullptr;
    std::unique_ptr<Diligent::ImGuiDiligentRenderer> renderer;
    bool ready = false;
    double lastTimeSeconds = 0.0;

    // ---- the frame's cost --------------------------------------------------
    // ⚠️ THE WORST FRAME MATTERS MORE THAN THE AVERAGE, and an average is what an
    // fps counter shows. A viewer that runs at 60 fps and stalls for 200 ms when
    // an extraction batch lands has taken 200 ms out of ARCHICAD's UI thread's
    // neighbourhood, and the mean over the same second still reads ~55 fps. So
    // the Debug tab (and the read-only surface's readout) carries both, and the
    // peak is held long enough to be read.
    float worstMsInWindow = 0.0f;
    float heldWorstMs = 0.0f;
    double heldUntilSeconds = 0.0;
    ImGuiGraphInteractionLab graphInteractionLab;
    // What the user did in the widget gallery: this context's own, never the overlay's.
    ui::GalleryState gallery;

    // ⚠️ THE OVERLAYS' HUD IS THE TEMPLATE (the user, 2026-10-03): the same font, the same dense
    // style, the same dock and floating panel (DiligentHudShell.hpp), kept across frames here.
    std::vector<uint8_t> fontBytes; // ImGui reads it for as long as the atlas lives
    ImFont* font = nullptr;
    std::string fontNote;
    viewerhud::Shell shell;
};

namespace {

// How long a spike stays on the badge after it happens. Long enough to notice
// and read, short enough that the number still describes the recent past.
constexpr double kWorstHoldSeconds = 3.0;

// Above this, a frame is slow enough that the user would feel it. 16.7 ms is one
// vsynced frame; a viewer that misses it occasionally is fine, one that misses it
// by a lot is the thing this badge exists to catch.
constexpr float kSlowFrameMs = 33.0f;

double QpcSeconds ()
{
    LARGE_INTEGER counter = {};
    LARGE_INTEGER frequency = {};
    if (!::QueryPerformanceCounter (&counter) || !::QueryPerformanceFrequency (&frequency) || frequency.QuadPart <= 0)
        return 0.0;
    return double (counter.QuadPart) / double (frequency.QuadPart);
}

} // namespace

DiligentHud::DiligentHud () : impl_ (new Impl ())
{
}
DiligentHud::~DiligentHud ()
{
    Shutdown ();
    delete impl_;
}

bool DiligentHud::IsReady () const
{
    return impl_ != nullptr && impl_->ready;
}

bool DiligentHud::Init (Diligent::IRenderDevice* device, uint32_t colorBufferFormat, uint32_t depthBufferFormat,
                        std::string& error)
{
    if (device == nullptr) {
        error = "DiligentHud::Init got no device";
        return false;
    }
    if (impl_->ready)
        return true;
    std::lock_guard<std::mutex> lock (ImGuiContextMutex ());

    // ⚠️ AN EXPLICIT CONTEXT, NOT THE IMPLICIT GLOBAL. ImGui's default context is
    // a process-wide singleton, and the bgfx viewer creates one of its own. Two
    // renderers sharing one context would share one set of windows and one set
    // of GPU buffers owned by whichever initialised last.
    impl_->context = ImGui::CreateContext ();
    if (impl_->context == nullptr) {
        error = "ImGui::CreateContext returned nothing";
        return false;
    }
    ImGui::SetCurrentContext (impl_->context);

    ImGuiIO& io = ImGui::GetIO ();
    // No .ini and no .log next to the .apx. `evp.paths` owns where files go, and
    // ImGui would otherwise drop imgui.ini into Archicad's working directory --
    // which is inside Program Files.
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImGui::StyleColorsDark ();

    // ⚠️ THE FORMAT PAIR IS SET BY HAND rather than through the
    // SwapChainDesc constructor, because the overlay has no swap chain to ask.
    // The PSO records the formats it renders into, so a mismatch here is a
    // creation-time failure rather than a draw-time surprise.
    Diligent::ImGuiDiligentCreateInfo ci;
    ci.pDevice = device;
    ci.BackBufferFmt = static_cast<Diligent::TEXTURE_FORMAT> (colorBufferFormat);
    ci.DepthBufferFmt = static_cast<Diligent::TEXTURE_FORMAT> (depthBufferFormat);
    try {
        impl_->renderer = std::make_unique<Diligent::ImGuiDiligentRenderer> (ci);
    }
    catch (const std::exception& ex) {
        error = std::string ("ImGuiDiligentRenderer construction failed: ") + ex.what ();
        ImGui::DestroyContext (impl_->context);
        impl_->context = nullptr;
        return false;
    }

    // ⚠️ THE BUNDLED FONT, PIXEL-SNAPPED AS THE OVERLAYS' HUD HAS IT (OverlayHud.cpp CrispFont):
    // ImGui 1.92 rasterises it at every size asked for (the renderer has textures). Without it
    // the HUD is in ImGui's own font, and Debug says why.
    std::string fontError;
    if (LoadBundledSceneTextFont (impl_->fontBytes, fontError) && !impl_->fontBytes.empty ()) {
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false;
        config.PixelSnapH = true;
        config.OversampleH = 1;
        config.OversampleV = 1;
        impl_->font =
            io.Fonts->AddFontFromMemoryTTF (impl_->fontBytes.data (), int (impl_->fontBytes.size ()), 16.0f, &config);
    }
    if (impl_->font == nullptr)
        impl_->fontNote = "The HUD is in ImGui's own font: the bundled one could not be read (" + fontError + ")";

    impl_->ready = true;
    return true;
}

void DiligentHud::Shutdown ()
{
    if (impl_ == nullptr)
        return;
    std::lock_guard<std::mutex> lock (ImGuiContextMutex ());
    impl_->renderer.reset ();
    if (impl_->context != nullptr) {
        ImGui::SetCurrentContext (impl_->context);
        ImGui::DestroyContext (impl_->context);
        impl_->context = nullptr;
    }
    impl_->ready = false;
}

void DiligentHud::Draw (Diligent::IDeviceContext* context, uint32_t width, uint32_t height, const InputSnapshot& input,
                        const DiligentSceneStats& scene, const ProjectedDrawList& annotations, const float viewProj[16],
                        HudState& state, bool showControls)
{
    state.planting.climateState.hoveredElements.clear ();
    if (context == nullptr || !impl_->ready || width == 0 || height == 0)
        return;
    std::lock_guard<std::mutex> lock (ImGuiContextMutex ());

    ImGui::SetCurrentContext (impl_->context);
    ImGuiIO& io = ImGui::GetIO ();
    io.DisplaySize = ImVec2 (float (width), float (height));

    // ⚠️ A NON-ZERO DELTA, ALWAYS. ImGui asserts on DeltaTime <= 0, and an assert
    // inside a render thread in Archicad's process is a hard crash of the host
    // application rather than a message. 1/60 is the honest default for a
    // vsynced present.
    const double now = QpcSeconds ();
    const double delta = impl_->lastTimeSeconds > 0.0 ? now - impl_->lastTimeSeconds : 0.0;
    impl_->lastTimeSeconds = now;
    io.DeltaTime = delta > 0.0 && delta < 1.0 ? float (delta) : 1.0f / 60.0f;

    // ---- input ------------------------------------------------------------
    // The same snapshot the camera is about to read. Position first, then the
    // TRANSITIONS -- a press and release inside one frame collapses to nothing
    // if only the final held state is carried, and a fast click on a checkbox is
    // exactly that.
    // A captured drag may legitimately leave the item. PollHardwareInput still
    // provides client coordinates there; retaining them while a button is held
    // is what lets ImGui finish the drag instead of snapping or stalling.
    if (input.inside || input.buttons != kMouseNone)
        io.AddMousePosEvent (float (input.x), float (input.y));
    else
        io.AddMousePosEvent (-FLT_MAX, -FLT_MAX);
    for (int i = 0; i < input.transitionCount && i < InputSnapshot::kMaxTransitions; ++i) {
        const int button = ToImGuiButton (input.transitions[i].button);
        if (button >= 0)
            io.AddMouseButtonEvent (button, input.transitions[i].down);
    }
    if (input.wheelDelta != 0)
        io.AddMouseWheelEvent (0.0f, float (input.wheelDelta) / 120.0f);
    io.AddKeyEvent (ImGuiMod_Shift, input.shift);
    viewerhud::BeginVilniusRegionFrame ();
    const bool wasTextActive = impl_->shell.exposedSurfaces.textActive;
    impl_->shell.exposedSurfaces.textActive = false;
    if (wasTextActive) {
        for (const auto& key : input.textKeys) {
            io.AddKeyEvent (ImGuiMod_Ctrl, key.ctrl);
            io.AddKeyEvent (ImGuiMod_Shift, key.shift);
            io.AddKeyEvent (ImGuiMod_Alt, key.alt);
            if (const auto mapped = hudshell::TextKey (key.code); mapped != ImGuiKey_None)
                io.AddKeyEvent (mapped, key.down);
        }
        for (char16_t text : input.text)
            io.AddInputCharacterUTF16 (text);
    }

    // Every HUD's style (HudShell.hpp) at the system's DPI -- the scale the overlays' 3D HUD
    // takes too -- times the text size the user chose.
    const UINT systemDpi = ::GetDpiForSystem ();
    const float dpiScale = systemDpi != 0 ? float (systemDpi) / 96.0f : 1.0f;
    hudshell::BaseStyle (dpiScale * hudshell::FontScaleOfStep (impl_->shell.fontStep));

    impl_->renderer->NewFrame (width, height, Diligent::SURFACE_TRANSFORM_IDENTITY);
    ImGui::NewFrame ();
    ImGui::PushFont (impl_->font, 13.0f * dpiScale);
    const auto render = [&] () {
        ImGui::PopFont ();
        ImGui::Render ();
        impl_->renderer->RenderDrawData (context, ImGui::GetDrawData ());
        impl_->renderer->EndFrame ();
    };
    if (showControls && state.captureFrame.active) {
        if (wasTextActive) {
            viewportcursor::SetHudTextActive (false);
            io.ClearInputKeys ();
        }
        state.graphInteractionActive = false;
        state.wantsMouse =
            viewerhud::DrawCaptureFrame (state, impl_->shell.captureDock, { width, height }, dpiScale, &scene.sunStudy);
        viewportcursor::SetCaptureCursor (state.captureFrame.hotX, state.captureFrame.hotY,
                                          ImGui::GetMouseCursor () == ImGuiMouseCursor_ResizeAll);
        render ();
        return;
    }

    viewportcursor::SetCaptureCursor (0, 0, false);
    // The frame's cost, every frame: the badge and Debug both say it.
    const float frameMs = io.DeltaTime * 1000.0f;
    if (frameMs > impl_->worstMsInWindow)
        impl_->worstMsInWindow = frameMs;
    if (impl_->worstMsInWindow > impl_->heldWorstMs || now >= impl_->heldUntilSeconds) {
        impl_->heldWorstMs = impl_->worstMsInWindow;
        impl_->heldUntilSeconds = now + kWorstHoldSeconds;
        impl_->worstMsInWindow = 0.0f;
    }

    ImDrawList* annotationDrawList = ImGui::GetBackgroundDrawList ();
    for (const ScreenTriangle& triangle : annotations.triangles) {
        const uint32_t rgba = triangle.rgba;
        annotationDrawList->AddTriangleFilled (
            { triangle.points[0].x, triangle.points[0].y }, { triangle.points[1].x, triangle.points[1].y },
            { triangle.points[2].x, triangle.points[2].y },
            IM_COL32 ((rgba >> 24) & 0xFFu, (rgba >> 16) & 0xFFu, (rgba >> 8) & 0xFFu, rgba & 0xFFu));
    }
    for (const ScreenLine& line : annotations.lines) {
        const uint32_t rgba = line.rgba;
        annotationDrawList->AddLine (
            { line.from.x, line.from.y }, { line.to.x, line.to.y },
            IM_COL32 ((rgba >> 24) & 0xFFu, (rgba >> 16) & 0xFFu, (rgba >> 8) & 0xFFu, rgba & 0xFFu), line.width);
    }
    for (const ScreenLabel& label : annotations.labels) {
        const uint32_t rgba = label.rgba;
        const float fontSize = label.fontSize > 0.0f ? label.fontSize : ImGui::GetFontSize ();
        const ImVec2 extent = ImGui::GetFont ()->CalcTextSizeA (fontSize, FLT_MAX, 0.0f, label.text.c_str ());
        const ImVec2 position = label.centered ? ImVec2 { label.anchor.x - extent.x * 0.5f, label.anchor.y }
                                               : ImVec2 { label.anchor.x + 4.0f, label.anchor.y - extent.y - 3.0f };
        if (label.backgroundPanel) {
            annotationDrawList->AddRectFilled ({ position.x - 3.0f, position.y - 2.0f },
                                               { position.x + extent.x + 3.0f, position.y + extent.y + 2.0f },
                                               IM_COL32 (255, 255, 255, 224), 2.0f);
        }
        annotationDrawList->AddText (
            ImGui::GetFont (), fontSize, position,
            IM_COL32 ((rgba >> 24) & 0xFFu, (rgba >> 16) & 0xFFu, (rgba >> 8) & 0xFFu, rgba & 0xFFu),
            label.text.c_str ());
    }

    if (!showControls) {
        if (wasTextActive)
            viewportcursor::SetHudTextActive (false);
        render ();
        state.wantsMouse = false;
        return;
    }

    // ---- the instruction banner (PLAT-RE111) -------------------------------
    //
    // ⚠️ FIRST, AND ACROSS THE TOP, BECAUSE IT IS THE ONLY TEXT THE USER CAN
    // READ MID-NAVIGATION. Archicad's DG palette does not repaint during a
    // navigation drag, so the status line `evp.ui.progress` writes to is frozen
    // exactly when a measurement run needs to say what to do next. The overlay
    // renders every frame regardless.
    //
    // ⚠️ NoInputs, LIKE THE CALLOUT AND FOR THE SAME REASON. Without it the
    // banner counts as a hovered ImGui item wherever it sits, `WantCaptureMouse`
    // goes true, and navigation stops working under the very thing telling the
    // user to navigate.
    if (!state.instruction.empty ()) {
        ImGui::SetNextWindowPos (ImVec2 (float (width) * 0.5f, 16.0f), ImGuiCond_Always, ImVec2 (0.5f, 0.0f));
        ImGui::SetNextWindowBgAlpha (0.85f);
        const ImGuiWindowFlags bannerFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
                                             ImGuiWindowFlags_NoInputs;
        if (ImGui::Begin ("##instruction", nullptr, bannerFlags)) {
            // Twice the default size: this is read at arm's length, in
            // peripheral vision, while the hand is busy dragging the view.
            ImGui::SetWindowFontScale (2.0f);
            ImGui::TextColored (ImVec4 (1.0f, 0.85f, 0.25f, 1.0f), "%s", state.instruction.c_str ());
            if (state.instructionSecondsRemaining >= 0.0) {
                ImGui::SetWindowFontScale (3.0f);
                ImGui::Text ("%.0f", std::ceil (state.instructionSecondsRemaining));
            }
            ImGui::SetWindowFontScale (1.0f);
        }
        ImGui::End ();
    }

    RefreshSunStudySunPathData (
        state, scene.sunStudy.drawing && scene.sunStudy.analysisKind == 0 ? scene.sunStudy.studyId : std::string ());
    // ⚠️ THE READ-ONLY OVERLAY SURFACE KEEPS ITS FLAT READOUT (HANDOFF-HudTabs.md caveat 4):
    // `WS_EX_TRANSPARENT` is all-or-nothing per window (PLAT-RE55), so there every widget
    // would DRAW and none could be clicked. Everywhere else the HUD is the overlays' design.
    if (state.readOnly) {
        ImGui::SetNextWindowPos (ImVec2 (12.0f, 12.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize (ImVec2 (300.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin ("Tapioca viewport")) {
            ImGui::Text ("%.1f fps   %u x %u", state.fps, width, height);
            // The worst frame of the last seconds, held to be read: a stall the mean hides.
            if (impl_->heldWorstMs > kSlowFrameMs)
                ImGui::TextColored (ImVec4 (1.0f, 0.55f, 0.35f, 1.0f), "worst %.0f ms", impl_->heldWorstMs);
            else
                ImGui::TextDisabled ("worst %.0f ms", impl_->heldWorstMs);
            if (!state.adapter.empty ())
                ImGui::TextWrapped ("%s", state.adapter.c_str ());
            ImGui::Separator ();
            ImGui::TextDisabled ("overlay: click-through, display only");
            ImGui::Text (
                "view %s   surfaces %s",
                kDebugViewNames[state.debugView >= 0 && state.debugView < kDebugViewCount ? state.debugView : 0],
                kRenderModeNames[state.renderMode >= 0 && state.renderMode < kRenderModeCount ? state.renderMode : 0]);
            ImGui::Text ("quality %s   projection %s",
                         kRenderQualityNames[state.renderQuality >= 0 && state.renderQuality < kRenderQualityCount
                                                 ? state.renderQuality
                                                 : 0],
                         state.orthographic ? "orthographic" : "perspective");
            ImGui::Separator ();
            ImGui::Text ("elements %llu", (unsigned long long) scene.elements);
            ImGui::Text ("triangles %llu", (unsigned long long) scene.triangles);
            ImGui::Text ("materials %llu   misses %llu", (unsigned long long) scene.materials,
                         (unsigned long long) scene.materialMisses);
            if (scene.pending > 0)
                ImGui::TextColored (ImVec4 (1.0f, 0.8f, 0.2f, 1.0f), "extracting: %llu queued",
                                    (unsigned long long) scene.pending);
            ImGui::Separator ();
            DrawLightInspector (state, scene);
            DrawShadowSettings (state, scene);
            ImGui::Text ("draws %llu   materials in pool %llu", (unsigned long long) scene.drawCalls,
                         (unsigned long long) scene.materials);
        }
        ImGui::End ();
    }
    else {
        viewerhud::Frame figures;
        figures.frameMs = frameMs;
        figures.worstMs = impl_->heldWorstMs;
        figures.dpiScale = dpiScale;
        figures.fontNote = impl_->fontNote.c_str ();
        viewerhud::Draw (impl_->shell, state, scene, width, height, impl_->font, figures);
    }
    if (wasTextActive != impl_->shell.exposedSurfaces.textActive) {
        viewportcursor::SetHudTextActive (impl_->shell.exposedSurfaces.textActive);
        if (wasTextActive)
            io.ClearInputKeys ();
    }

    if (state.showGraphInteractionLab)
        impl_->graphInteractionLab.Draw (width, height, input, state.frameLatency, state.showGraphInteractionLab,
                                         state.graphInteractionFastPath);
    if (state.showWidgetGallery)
        ui::GalleryWindow (impl_->gallery, state.showWidgetGallery);
    state.planting.climateState.roseNorth = scene.northDegrees * 0.017453292519943295;
    state.graphInteractionActive = ImGui::IsAnyItemActive ();
    DrawSunStudyInspectorTooltip (state, input, width, height);
    DrawSunStudyBoundsOverlay (state, viewProj, width, height);
    viewerhud::DrawVilniusRegion (viewProj, width, height);
    DrawSunStudySunPath (state, viewProj, width, height);
    DrawSunStudyPointOverlay (state, viewProj, width, height);
    DrawSunStudyPointMenu (state);
    viewerhud::DrawViewpointOverlay (state, viewProj, width, height);

    // ⚠️ NO FRAME-COST BADGE OVER THE VIEW (the user, 2026-10-03: a leftover panel; remove it).
    // The cost is the Debug tab's -- the rate, this frame, the worst of the last seconds -- and
    // the read-only surface's flat readout says it, which has no tabs.

    DrawHoverCallout (state, input, width, height);

    // The picked element's facts: the Selection tab's, but on the read-only surface, which has
    // no tabs and keeps its window.
    if (state.readOnly)
        DrawSelectedElementWindow (state, height);

    render ();

    // ⚠️ READ BACK AFTER Render, NOT BEFORE. WantCaptureMouse is only meaningful
    // once the frame's widgets have been submitted; asking at the top of the
    // frame reports the PREVIOUS frame's answer, and the camera then orbits the
    // model on the click that was meant for the combo box.
    state.wantsMouse = io.WantCaptureMouse;
}

namespace {
// The legend's scale for a screenshot at `scale`: the panel's own system-DPI
// scale times the image's. Fonts and sizes follow it exactly as Draw does.
float CaptureDpiScale (float scale)
{
    const UINT systemDpi = ::GetDpiForSystem ();
    return (systemDpi != 0 ? float (systemDpi) / 96.0f : 1.0f) * scale;
}
} // namespace

uint32_t DiligentHud::CaptureLegendHeight (float scale) const
{
    // The taller half (#156): the colour title, bar and hour labels (3.25
    // lines), against location / period / spilled swatches on the left; tight
    // item spacing and a quarter-line margin above and below.
    return uint32_t (std::lround (4.25f * 13.0f * CaptureDpiScale (scale)));
}

uint32_t DiligentHud::CaptureTableHeight (float scale, size_t rows, size_t footerLines) const
{
    // Title, subtitle, header, rows, total and footer, at the table's cell
    // padding, plus the window's margins: measured again when drawn.
    const float line = 13.0f * CaptureDpiScale (scale);
    return uint32_t (std::lround (line * (5.0f + 1.5f * float (rows + 2) + 1.2f * float (footerLines))));
}

uint32_t DiligentHud::DrawCaptureTable (Diligent::IDeviceContext* context, uint32_t width, uint32_t height, float scale,
                                        const surfacetakeoff::ShotTable& table)
{
    if (context == nullptr || !impl_->ready || width == 0 || height == 0)
        return 0;
    std::lock_guard<std::mutex> lock (ImGuiContextMutex ());
    ImGui::SetCurrentContext (impl_->context);
    ImGuiIO& io = ImGui::GetIO ();
    io.DisplaySize = ImVec2 (float (width), float (height));
    io.DeltaTime = 1.0f / 60.0f;
    io.AddMousePosEvent (-FLT_MAX, -FLT_MAX); // no hover carried into the image
    const float dpiScale = CaptureDpiScale (scale);
    hudshell::BaseStyle (dpiScale * hudshell::FontScaleOfStep (impl_->shell.fontStep));
    impl_->renderer->NewFrame (width, height, Diligent::SURFACE_TRANSFORM_IDENTITY);
    ImGui::NewFrame ();
    ImGui::PushFont (impl_->font, 13.0f * dpiScale);
    const float used = surfacetakeoff::DrawShotTable (table, float (width), float (height));
    ImGui::PopFont ();
    ImGui::Render ();
    impl_->renderer->RenderDrawData (context, ImGui::GetDrawData ());
    impl_->renderer->EndFrame ();
    return uint32_t (std::ceil (used));
}

void DiligentHud::DrawCaptureLegend (Diligent::IDeviceContext* context, uint32_t width, uint32_t height, float scale,
                                     const DiligentSceneStats& scene, const HudState& state, int captionRow,
                                     Diligent::ITextureView* preview)
{
    if (context == nullptr || !impl_->ready || width == 0 || height == 0)
        return;
    std::lock_guard<std::mutex> lock (ImGuiContextMutex ());
    ImGui::SetCurrentContext (impl_->context);
    ImGuiIO& io = ImGui::GetIO ();
    io.DisplaySize = ImVec2 (float (width), float (height));
    io.DeltaTime = 1.0f / 60.0f;
    // ⚠️ NO POINTER: a hover state carried into the image would draw a tooltip.
    io.AddMousePosEvent (-FLT_MAX, -FLT_MAX);
    const float dpiScale = CaptureDpiScale (scale);
    hudshell::BaseStyle (dpiScale * hudshell::FontScaleOfStep (impl_->shell.fontStep));
    impl_->renderer->NewFrame (width, height, Diligent::SURFACE_TRANSFORM_IDENTITY);
    ImGui::NewFrame ();
    ImGui::PushFont (impl_->font, 13.0f * dpiScale);
    if (captionRow == -2) {
        const auto& look = hudshell::PlainLook ();
        const int colors = hudshell::PushLook (look, dpiScale);
        ImGui::GetBackgroundDrawList ()->AddRectFilled ({ 0, 0 }, { float (width), float (height) },
                                                        hudshell::Packed (look.backgroundRgba | 255u));
        if (preview)
            ImGui::GetBackgroundDrawList ()->AddImage (ImTextureID (uintptr_t (preview)), { 0, 0 },
                                                       { float (width), float (height) });
        ImGui::SetNextWindowPos ({ width * .5f, height * .5f }, ImGuiCond_Always, { .5f, .5f });
        ImGui::Begin ("Shadow analysis export", nullptr,
                      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoCollapse);
        ImGui::TextUnformatted (state.captureFrame.progressText.c_str ());
        ImGui::PushStyleColor (ImGuiCol_PlotHistogram, ImGui::GetStyleColorVec4 (ImGuiCol_TextDisabled));
        ImGui::ProgressBar (state.captureFrame.progress, { 240 * dpiScale, 0 });
        ImGui::PopStyleColor ();
        ImGui::End ();
        ImGui::PopStyleColor (colors);
        ImGui::PopStyleVar (hudshell::kLookVars);
    }
    else if (captionRow < 0)
        DrawSunStudyCaptureLegend (state, scene, width, height);
    else {
        const auto& f = state.captureFrame;
        const auto grid = f.seasonal ? ScreenshotSize { uint32_t (f.clocks.size ()), 3 }
                                     : TimeGrid (f.panelSteps.size (), { width, state.captureFrame.gridHeight });
        const auto font = (std::min) (ImGui::GetFontSize (), float (height) * .45f);
        for (unsigned col = 0; col < grid.width; ++col) {
            const size_t i = size_t (captionRow) * grid.width + col;
            if (i >= f.captions.size ())
                break;
            if (f.seasonal) {
                const auto tile = SeasonalTileOf ({ width, f.gridHeight }, grid.width, unsigned (i), scale);
                const float top =
                    float (captionRow ? tile.header + (f.gridHeight - tile.header) * unsigned (captionRow) / 3 : 0);
                const auto& box = tile.image;
                const float cx = (box.left + box.right) * .5f;
                auto textAt = [&] (const char* s, float x, float y, float maxWidth, float maxHeight) {
                    const auto extent = ImGui::CalcTextSize (s);
                    const float ratio = (std::min) ({ 1.f, maxWidth / (std::max) (extent.x, 1.f),
                                                      maxHeight / (std::max) (extent.y, 1.f) });
                    ImGui::GetForegroundDrawList ()->AddText (
                        ImGui::GetFont (), ImGui::GetFontSize () * ratio,
                        { x - extent.x * ratio * .5f, y - extent.y * ratio * .5f },
                        hudshell::Packed (hudshell::PlainLook ().textRgba), s);
                };
                if (!captionRow) {
                    char clock[12];
                    int m = f.clocks[col];
                    std::snprintf (clock, sizeof (clock), "%02d:%02d", m / 60, m % 60);
                    textAt (clock, cx, tile.header * .5f, float (box.Width ()), float (tile.header));
                }
                if (!col)
                    textAt (f.seasonLabels[captionRow].c_str (), tile.gutter * .5f, (box.top + box.bottom) * .5f - top,
                            tile.gutter - 2.f * tile.gap, float (box.Height ()));
                textAt (f.captions[i].c_str (), cx, box.bottom - top + tile.gap + tile.caption * .5f,
                        (width - tile.gutter) / grid.width - 2.f * tile.gap, float (tile.caption));
                continue;
            }
            const char* text = f.captions[i].c_str ();
            const float measured = ImGui::CalcTextSize (text).x;
            const auto fitted =
                (std::min) (font, ImGui::GetFontSize () * (width / grid.width - 3) / (std::max) (1.f, measured));
            const auto w = measured * fitted / ImGui::GetFontSize ();
            ImGui::GetForegroundDrawList ()->AddText (
                ImGui::GetFont (), fitted, { (col + .5f) * width / grid.width - w * .5f, (height - 2 * fitted) * .5f },
                IM_COL32 (32, 32, 32, 255), text);
        }
    }
    ImGui::PopFont ();
    ImGui::Render ();
    impl_->renderer->RenderDrawData (context, ImGui::GetDrawData ());
    impl_->renderer->EndFrame ();
}

} // namespace archviz
} // namespace geomsrv
