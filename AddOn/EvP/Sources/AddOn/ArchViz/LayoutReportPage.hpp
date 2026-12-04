#pragma once

#include <cstdint>
#include <array>
#include <memory>
#include <string>
#include <vector>
namespace evp::sunstudy {
struct WeatherData;
struct PlantingClimate;
} // namespace evp::sunstudy

namespace geomsrv::archviz {
// Planting (#278) is its own page: the Planting tab's kept layers, never the
// three seasonal days the sun pages trace, so "Capture all 3" leaves it out.
enum class ReportTemplate { Analysis, Patterns, Access, Planting, Weather };
inline bool UsesClockViews (ReportTemplate type)
{
    return type == ReportTemplate::Analysis;
}
struct WeatherPageFigures {
    std::string station;
    int year = 0;
    std::array<std::array<double, 5>, 16> wind;
    std::array<double, 12> energy, coverage;
    std::shared_ptr<const std::vector<double>> sky;
    double calmHours = 0, missingWindHours = 0;
    std::shared_ptr<const evp::sunstudy::WeatherData> file;
    std::shared_ptr<const evp::sunstudy::PlantingClimate> result;
    std::string filename;
    std::shared_ptr<const std::vector<int>> mapPixels;
};
constexpr int kSunReportPages = 3;
constexpr int kReportPages = 5;
constexpr size_t kPlantingMaxTiles = 4;
struct ReportFormat {
    unsigned width, height;
};
inline ReportFormat ReportPageFormat (int preset)
{
    constexpr ReportFormat pages[] = { { 1754, 1240 }, { 1240, 1754 }, { 2480, 1754 }, { 1754, 2480 } };
    return pages[preset >= 0 && preset < 4 ? preset : 0]; // ISO paper at 150 dpi
}
inline const char* ReportTitle (ReportTemplate t)
{
    return t == ReportTemplate::Analysis   ? "Shadow Analysis"
           : t == ReportTemplate::Weather  ? "Sun study + EPW"
           : t == ReportTemplate::Patterns ? "Shadow Patterns"
           : t == ReportTemplate::Planting ? "Planting Suitability"
                                           : "Sunlight Access";
}
struct ReportPanel {
    std::string date, season, window, metric;
    unsigned width = 0, height = 0;
    std::vector<uint8_t> rgba;
};
// One row of the planting page's area table: a layer's plan m2 per class,
// unavailable and measured.
struct ReportAreaRow {
    std::string name;
    std::vector<double> classAreas;
    double unavailable = 0.0, measured = 0.0;
};
struct LayoutReportPage {
    std::shared_ptr<const WeatherPageFigures> weather;
    ReportTemplate type = ReportTemplate::Analysis;
    int format = 0;
    std::string site;
    std::vector<int> clocks;
    std::vector<ReportPanel> panels;
    float tileAspect = 0;
    unsigned legendHeight = 0;
    bool pending = false;
    std::vector<uint8_t> legend;
    // Planting (#278): the subtitle, the class columns, one area row per tile
    // and the notes above the legend strip. Panels: `date` is the layer's
    // name, `metric` its class shares.
    std::string subtitle;
    std::vector<std::string> classNames;
    std::vector<ReportAreaRow> areaRows;
    std::vector<std::string> notes;
};
// Called by both the viewer and RenderBench. Source pixels are the settled scene
// readbacks; the physical page never changes the camera or measurement domain.
struct PaperViewportRect {
    float x, y, w, h;
}; // normalized paper coordinates
bool ComposeReportPage (const LayoutReportPage& page, std::vector<uint8_t>& rgba,
                        std::vector<PaperViewportRect>* viewports = nullptr);
void StoreReportTile (ReportPanel& panel, std::vector<uint8_t>& source);
} // namespace geomsrv::archviz
