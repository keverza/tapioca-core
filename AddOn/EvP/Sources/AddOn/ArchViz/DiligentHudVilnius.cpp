// OVERLAY-INVARIANTS.md: standalone Vision HUD, using the existing camera and pointer ownership.
#include "ArchViz/DiligentHudVilnius.hpp"
#include "ArchViz/DiligentHud.hpp"
#include "ArchViz/HudGumball.hpp"
#include "ArchViz/InputRingBuffer.hpp"
#include "ArchViz/MatrixMath.hpp"
#include "ArchViz/VilniusContext.hpp"
#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace geomsrv::archviz::viewerhud {
namespace city = tapioca::vilnius;
namespace {
struct RegionHud {
    city::Request settings;
    bool shown = false;
    int grip = -1, hot = -1, terrainReplanTicket = 0;
    unsigned project = 0;
    double plane = 0;
    std::array<double, 2> grab {};
};
thread_local RegionHud s_region;

bool ValidBounds (const std::array<double, 4>& b)
{
    const auto width = b[2] - b[0], height = b[3] - b[1];
    return width >= 1 && width <= 2000 && height >= 1 && height <= 2000 &&
           std::all_of (b.begin (), b.end (), [] (double v) { return std::abs (v) <= 50000; });
}

constexpr int kCentre = 4;
constexpr int kX[4] = { 0, 2, 2, 0 };
constexpr int kY[4] = { 1, 1, 3, 3 };
std::array<double, 2> GripPoint (int grip)
{
    const auto& b = s_region.settings.bounds;
    if (grip == kCentre)
        return { (b[0] + b[2]) * 0.5, (b[1] + b[3]) * 0.5 };
    return { b[kX[grip]], b[kY[grip]] };
}

bool ProjectGrip (int grip, const float vp[16], uint32_t width, uint32_t height, ImVec2& pixel)
{
    const auto p = GripPoint (grip);
    const float world[] = { float (p[0]), float (p[1]), float (s_region.plane), 1 };
    float clip[4];
    TransformPoint (clip, world, vp);
    if (clip[3] <= 0.001f || clip[2] < 0)
        return false;
    pixel = { (0.5f + 0.5f * clip[0] / clip[3]) * width, (0.5f - 0.5f * clip[1] / clip[3]) * height };
    return std::isfinite (pixel.x) && std::isfinite (pixel.y);
}
} // namespace

void BeginVilniusRegionFrame ()
{
    s_region.shown = false;
}

void DrawVilniusSection ()
{
    if (!ImGui::CollapsingHeader ("Vilnius 3D context"))
        return;
    {
        std::lock_guard lock (city::mutex);
        if (s_region.project != city::projectGeneration) {
            s_region = {};
            s_region.project = city::projectGeneration;
        }
        s_region.plane = city::floorZ;
    }
    s_region.shown = true;
    auto& settings = s_region.settings;
    ImGui::InputScalarN ("Min XY (m)", ImGuiDataType_Double, settings.bounds.data (), 2, nullptr, nullptr, "%.2f");
    ImGui::InputScalarN ("Max XY (m)", ImGuiDataType_Double, settings.bounds.data () + 2, 2, nullptr, nullptr, "%.2f");
    ImGui::TextWrapped ("Drag a corner to resize or the centre to move the download rectangle.");
    const bool regionOk = ValidBounds (settings.bounds);
    if (!regionOk)
        ImGui::TextWrapped ("Width and height must each be 1–2,000 m, within 50 km of the project origin.");
    ImGui::InputDouble ("Elevation adjustment (m)", &settings.heightOffset, 0, 0, "%.2f");
    ImGui::Checkbox ("Registered parcels", &settings.parcels);
    ImGui::Checkbox ("Topography (Vilnius 2022 DTM)", &settings.topography);
    const auto preview = city::preview.load ();
    const bool hasTerrain = preview && preview->terrain;
    bool smoothingEdited = false;
    if (settings.topography || hasTerrain) {
        ImGui::InputDouble ("Contour interval (m)", &settings.contourInterval, 0.25, 1.0, "%.2f");
        constexpr double minimum = 0;
        ImGui::SliderScalar ("Terrain smoothing (m)", ImGuiDataType_Double, &settings.terrainSmoothing, &minimum,
                             &city::kMaxTerrainSmoothing, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        smoothingEdited = ImGui::IsItemDeactivatedAfterEdit ();
        ImGui::TextWrapped (
            "Smooths terrain before tracing contours. The preview updates when you release the slider.");
        ImGui::InputDouble ("Simplify contours (m)", &settings.contourTolerance, 0.1, 0.5, "%.2f");
        ImGui::TextWrapped ("Simplification sets the allowed horizontal deviation. Use 0 for full contour detail.");
    }
    const bool terrainOk = settings.contourInterval >= 0.25 && settings.contourInterval <= 100 &&
                           settings.contourTolerance >= 0 && settings.contourTolerance <= 10;
    if ((settings.topography || hasTerrain) && !terrainOk)
        ImGui::TextWrapped ("Use a contour interval of 0.25–100 m and a simplification of 0–10 m.");
    const char* labels[] = {
        "Existing buildings",        "Infrastructure",         "Project proposals",         "Technical projects",
        "Concepts / vision",         "Draft plan regulations", "Draft plan development",    "Approved plan regulations",
        "Approved plan development", "Draft building permits", "Approved building permits", "2015 plan (expired)",
        "2021 background height",    "2021 maximum height"
    };
    for (int i = 0; i < int (std::size (labels)); ++i)
        ImGui::CheckboxFlags (labels[i], &settings.mask, 1 << i);

    std::lock_guard lock (city::mutex);
    ImGui::BeginDisabled (!regionOk || (settings.topography && !terrainOk) ||
                          (!settings.mask && !settings.parcels && !settings.topography));
    if (ImGui::Button ("Get Vilnius context")) {
        city::request = settings;
        city::request->ticket = ++city::ticket;
        city::pendingTerrain.reset ();
        city::pendingTerrainTicket = 0;
        city::status = "Fetching geometry for the download rectangle...";
    }
    ImGui::EndDisabled ();
    if (hasTerrain) {
        ImGui::BeginDisabled (!terrainOk);
        const bool update = ImGui::Button ("Update terrain preview");
        const bool autoUpdate = smoothingEdited && terrainOk &&
                                (preview->ticket == city::ticket || s_region.terrainReplanTicket == city::ticket);
        if (update || autoUpdate) {
            city::request = settings;
            city::request->ticket = ++city::ticket;
            city::request->replan = true;
            s_region.terrainReplanTicket = city::ticket;
            city::pendingTerrain.reset ();
            city::pendingTerrainTicket = 0;
            city::status = "Rebuilding contours for the downloaded terrain...";
        }
        ImGui::EndDisabled ();
    }
    ImGui::BeginDisabled (!preview || preview->targetLayers.empty ());
    if (ImGui::BeginCombo ("Target Archicad layer", city::selectedLayer.c_str ())) {
        if (preview)
            for (const auto& layer : preview->targetLayers)
                if (ImGui::Selectable (layer.c_str (), layer == city::selectedLayer))
                    city::selectedLayer = layer;
        ImGui::EndCombo ();
    }
    ImGui::EndDisabled ();
    if (preview && preview->targetLayers.empty ())
        ImGui::TextWrapped ("No writable layer found. Unlock and show a layer, then fetch the context again.");
    const bool bakeable =
        preview && (hasTerrain || !preview->ringKeys.empty () ||
                    std::find (preview->bakeMesh.begin (), preview->bakeMesh.end (), true) != preview->bakeMesh.end ());
    ImGui::BeginDisabled (!bakeable || preview->ticket != city::ticket || city::selectedLayer.empty ());
    if (ImGui::Button ("Bake preview to floor 0")) {
        city::request.emplace ();
        city::request->bake = true;
        city::request->ticket = city::ticket;
        city::request->layer = city::selectedLayer;
        city::status = "Baking reviewed geometry...";
    }
    ImGui::EndDisabled ();
    if (preview && ImGui::Button ("Remove preview")) {
        ++city::ticket;
        city::request.reset ();
        city::pendingTerrain.reset ();
        city::pendingTerrainTicket = 0;
        city::preview.store (nullptr);
        city::status = "Preview removed.";
    }
    ImGui::TextWrapped ("%s", city::status.c_str ());
}

void DrawVilniusRegion (const float vp[16], uint32_t width, uint32_t height)
{
    if (!s_region.shown || !ValidBounds (s_region.settings.bounds))
        return;
    constexpr ImU32 colour = IM_COL32 (72, 210, 216, 255);
    ImVec2 points[5];
    bool visible[5];
    for (int i = 0; i <= kCentre; ++i)
        visible[i] = ProjectGrip (i, vp, width, height, points[i]);
    auto* overlay = ImGui::GetBackgroundDrawList ();
    for (int i = 0; i < kCentre; ++i)
        if (visible[i] && visible[(i + 1) % kCentre])
            overlay->AddLine (points[i], points[(i + 1) % kCentre], colour, 2.0f);
    for (int i = 0; i <= kCentre; ++i)
        if (visible[i])
            DrawGumballMarker (points[i], overlay, i == s_region.grip || i == s_region.hot, colour);
}

bool ServiceVilniusRegion (HudState& state, const InputSnapshot& input, const float vp[16], uint32_t width,
                           uint32_t height, const float origin[3], const float direction[3])
{
    s_region.hot = -1;
    if (!s_region.shown || state.readOnly || input.escape || !ValidBounds (s_region.settings.bounds)) {
        s_region.grip = -1;
        return false;
    }
    if (input.inside && !state.wantsMouse) {
        const auto x = CursorTargetX (input, width), y = CursorTargetY (input, height);
        double closest = kGumballMarkerPickPixels;
        for (int i = 0; i <= kCentre; ++i) {
            ImVec2 pixel;
            if (ProjectGrip (i, vp, width, height, pixel)) {
                const double distance = std::hypot (x - pixel.x, y - pixel.y);
                if (distance < closest) {
                    closest = distance;
                    s_region.hot = i;
                }
            }
        }
    }
    bool pressed = false, released = false;
    for (int i = 0; i < input.transitionCount; ++i) {
        const auto& edge = input.transitions[i];
        if (edge.button == kMouseLeft) {
            pressed |= edge.down;
            released |= !edge.down;
        }
    }
    const bool held = (input.buttons & kMouseLeft) != 0;
    const double t = std::abs (direction[2]) > 1e-6 ? (s_region.plane - origin[2]) / direction[2] : -1;
    const std::array<double, 2> plane { origin[0] + t * direction[0], origin[1] + t * direction[1] };
    if (t > 0 && pressed && s_region.hot >= 0 && s_region.grip < 0) {
        s_region.grip = s_region.hot;
        const auto p = GripPoint (s_region.grip);
        s_region.grab = { p[0] - plane[0], p[1] - plane[1] };
    }
    const int grip = s_region.grip;
    if (grip < 0)
        return false;
    state.viewpointOwnsMouse = true;
    if (t > 0) {
        const double x = plane[0] + s_region.grab[0], y = plane[1] + s_region.grab[1];
        auto bounds = s_region.settings.bounds;
        if (grip == kCentre) {
            const auto prior = GripPoint (grip);
            bounds[0] += x - prior[0], bounds[2] += x - prior[0];
            bounds[1] += y - prior[1], bounds[3] += y - prior[1];
        }
        else {
            const auto anchorX = bounds[kX[grip] == 0 ? 2 : 0], anchorY = bounds[kY[grip] == 1 ? 3 : 1];
            bounds[kX[grip]] = kX[grip] == 0 ? std::clamp (x, anchorX - 2000, anchorX - 1)
                                             : std::clamp (x, anchorX + 1, anchorX + 2000);
            bounds[kY[grip]] = kY[grip] == 1 ? std::clamp (y, anchorY - 2000, anchorY - 1)
                                             : std::clamp (y, anchorY + 1, anchorY + 2000);
        }
        if (ValidBounds (bounds))
            s_region.settings.bounds = bounds;
    }
    if (!held || released)
        s_region.grip = -1;
    return true;
}
} // namespace geomsrv::archviz::viewerhud
