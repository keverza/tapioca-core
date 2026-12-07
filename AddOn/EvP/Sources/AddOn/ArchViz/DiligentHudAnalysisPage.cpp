// Shared Analysis presentation, independent of the native Selection/Debug owners.
#include "ArchViz/DiligentHudShell.hpp"
#include "ArchViz/HudShellTabs.hpp"
#include "ArchViz/VilniusContext.hpp"
#include <imgui.h>
#include <algorithm>

namespace geomsrv::archviz::viewerhud {
namespace {
void VilniusSection ()
{
    namespace city = tapioca::vilnius;
    if (!ImGui::CollapsingHeader ("Vilnius 3D context"))
        return;
    static thread_local city::Request settings;
    ImGui::SliderInt ("Radius padding (m)", &settings.radius, 1, 1000);
    ImGui::InputDouble ("Elevation adjustment (m)", &settings.heightOffset, 0, 0, "%.2f");
    ImGui::Checkbox ("Registered parcels", &settings.parcels);
    const char* labels[] = {
        "Existing buildings",        "Infrastructure",         "Project proposals",         "Technical projects",
        "Concepts / vision",         "Draft plan regulations", "Draft plan development",    "Approved plan regulations",
        "Approved plan development", "Draft building permits", "Approved building permits", "2015 plan (expired)",
        "2021 background height",    "2021 maximum height"
    };
    for (int i = 0; i < int (std::size (labels)); ++i)
        ImGui::CheckboxFlags (labels[i], &settings.mask, 1 << i);
    ImGui::TextWrapped ("Vegetation point clouds and photogrammetry are not supported by this object importer.");
    std::lock_guard lock (city::mutex);
    if (ImGui::Button ("Get Vilnius context")) {
        settings.ticket = ++city::ticket;
        city::request = settings;
        city::status = "Fetching geometry at the project origin...";
    }
    const auto preview = city::preview.load ();
    ImGui::BeginDisabled (!preview || preview->targetLayers.empty ());
    if (ImGui::BeginCombo ("Target Archicad layer", city::selectedLayer.c_str ())) {
        if (preview)
            for (const auto& layer : preview->targetLayers) {
                if (ImGui::Selectable (layer.c_str (), layer == city::selectedLayer))
                    city::selectedLayer = layer;
            }
        ImGui::EndCombo ();
    }
    ImGui::EndDisabled ();
    if (preview && preview->targetLayers.empty ())
        ImGui::TextWrapped ("No writable layer found. Unlock and show a layer, then fetch the context again.");
    const bool bakeable =
        preview && (!preview->ringKeys.empty () ||
                    std::find (preview->bakeMesh.begin (), preview->bakeMesh.end (), true) != preview->bakeMesh.end ());
    ImGui::BeginDisabled (!bakeable || preview->ticket != city::ticket || city::selectedLayer.empty ());
    if (ImGui::Button ("Bake preview to floor 0")) {
        city::request = city::Request { true, 0, 0, city::ticket, 0, false, city::selectedLayer };
        city::status = "Baking reviewed geometry...";
    }
    ImGui::EndDisabled ();
    if (preview && ImGui::Button ("Remove preview")) {
        ++city::ticket;
        city::request.reset ();
        city::preview.store (nullptr);
        city::status = "Preview removed.";
    }
    ImGui::TextWrapped ("%s", city::status.c_str ());
}
} // namespace
void SunStudyPage (HudState& state, const DiligentSceneStats& scene)
{
    // ⚠️ THE TAB BAR ONLY REPORTS AND OBEYS THE FOCUS (AnalysisTabs.hpp). Which
    // study arrived, and so which tab to select, is decided once a frame by
    // ApplyAnalysisView, whichever page is open; a clear never selects a tab.
    auto& focus = state.analysisFocus;
    const auto flags = [&focus] (int tab) {
        return focus.selectTab == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    };
    if (!hudshell::BeginSubTabs ("##analysis-study"))
        return;
    if (ImGui::BeginTabItem ("Sun study", nullptr, flags (analysistabs::kSunTab))) {
        analysistabs::Opened (focus, analysistabs::kSunTab);
        ReleasePlantingDisplay (state); // the Sun tab's own colours and bands
        state.viewpointPlacing = false;
        state.viewpointPlacingTarget = false;
        state.viewpointPickingContext = false;
        VilniusSection ();
        DrawSunStudyHudSection (state, scene);
        ImGui::EndTabItem ();
    }
    // #278 Stage 1C: planting suitability, a sun study per layer height.
    if (ImGui::BeginTabItem ("Planting", nullptr, flags (analysistabs::kPlantingTab))) {
        analysistabs::Opened (focus, analysistabs::kPlantingTab);
        state.viewpointPlacing = false;
        state.viewpointPlacingTarget = false;
        state.viewpointPickingContext = false;
        DrawPlantingHudSection (state, scene);
        ImGui::EndTabItem ();
    }
    if (ImGui::BeginTabItem ("Surface visibility", nullptr, flags (analysistabs::kSurfaceVisibilityTab))) {
        analysistabs::Opened (focus, analysistabs::kSurfaceVisibilityTab);
        state.viewpointPlacing = false;
        state.viewpointPickingContext = false;
        DrawVisibilityHudSection (state, scene, 0);
        ImGui::EndTabItem ();
    }
    if (ImGui::BeginTabItem ("Point visibility", nullptr, flags (analysistabs::kPointVisibilityTab))) {
        analysistabs::Opened (focus, analysistabs::kPointVisibilityTab);
        state.viewpointPickingContext = false;
        DrawVisibilityHudSection (state, scene, 1);
        ImGui::EndTabItem ();
    }
    if (ImGui::BeginTabItem ("Viewpoint", nullptr, flags (analysistabs::kViewpointTab))) {
        analysistabs::Opened (focus, analysistabs::kViewpointTab);
        DrawViewpointHudSection (state);
        ImGui::EndTabItem ();
    }
    hudshell::EndSubTabs ();
}
} // namespace geomsrv::archviz::viewerhud
