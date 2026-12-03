#include "SunStudy/SunStudyPlantingClimate.hpp"
#include "ArchViz/DiligentHudPlantingParts.hpp"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace geomsrv::archviz::plantinghud {

namespace {
constexpr const char* kMonths[] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

void Figure (double v)
{
    ImGui::TableNextColumn ();
    if (std::isfinite (v))
        ImGui::Text ("%.1f", v);
    else
        ImGui::TextDisabled ("-");
}
} // namespace

void PrepareWeatherCharts (planting::ClimateState& climate)
{
    using evp::sunstudy::WeatherField;
    climate.windBandHours = {};
    climate.calmHours = climate.windMissingHours = 0.0;
    climate.timelineDay = 0;
    const double dt = climate.data->IntervalHours ();
    for (const auto& record : climate.data->records) {
        const double speed = record.Get (WeatherField::WindSpeed);
        const double direction = record.Get (WeatherField::WindDirection);
        if (std::isfinite (speed) && speed < 0.5)
            climate.calmHours += dt;
        else if (std::isfinite (speed) && std::isfinite (direction)) {
            constexpr double breaks[] = { 2, 4, 6, 10 };
            const auto band = std::upper_bound (std::begin (breaks), std::end (breaks), speed) - std::begin (breaks);
            climate.windBandHours[size_t ((direction + 11.25) / 22.5) % 16][band] += dt;
        }
        else
            climate.windMissingHours += dt;
    }
}

void DrawWeatherCharts (planting::ClimateState& climate)
{
    if (!climate.data || !ImGui::TreeNode ("Weather timeline and wind rose"))
        return;
    const auto& weather = *climate.data;
    const auto& id = weather.identity;
    ImGui::TextWrapped ("%s | %s | EPW %s | %d/%d to %d/%d, local standard time. File intervals; no interpolation.",
                        id.city.c_str (), id.source.c_str (), id.sha256.substr (0, 8).c_str (), id.startMonth,
                        id.startDay, id.endMonth, id.endDay);
    if (!weather.days.empty ()) {
        ImGui::TextUnformatted ("Daily global horizontal energy (kWh/m2), file order; grey = incomplete.");
        const float side = std::max (2.0f, std::min (ImGui::GetContentRegionAvail ().x / 32.0f, 14.0f));
        const auto origin = ImGui::GetCursorScreenPos ();
        auto* draw = ImGui::GetWindowDrawList ();
        double peak = 0;
        for (const auto& day : weather.days)
            if (day.globalMissing == 0)
                peak = std::max (peak, day.globalHorizontalWhM2);
        for (size_t i = 0; i < weather.days.size (); ++i) {
            const auto& day = weather.days[i];
            const float f = peak > 0.0 ? float (day.globalHorizontalWhM2 / peak) : 0.0f;
            const ImVec2 pos (origin.x + float (i % 32) * side, origin.y + float (i / 32) * side);
            const ImVec2 end (pos.x + side - 1, pos.y + side - 1);
            draw->AddRectFilled (pos, end,
                                 day.globalMissing
                                     ? IM_COL32 (100, 100, 100, 255)
                                     : ImGui::GetColorU32 (ImVec4 (0.18f + 0.8f * f, 0.14f + 0.54f * f, 0.13f, 1)));
            if (ImGui::IsWindowHovered () && ImGui::IsMouseHoveringRect (pos, end)) {
                ImGui::SetTooltip ("%d/%d: %.2f kWh/m2, %zu missing records", day.month, day.day,
                                   day.globalHorizontalWhM2 / 1000, day.globalMissing);
                if (ImGui::IsMouseClicked (0))
                    climate.timelineDay = int (i);
            }
        }
        ImGui::Dummy (ImVec2 (32 * side, float ((weather.days.size () + 31) / 32) * side));
        ImGui::TextDisabled ("Dark: 0; brightest: %.2f kWh/m2. Click a day for its intervals.", peak / 1000);
        ImGui::SliderInt ("File day (zero-based)", &climate.timelineDay, 0, int (weather.days.size () - 1));
        const auto& day = weather.days[size_t (climate.timelineDay)];
        ImGui::Text ("%d/%d global horizontal irradiance (W/m2), %u records/hour; gaps omitted.", day.month, day.day,
                     id.recordsPerHour);
        const size_t count = 24 * id.recordsPerHour;
        const size_t first = size_t (climate.timelineDay) * count;
        if (count && first + count <= weather.records.size ()) {
            const auto start = ImGui::GetCursorScreenPos ();
            const float w = std::max (1.0f, ImGui::GetContentRegionAvail ().x), h = 70;
            double largest = 1.0;
            using evp::sunstudy::WeatherField;
            for (size_t j = 0; j < count; ++j)
                largest = std::max (largest, weather.records[first + j].Get (WeatherField::GlobalHorizontal));
            for (size_t j = 0; j < count; ++j) {
                const double v = weather.records[first + j].Get (WeatherField::GlobalHorizontal);
                if (std::isfinite (v))
                    draw->AddRectFilled (
                        ImVec2 (start.x + w * float (j) / count, start.y + h * float (1 - v / largest)),
                        ImVec2 (start.x + w * float (j + 1) / count, start.y + h),
                        ImGui::GetColorU32 (ImGuiCol_PlotHistogram));
            }
            ImGui::Dummy (ImVec2 (w, h));
            if (ImGui::IsItemHovered ()) {
                const size_t j = std::min (
                    count - 1, size_t (count * std::clamp ((ImGui::GetMousePos ().x - start.x) / w, 0.0f, 1.0f)));
                const auto& record = weather.records[first + j];
                ImGui::BeginTooltip ();
                ImGui::Text ("EPW hour %d, minute %d", record.hour, record.minute);
                const double t = record.Get (WeatherField::DryBulb);
                if (std::isfinite (t))
                    ImGui::Text ("Air / assumed ground and surrounding surfaces: %.1f C", t);
                else
                    ImGui::TextUnformatted ("Air and assumed surface temperatures unavailable");
                ImGui::EndTooltip ();
            }
            ImGui::TextDisabled ("00:00 to 24:00; scale 0 to %.0f W/m2.", largest);
        }
    }
    ImGui::TextWrapped ("Station wind: direction of origin. Sector length shows hours; colour shows wind speed.");
    constexpr const char* compass[] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
    constexpr ImU32 colours[] = { IM_COL32 (75, 107, 169, 255), IM_COL32 (117, 177, 200, 255),
                                  IM_COL32 (232, 208, 99, 255), IM_COL32 (236, 150, 62, 255),
                                  IM_COL32 (201, 73, 43, 255) };
    const float width = ImGui::GetContentRegionAvail ().x;
    const float font = ImGui::GetFontSize ();
    const float radius = std::clamp (width * .5f - 2.5f * font, 1.f, 10.f * font);
    const float height = 2 * (radius + 2 * font);
    const auto p = ImGui::GetCursorScreenPos ();
    const ImVec2 centre (p.x + width / 2, p.y + height / 2);
    auto* draw = ImGui::GetWindowDrawList ();
    double maxHours = 0;
    for (const auto& bands : climate.windBandHours)
        maxHours = std::max (maxHours, std::accumulate (bands.begin (), bands.end (), 0.0));
    const auto polar = [&] (float angle, float r) {
        return ImVec2 (centre.x + r * std::sin (angle), centre.y - r * std::cos (angle));
    };
    const auto grid = ImGui::GetColorU32 (ImGuiCol_Text, .28f);
    for (int k = 0; k < 16; ++k) {
        constexpr float step = 0.39269908f;
        const float angle = k * step;
        float inner = 0;
        for (size_t b = 0; b < 5 && maxHours > 0; ++b) {
            const float outer = inner + radius * float (climate.windBandHours[k][b] / maxHours);
            if (outer > inner) {
                for (int j = 0; j < 4; ++j) {
                    const float left = angle + step * (-.48f + j * .24f), right = left + step * .24f;
                    if (inner == 0)
                        draw->AddTriangleFilled (centre, polar (left, outer), polar (right, outer), colours[b]);
                    else
                        draw->AddQuadFilled (polar (left, inner), polar (left, outer), polar (right, outer),
                                             polar (right, inner), colours[b]);
                }
            }
            inner = outer;
        }
        draw->AddLine (centre, polar (angle - step / 2, radius), grid);
        if (radius > 7 * font || k % 2 == 0) {
            const auto pos = polar (angle, radius + font);
            const auto size = ImGui::CalcTextSize (compass[k]);
            draw->AddText (ImVec2 (pos.x - size.x / 2, pos.y - size.y / 2), ImGui::GetColorU32 (ImGuiCol_Text),
                           compass[k]);
        }
    }
    for (int i = 1; i <= 4; ++i)
        draw->AddCircle (centre, radius * i / 4, grid, 64);
    ImGui::Dummy (ImVec2 (width, height));
    ImGui::TextUnformatted ("Wind speed (m/s)");
    constexpr const char* labels[] = { "0.5-2", "2-4", "4-6", "6-10", "10+" };
    for (int i = 0; i < 5; ++i) {
        if (i && ImGui::GetItemRectMax ().x + 6 * font < p.x + width)
            ImGui::SameLine ();
        const auto start = ImGui::GetCursorScreenPos ();
        draw->AddRectFilled (start, ImVec2 (start.x + font, start.y + font), colours[i]);
        ImGui::Dummy (ImVec2 (font, font));
        ImGui::SameLine ();
        ImGui::TextUnformatted (labels[i]);
    }
    ImGui::TextWrapped ("Outer circle %.1f h; calm (<0.5 m/s) %.1f h; missing %.1f h.", maxHours, climate.calmHours,
                        climate.windMissingHours);
    ImGui::TreePop ();
}

void DrawClimateFigures (const evp::sunstudy::PlantingClimate& run, std::vector<std::string>& hovered)
{
    if (ImGui::TreeNode ("Layer irradiation and exterior illuminance")) {
        ImGui::Text ("%s, %d | monthly area means | EPW %s", run.station.c_str (), run.year,
                     run.weatherSha256.substr (0, 8).c_str ());
        ImGui::TextWrapped ("Perez sky. Energy uses valid radiation hours; daylight illuminance uses valid daylight "
                            "hours. Missing months are blank.");
        if (ImGui::BeginTable ("##monthlyclimate", 4)) {
            for (const char* title : { "Month", "kWh/m2", "Daylight klx", "Radiation coverage" })
                ImGui::TableSetupColumn (title);
            ImGui::TableHeadersRow ();
            for (size_t m = 0; m < 12; ++m) {
                ImGui::TableNextRow ();
                ImGui::TableNextColumn ();
                ImGui::TextUnformatted (kMonths[m]);
                for (const auto* series : { &run.energyKwh, &run.daylightKlx }) {
                    ImGui::TableNextColumn ();
                    const double v = (*series)[m];
                    if (!std::isfinite (v) || (series == &run.energyKwh && !(run.coverage[m] > 0.0)))
                        continue;
                    double peak = 0.0;
                    for (double value : *series)
                        peak = std::max (peak, value);
                    char label[32];
                    std::snprintf (label, sizeof label, "%.1f", v);
                    ImGui::ProgressBar (peak > 0.0 ? float (v / peak) : 0.0f, ImVec2 (-1, 0), label);
                }
                ImGui::TableNextColumn ();
                if (std::isfinite (run.coverage[m]))
                    ImGui::Text ("%.0f%%", run.coverage[m] * 100.0);
            }
            ImGui::EndTable ();
        }
        ImGui::TreePop ();
    }
    if (ImGui::TreeNode ("Standing-person comfort estimate")) {
        ImGui::Text ("%s, %d | EPW %s", run.station.c_str (), run.year, run.weatherSha256.substr (0, 8).c_str ());
        ImGui::TextWrapped (
            "Standing estimate at the sample position, including on facades; not a person-level measurement. Ground "
            "and obstructions are blackbody surfaces at air temperature. Sky "
            "long-wave is EPW horizontal infrared. Isotropic diffuse sky; unshaded reflecting ground. Standing "
            "projection 0.22, absorptivity 0.70, emissivity 0.97. Missing intervals excluded.");
        ImGui::TextWrapped ("UTCI v0.002, COST 730 bands. Clamps: air -50..50 C, radiant difference -30..70 K, station "
                            "wind at 10 m 0.5..17 m/s, RH 0..100%%, vapour pressure <=5 kPa.");
        if (ImGui::BeginTable ("##thermal", 5)) {
            for (const char* title : { "Month", "MRT C", "UTCI C", "UTCI valid h", "UTCI clamped h" })
                ImGui::TableSetupColumn (title);
            ImGui::TableHeadersRow ();
            for (size_t m = 0; m < 12; ++m) {
                ImGui::TableNextRow ();
                ImGui::TableNextColumn ();
                ImGui::TextUnformatted (kMonths[m]);
                Figure (run.mrtC[m]);
                Figure (run.utciC[m]);
                Figure (run.comfortCoverage[m]);
                Figure (run.clampedHours[m]);
            }
            ImGui::EndTable ();
        }
        constexpr const char* bands[] = { "Extreme cold",     "Very strong cold",   "Strong cold",   "Moderate cold",
                                          "Slight cold",      "No stress (9-26 C)", "Moderate heat", "Strong heat",
                                          "Very strong heat", "Extreme heat" };
        for (size_t b = 0; b < run.stressHours.size (); ++b)
            ImGui::Text ("%s: %.1f h per receptor (area-weighted)", bands[b], run.stressHours[b]);
        ImGui::TreePop ();
    }
    if (run.elements && ImGui::TreeNode ("Per-element monthly figures")) {
        ImGui::TextWrapped ("Area-weighted over the sampled part of each host element; a dash means unavailable.");
        for (const auto& [guid, row] : *run.elements) {
            const bool open = ImGui::TreeNodeEx (guid.c_str (), ImGuiTreeNodeFlags_SpanAvailWidth);
            if (ImGui::IsItemHovered ())
                hovered.assign (1, guid);
            if (!open)
                continue;
            if (ImGui::BeginTable ("##elementclimate", 4)) {
                for (const char* title : { "Month", "kWh/m2", "Lux-hours", "No stress h" })
                    ImGui::TableSetupColumn (title);
                ImGui::TableHeadersRow ();
                for (size_t m = 0; m < 12; ++m) {
                    ImGui::TableNextRow ();
                    ImGui::TableNextColumn ();
                    ImGui::TextUnformatted (kMonths[m]);
                    Figure (row.energyKwh[m]);
                    Figure (row.luxHours[m]);
                    Figure (row.comfortableHours[m]);
                }
                ImGui::EndTable ();
                if (ImGui::IsItemHovered ())
                    hovered.assign (1, guid);
            }
            ImGui::TreePop ();
        }
        ImGui::TreePop ();
    }
}
} // namespace geomsrv::archviz::plantinghud
