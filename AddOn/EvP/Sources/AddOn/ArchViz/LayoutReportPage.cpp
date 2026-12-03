#include "ArchViz/LayoutReportPage.hpp"
#include "ArchViz/WeatherReport.hpp"
#include "ArchViz/SunStudyPreview.hpp"
#include "SunStudy/SunStudyWeather.hpp"
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#undef min
#undef max
#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <sstream>
#pragma comment(lib, "gdiplus.lib")

namespace geomsrv::archviz {
namespace {
using namespace Gdiplus;
struct Drawing {
    Graphics& g;
    FontFamily family { L"Segoe UI" };
    void Text (const std::string& s, float x, float y, float w, float h, float size, bool bold = false,
               bool centre = false)
    {
        if (s.empty ())
            return;
        const int n = MultiByteToWideChar (CP_UTF8, 0, s.c_str (), -1, nullptr, 0);
        std::wstring ws (n, L'\0');
        MultiByteToWideChar (CP_UTF8, 0, s.c_str (), -1, ws.data (), n);
        Font font (&family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        SolidBrush brush (bold ? Color (255, 34, 37, 39) : Color (255, 67, 72, 75));
        StringFormat fmt;
        fmt.SetFormatFlags (StringFormatFlagsNoWrap);
        fmt.SetAlignment (centre ? StringAlignmentCenter : StringAlignmentNear);
        fmt.SetLineAlignment (StringAlignmentCenter);
        g.DrawString (ws.c_str (), -1, &font, RectF (x, y, w, h), &fmt, &brush);
    }
    void Key (float& x, float y, ARGB rgb, const char* name, float width)
    {
        SolidBrush brush { Color (rgb) };
        g.FillRectangle (&brush, x, y + 6, 20.f, 14.f);
        Text (name, x + 27, y, width - 27, 26, 15);
        x += width;
    }
};
// A panel's picture fitted into (ix, iy, iw, ih): its crop at `aspect`, or the
// empty grey of a tile still to come. False on malformed pixels.
bool DrawTile (Graphics& g, const ReportPanel& t, float ix, float iy, float iw, float ih, float aspect)
{
    if (t.rgba.empty ()) {
        SolidBrush empty (Color (255, 243, 244, 244));
        g.FillRectangle (&empty, ix, iy, iw, ih);
        return true;
    }
    if (!t.width || !t.height || t.rgba.size () != size_t (t.width) * t.height * 4)
        return false;
    auto bgra = t.rgba;
    for (size_t k = 0; k < bgra.size (); k += 4)
        std::swap (bgra[k], bgra[k + 2]);
    Bitmap bitmap (t.width, t.height, t.width * 4, PixelFormat32bppARGB, bgra.data ());
    const float sw = (std::min) (float (t.width), t.height * aspect), sh = sw / aspect;
    return g.DrawImage (&bitmap, RectF (ix, iy, iw, ih), (t.width - sw) / 2, (t.height - sh) / 2, sw, sh, UnitPixel) ==
           Ok;
}

std::string Area (double m2)
{
    char text[32];
    std::snprintf (text, sizeof (text), m2 >= 10.0 ? "%.0f" : "%.1f", m2);
    return text;
}

// The planting page (#278): a row of layer views, each named above and its class
// shares below; the area table (layer x class, unavailable, measured); the
// notes; then the screenshot legend strip -- mini plan, north arrow, location,
// period and the class swatches -- pasted under the rule by the caller.
bool DrawPlanting (Graphics& g, Drawing& d, const LayoutReportPage& p, float W, float footer,
                   std::vector<PaperViewportRect>* viewports, float H)
{
    const float m = 54, gap = 18;
    const unsigned cols = unsigned (p.panels.size ());
    d.Text (p.subtitle, m, 96, W - 2 * m, 36, 22);
    const float rowH = 30, tableH = rowH * float (p.areaRows.size () + 1) + 16;
    const float notesH = 24.0f * float (p.notes.size ()) + (p.notes.empty () ? 0 : 8);
    const float top = 190, bottom = footer - tableH - notesH - 24;
    const float cw = (W - 2 * m - (cols - 1) * gap) / cols, maxH = bottom - top - 40;
    if (maxH < 60)
        return false;
    bool ok = true;
    for (unsigned c = 0; c < cols && ok; ++c) {
        const auto& t = p.panels[c];
        const float aspect = p.tileAspect > 0 ? p.tileAspect : t.width && t.height ? float (t.width) / t.height : 1.5f;
        const float x = m + c * (cw + gap);
        const float iw = (std::min) (cw, maxH * aspect), ih = iw / aspect, ix = x + (cw - iw) / 2,
                    iy = top + (maxH - ih) / 2;
        if (viewports)
            viewports->push_back ({ ix / W, iy / H, iw / W, ih / H });
        d.Text (t.date, ix, iy - 38, iw, 34, 22, true);
        ok = DrawTile (g, t, ix, iy, iw, ih, aspect);
        d.Text (t.metric, x, iy + ih + 4, cw, 30, (std::min) (17.f, cw / 16), false, true);
    }
    // The table: the layer column, then one per class, N/A and measured.
    const float tableTop = bottom + 12, nameW = 330;
    const size_t columns = p.classNames.size () + 2;
    const float colW = (W - 2 * m - nameW) / float (columns);
    Pen rule (Color (255, 204, 207, 208), 1);
    d.Text ("Plan area, m²", m, tableTop, nameW, rowH, 17, true);
    for (size_t k = 0; k < columns; ++k) {
        const std::string head = k < p.classNames.size ()    ? p.classNames[k]
                                 : k == p.classNames.size () ? "N/A"
                                                             : "Measured";
        d.Text (head, m + nameW + float (k) * colW, tableTop, colW, rowH, 17, true);
    }
    g.DrawLine (&rule, m, tableTop + rowH, W - m, tableTop + rowH);
    for (size_t r = 0; r < p.areaRows.size (); ++r) {
        const auto& row = p.areaRows[r];
        const float y = tableTop + rowH * float (r + 1) + 4;
        d.Text (row.name, m, y, nameW, rowH, 17);
        for (size_t k = 0; k < columns; ++k) {
            const double value = k < row.classAreas.size ()  ? row.classAreas[k]
                                 : k == p.classNames.size () ? row.unavailable
                                                             : row.measured;
            d.Text (Area (value), m + nameW + float (k) * colW, y, colW, rowH, 17);
        }
    }
    float y = tableTop + tableH;
    for (const std::string& note : p.notes) {
        d.Text (note, m, y, W - 2 * m, 24, 15);
        y += 24;
    }
    return ok;
}

// Polar charts use station north at the top. Sky values arrive in the weather
// frame's patch order; the project rotation only applies to the 3D overlay.
void DrawWeatherFigures (Drawing& d, const WeatherPageFigures& f, float x, float top, float width, float height)
{
    const float row = height, radius = (std::min) ((row - 84.f) * .5f, width * .30f);
    const float cx = x + width * .5f, cy = top + (row - 24.f) * .5f;
    constexpr ARGB speeds[] = { 0xff440154, 0xff3b528b, 0xff21918c, 0xff5ec962, 0xfffde725 };
    double windMax = 0;
    for (const auto& bands : f.wind)
        windMax = (std::max) (windMax, std::accumulate (bands.begin (), bands.end (), 0.));
    const auto pie = [&] (float y, float r, float angle, float sweep, ARGB colour) {
        SolidBrush brush (colour);
        d.g.FillPie (&brush, cx - r, y - r, 2 * r, 2 * r, angle, sweep);
    };
    d.Text ("Wind rose  |  N up", x, top, width, 24, 16, true, true);
    for (size_t s = 0; s < f.wind.size () && windMax > 0; ++s) {
        const auto& bands = f.wind[s];
        double sum = std::accumulate (bands.begin (), bands.end (), 0.);
        for (int b = 4; b >= 0; --b) {
            if (bands[b] > 0)
                pie (cy, radius * float (sum / windMax), float (s) * 22.5f - 100.5f, 21.f, speeds[b]);
            sum -= bands[b];
        }
    }
    char label[128];
    std::snprintf (label, sizeof label, "Peak %.0f h / Calm %.0f h", windMax, f.calmHours);
    d.Text (label, x, top + row - 54, width, 20, 13, false, true);
    constexpr const char* bins[] = { "0.5-2", "2-4", "4-6", "6-10", "10+" };
    for (int b = 0; b < 5; ++b) {
        SolidBrush brush (speeds[b]);
        const float bx = x + b * width / 5;
        d.g.FillRectangle (&brush, bx + 2, top + row - 32, width / 5 - 4, 5.f);
        d.Text (bins[b], bx, top + row - 27, width / 5, 17, 11, false, true);
    }
    d.Text ("m/s", x, top + row - 11, width, 13, 10, false, true);
    auto shift = d.g.Save ();
    d.g.TranslateTransform (width + 8, 0);
    d.Text ("Diffuse sky  |  N up", x, top, width, 24, 16, true, true);
    if (f.sky && f.sky->size () == 145) {
        const auto ramp = SunStudyRampStops ("viridis");
        const double peak = *std::max_element (f.sky->begin (), f.sky->end ());
        constexpr int sectors[] = { 30, 30, 24, 24, 18, 12, 6, 1 };
        size_t patch = 0;
        for (int ring = 0; ring < 8; ++ring) {
            const float step = 360.f / sectors[ring];
            for (int s = 0; s < sectors[ring]; ++s, ++patch) {
                const double fraction = peak > 0 ? (*f.sky)[patch] / peak : 0.;
                const auto rgb = SunStudyRampColour (ramp, float (.5 + 9 * fraction));
                pie (cy, radius * (90 - 12 * ring) / 90.f, (s - .5f) * step - 90, step, 0xff000000 | (rgb >> 8));
            }
        }
        std::snprintf (label, sizeof label, "Viridis: 0 to %.2f kWh/m2/sr", peak / 1000.);
        d.Text (label, x, top + row - 46, width, 24, 13, false, true);
    }
    else
        d.Text ("No valid sky exposure", x, cy, width, 24, 13, false, true);
    d.g.Restore (shift);
}

void MonthlyEnergy (Drawing& d, const WeatherPageFigures& f, float x, float top, float width, float height)
{
    char label[32];
    d.Text ("Receiver irradiation  |  kWh/m² per month", x, top, width, 26, 16, true, true);
    double peak = 0;
    for (size_t m = 0; m < 12; ++m)
        if (f.coverage[m] > 0)
            peak = (std::max) (peak, f.energy[m]);
    const float bottom = top + height - 29, bar = width / 12;
    SolidBrush fill (Color (255, 33, 145, 140));
    constexpr const char* months[] = { "J", "F", "M", "A", "M", "J", "J", "A", "S", "O", "N", "D" };
    for (size_t m = 0; m < 12; ++m) {
        const float left = x + m * bar;
        d.Text (months[m], left, bottom, bar, 23, 16, false, true);
        if (!(f.coverage[m] > 0) || !std::isfinite (f.energy[m])) {
            d.Text ("-", left, bottom - 24, bar, 24, 16, false, true);
            continue;
        }
        const float h = peak > 0 ? (height - 82) * float (f.energy[m] / peak) : 0;
        d.g.FillRectangle (&fill, left + 2, bottom - h, bar - 4, h);
        std::snprintf (label, sizeof label, "%.0f", f.energy[m]);
        d.Text (label, left, bottom - h - 22, bar, 22, 14, false, true);
    }
}
using namespace evp::sunstudy;
constexpr const char* months[] { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
std::string Number (double v, const char* unit = "")
{
    if (!std::isfinite (v))
        return "—";
    char text[64];
    std::snprintf (text, sizeof text, "%.1f%s", v, unit);
    return text;
}
template <class Values> double Mean (const Values& v)
{
    double sum = 0;
    size_t n = 0;
    for (double a : v)
        if (std::isfinite (a)) {
            sum += a;
            ++n;
        }
    return n ? sum / n : std::nan ("");
}
void Heading (Drawing& d, float x, float y, float w, const std::string& text)
{
    SolidBrush fill (Color (255, 224, 241, 235));
    d.g.FillRectangle (&fill, x, y, w, 23.f);
    d.Text (text, x + 7, y, w - 12, 23, 15, true);
}
using Lines = std::vector<std::pair<std::string, std::string>>;
void Card (Drawing& d, float x, float y, const char* title, const Lines& rows)
{
    Heading (d, x, y, 240, title);
    y += 25;
    for (const auto& [key, value] : rows) {
        d.Text (key, x + 4, y, 116, 17, 13);
        d.Text (value, x + 119, y, 119, 17, 13, true);
        y += 18;
    }
}
ARGB PaperColour (double fraction)
{
    static const auto colours = [] {
        std::array<ARGB, 256> out {};
        const auto ramp = SunStudyRampStops ("viridis");
        for (size_t i = 0; i < 256; ++i)
            out[i] = 0xff000000 | (SunStudyRampColour (ramp, float (.5 + 9. * i / 255)) >> 8);
        return out;
    }();
    return colours[size_t (std::clamp (fraction, 0., 1.) * 255)];
}
void MapRow (Drawing& d, const ClimatePaperData& data, const std::vector<rust::Monthly>* values, const char* title,
             float x, float y, bool svf = false)
{
    const float w = svf ? 237.f : 790.f;
    Heading (d, x, y, w, title);
    if (data.pixels.size () != data.width * data.height || (!svf && !values)) {
        d.Text ("No measured geometry", x, y + 34, w, 26, 14);
        return;
    }
    double peak = svf ? 1. : 0;
    if (values)
        for (const auto& row : *values)
            for (double v : row)
                if (std::isfinite (v))
                    peak = std::max (peak, v);
    const auto draw = [&] (int month, float left, float top, float width, float height) {
        const int sw = month < 0 ? data.width : 80, sh = month < 0 ? data.height : 46;
        std::vector<ARGB> image (sw * sh);
        for (int j = 0; j < sh; ++j)
            for (int i = 0; i < sw; ++i) {
                const int s = data.pixels[(j * data.height / sh) * data.width + i * data.width / sw];
                ARGB colour = s == -1 ? 0xfff4f7f5 : 0xffc7cfcc;
                double v = std::nan ("");
                if (s >= 0 && svf && size_t (s) < data.skyView.size ())
                    v = data.skyView[s];
                if (s >= 0 && values && size_t (s) < values->size ())
                    v = month < 0 ? Mean ((*values)[s]) : (*values)[s][month];
                if (std::isfinite (v))
                    colour = PaperColour (peak > 0 ? v / peak : 0);
                image[j * sw + i] = colour;
            }
        Bitmap bitmap (sw, sh, sw * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE*> (image.data ()));
        d.g.DrawImage (&bitmap, RectF (left, top, width, height));
    };
    draw (-1, x + 4, y + 29, 218, 126);
    for (int i = 0; i < 64; ++i) {
        SolidBrush brush (PaperColour (i / 63.));
        d.g.FillRectangle (&brush, x + 6 + i * 3.25f, y + 160, 3.5f, 6.f);
    }
    d.Text ("0", x + 5, y + 167, 45, 17, 12);
    d.Text (Number (peak), x + 158, y + 167, 67, 17, 12, false, true);
    if (svf)
        return;
    for (int m = 0; m < 12; ++m) {
        float left = x + 235 + (m % 6) * 92, top = y + 24 + (m / 6) * 78;
        d.Text (months[m], left, top, 89, 17, 13, true, true);
        draw (m, left, top + 18, 89, 52);
    }
}
void MonthlyClimate (Drawing& d, const WeatherData& file, float x, float y, float w, float h, bool radiation)
{
    Heading (d, x, y, w, radiation ? "Global irradiation & air temperature" : "Precipitation & air temperature");
    const float bottom = y + h - 24, chartH = h - 78;
    double peak = 0, tmin = INFINITY, tmax = -INFINITY;
    for (const auto& m : file.months)
        if (m.records) {
            peak = std::max (peak, radiation ? m.globalHorizontalKwhM2 : m.precipitationMm);
            if (std::isfinite (m.minDryBulbC))
                tmin = std::min (tmin, m.minDryBulbC);
            if (std::isfinite (m.meanDryBulbC))
                tmax = std::max (tmax, m.meanDryBulbC);
        }
    const float col = w / 12;
    SolidBrush bars (Color (255, 110, 197, 158));
    Pen line (Color (255, 33, 102, 121), 2), minimum (Color (255, 117, 166, 45), 2);
    for (int i = 0; i < 12; ++i) {
        const auto& m = file.months[i];
        const float left = x + col * i;
        d.Text (months[i], left, bottom, col, 15, 10, false, true);
        if (!m.records)
            continue;
        const double v = radiation ? m.globalHorizontalKwhM2 : m.precipitationMm;
        if (std::isfinite (v) && peak > 0)
            d.g.FillRectangle (&bars, left + 3, bottom - float (v / peak) * chartH, col - 6, float (v / peak) * chartH);
        if (!i || !file.months[i - 1].records)
            continue;
        for (bool low : { false, true }) {
            const double a = low ? file.months[i - 1].minDryBulbC : file.months[i - 1].meanDryBulbC;
            const double b = low ? m.minDryBulbC : m.meanDryBulbC;
            if (std::isfinite (a) && std::isfinite (b))
                d.g.DrawLine (low ? &minimum : &line, left - col * .5f,
                              bottom - float ((a - tmin) / std::max (1., tmax - tmin)) * chartH, left + col * .5f,
                              bottom - float ((b - tmin) / std::max (1., tmax - tmin)) * chartH);
        }
    }
    d.Text ("Bars: 0–" + Number (peak, radiation ? " kWh/m²" : " mm") + "   Mean / min: " + Number (tmin) + "–" +
                Number (tmax, " °C"),
            x, y + 24, w, 23, 12, false, true);
}
void DailyGrids (Drawing& d, const WeatherData& file, const ClimatePaperData& data, float x, float y)
{
    Heading (d, x, y, 790, "Daily weather & outdoor comfort   |   Jan–Dec, day 1–31");
    std::array<std::array<double, 372>, 4> values {}, weights {};
    for (const auto& r : file.records) {
        const size_t day = (r.month - 1) * 31 + r.day - 1;
        int k = 0;
        for (auto field : { WeatherField::DryBulb, WeatherField::GlobalHorizontal, WeatherField::PrecipitationDepth }) {
            const double v = r.Get (field);
            if (std::isfinite (v)) {
                values[k][day] += v;
                weights[k][day]++;
            }
            ++k;
        }
    }
    for (size_t day = 0; day < 372; ++day) {
        for (int k = 0; k < 3; ++k)
            if (!weights[k][day])
                values[k][day] = std::nan ("");
        if (weights[0][day])
            values[0][day] /= weights[0][day];
        values[1][day] *= file.IntervalHours () / 1000.;
        values[3][day] = data.dailyUtci[day];
    }
    const char* names[] = { "Air temperature / °C", "Global irradiation / kWh/m²", "Precipitation / mm",
                            "Outdoor UTCI / °C" };
    for (int k = 0; k < 4; ++k) {
        double lo = INFINITY, hi = -INFINITY;
        for (double v : values[k])
            if (std::isfinite (v)) {
                lo = std::min (lo, v);
                hi = std::max (hi, v);
            }
        float left = x + 197 * k;
        d.Text (names[k], left, y + 26, 194, 20, 13, true, true);
        for (int m = 0; m < 12; ++m) {
            d.Text (months[m], left, y + 48 + m * 10, 28, 10, 9);
            for (int j = 0; j < 31; ++j) {
                double v = values[k][m * 31 + j];
                SolidBrush b (std::isfinite (v) ? PaperColour (hi > lo ? (v - lo) / (hi - lo) : .5) : 0xffe6e9e7);
                d.g.FillRectangle (&b, left + 28 + j * 5.2f, y + 48 + m * 10, 5.f, 9.f);
            }
        }
        d.Text (Number (lo) + " – " + Number (hi), left, y + 171, 194, 20, 13, false, true);
    }
}
bool ClimateSheet (Drawing& d, const LayoutReportPage& p, float W, float H, std::vector<PaperViewportRect>* tiles)
{
    const auto& f = *p.weather;
    d.Text ("ENVIRONMENTAL ANALYSIS REPORT    /    EPW", 25, 12, 1000, 24, 16, true);
    d.Text ("EPW climate analysis", 25, 37, 1100, 54, 42, true);
    d.Text (f.station + "   |   " + std::to_string (f.year) + "   |   " + f.filename, 27, 93, 1545, 30, 19);
    constexpr float left = 25, right = 783;
    const auto* run = f.result.get ();
    const auto* data = run ? run->paper.get () : nullptr;
    if (f.file && data) {
        const auto& file = *f.file;
        const auto& id = file.identity;
        double area = std::accumulate (data->areas.begin (), data->areas.end (), 0.);
        const double valid = std::accumulate (data->validHours.begin (), data->validHours.end (), 0.);
        const double missing = std::accumulate (data->missingHours.begin (), data->missingHours.end (), 0.);
        const double clamped = std::accumulate (run->clampedHours.begin (), run->clampedHours.end (), 0.);
        Card (d, left, 133, "Weather station & file",
              { { "WMO", id.wmo },
                { "Source", id.source },
                { "Elevation", Number (id.elevationM, " m") },
                { "Interval", Number (file.IntervalHours () * 60, " min") },
                { "Records", std::to_string (file.records.size ()) },
                { "Standard time", "UTC " + Number (id.timeZoneHours) } });
        Card (d, left + 247, 133, "Analysed surfaces",
              { { "Elements", std::to_string (run->elements ? run->elements->size () : 0) },
                { "Samples", std::to_string (run->samples) },
                { "Measured area", Number (area, " m²") },
                { "Near horizontal", Number (data->horizontalArea, " m²") },
                { "Other surfaces", Number (area - data->horizontalArea, " m²") },
                { "N/E/S/W (%)", Number (100 * data->orientationArea[0] / area) + "/" +
                                     Number (100 * data->orientationArea[1] / area) + "/" +
                                     Number (100 * data->orientationArea[2] / area) + "/" +
                                     Number (100 * data->orientationArea[3] / area) } });
        const auto distribution = [&] (const auto& samples, double threshold) {
            std::vector<std::pair<double, double>> ranked;
            double areaWithValue = 0, above = 0, median = std::nan ("");
            if (samples)
                for (size_t s = 0; s < std::min (samples->size (), data->areas.size ()); ++s) {
                    const double value = Mean ((*samples)[s]), a = data->areas[s];
                    if (!std::isfinite (value) || a <= 0)
                        continue;
                    ranked.emplace_back (value, a);
                    areaWithValue += a;
                    if (value >= threshold)
                        above += a;
                }
            std::sort (ranked.begin (), ranked.end ());
            double cumulative = 0;
            for (const auto& [value, a] : ranked) {
                cumulative += a;
                if (cumulative >= areaWithValue * .5) {
                    median = value;
                    break;
                }
            }
            return std::pair { median, areaWithValue > 0 ? 100 * above / areaWithValue : std::nan ("") };
        };
        const auto dli = distribution (run->sampleDli, 10);
        Card (d, left + 494, 133, "DLI & daylight",
              { { "DLI mean / median", Number (Mean (run->dli)) + " / " + Number (dli.first) },
                { "DLI ≥ 10", Number (dli.second, "% area") },
                { "Mean daylight", Number (Mean (run->daylightKlx), " klx") },
                { "Daylight ≥ 10 klx", Number (distribution (run->sampleDaylightKlx, 10).second, "% area") },
                { "Daylight ≥ 20 klx", Number (distribution (run->sampleDaylightKlx, 20).second, "% area") },
                { "≥ " + Number (run->luxThreshold / 1000, " klx"), Number (Mean (run->hoursAboveDay), " h/day") } });
        double lo = INFINITY, hi = -INFINITY;
        std::array<double, 3> bins {};
        for (size_t i = 0; i < data->skyView.size (); ++i)
            if (std::isfinite (data->skyView[i])) {
                const double v = data->skyView[i];
                lo = std::min (lo, v);
                hi = std::max (hi, v);
                bins[v < .5 ? 0 : v < .75 ? 1 : 2] += data->areas[i];
            }
        const double measured = bins[0] + bins[1] + bins[2];
        Card (d, left, 281, "Sky diffuse & sky view",
              { { "Diffuse share", Number (data->diffuseFraction * 100, "%") },
                { "Mean sky view", Number (run->skyView) },
                { "Range", Number (lo) + " – " + Number (hi) },
                { "SVF ≥ 0.75", Number (100 * bins[2] / measured, "%") },
                { "0.50–0.75", Number (100 * bins[1] / measured, "%") },
                { "SVF < 0.50", Number (100 * bins[0] / measured, "%") } });
        Card (
            d, left + 247, 281, "Outdoor comfort / UTCI",
            { { "Mean monthly", Number (Mean (run->utciC), " °C") },
              { "Radiant temp.", Number (Mean (run->mrtC), " °C") },
              { "No stress", Number (run->stressHours[5], " h") },
              { "Moderate heat", Number (run->stressHours[6], " h") },
              { "Strong or hotter", Number (run->stressHours[7] + run->stressHours[8] + run->stressHours[9], " h") } });
        Card (d, left + 494, 281, "Weather coverage & quality",
              { { "Radiation valid", Number (valid, " h") },
                { "Radiation missing", Number (missing, " h") },
                { "Coverage", Number (valid * 100 / (valid + missing), "%") },
                { "UTCI clamped", Number (clamped, " h") },
                { "Solar closure", Number (run->closureAnnual * 100, "%") },
                { "Illuminance gaps", Number (run->luxUnavailableHours, " h") } });
        MapRow (d, *data, run->sampleDli.get (), "DLI   /   mol/m²/day     •     mean of valid months and monthly maps",
                right, 134);
        MapRow (d, *data, run->sampleDaylightKlx.get (), "Exterior daylight   /   klx     •     daylight-hour mean",
                right, 326);
        MapRow (d, *data, &data->energy, "Receiver irradiation   /   kWh/m²/month     •     valid radiation hours",
                right, 518);
        MapRow (d, *data, nullptr, "Geometric sky view  /  0–1", left + 494, 466, true);
        MonthlyClimate (d, file, left, 708, 363, 175, false);
        MonthlyClimate (d, file, left + 372, 708, 362, 175, true);
        DailyGrids (d, file, *data, right, 714);
    }
    Heading (d, left, 435, 734, "Climate & solar diagrams");
    DrawWeatherFigures (d, f, left, 466, 237, 204);
    MonthlyEnergy (d, f, left, 890, 734, 200);
    Heading (d, right, 923, 790, "Seasonal geometry   /   measured sun and shadow, local time");
    for (size_t i = 0; i < p.panels.size (); ++i) {
        const float x = right + 132 * i;
        const auto& t = p.panels[i];
        d.Text (t.date + " / " + (i % 2 ? "15:00" : "09:00"), x, 951, 129, 21, 13, true, true);
        const float w = 126, h = std::min (88.f, w / (p.tileAspect > 0 ? p.tileAspect : 1.5f));
        if (tiles)
            tiles->push_back ({ x / W, 977 / H, w / W, h / H });
        if (!DrawTile (d.g, t, x, 977, w, h, w / h))
            return false;
        d.Text (t.metric, x, 1067, 128, 26, 11, false, true);
    }
    return true;
}
} // namespace
void StoreReportTile (ReportPanel& p, std::vector<uint8_t>& source)
{
    // Retain at most a page column of source detail across seasonal reruns.
    const unsigned n = (std::max) (p.width, p.height);
    if (n <= 1280) {
        p.rgba.swap (source);
        return;
    }
    const unsigned w = (std::max) (1u, 1280 * p.width / n), h = (std::max) (1u, 1280 * p.height / n);
    p.rgba.resize (size_t (w) * h * 4);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            const unsigned a = x * p.width / w, b = (x + 1) * p.width / w, c = y * p.height / h,
                           d = (y + 1) * p.height / h;
            unsigned sums[4] = {};
            for (unsigned j = c; j < d; ++j)
                for (unsigned i = a; i < b; ++i)
                    for (int k = 0; k < 4; ++k)
                        sums[k] += source[(size_t (j) * p.width + i) * 4 + k];
            for (int k = 0; k < 4; ++k)
                p.rgba[(size_t (y) * w + x) * 4 + k] = uint8_t (sums[k] / ((b - a) * (d - c)));
        }
    p.width = w;
    p.height = h;
}
std::filesystem::path WriteWeatherReport (const evp::sunstudy::PlantingClimate& run, const std::filesystem::path& root)
{
    namespace fs = std::filesystem;
    if (root.empty ())
        throw std::runtime_error ("Export folder is unavailable");
    fs::create_directories (root);
    const auto name = "EPW-" + std::to_string (run.year) + "-" + run.weatherSha256.substr (0, 8) + "-" +
                      std::to_string (std::chrono::system_clock::now ().time_since_epoch ().count ());
    const auto temp = root / (name + ".partial");
    if (!fs::create_directory (temp))
        throw std::runtime_error ("Could not reserve the weather report directory");
    try {
        std::ofstream csv;
        csv.exceptions (std::ios::failbit | std::ios::badbit);
        csv.open (temp / "Monthly climate.csv", std::ios::binary);
        csv.imbue (std::locale::classic ());
        csv << "\xEF\xBB\xBF"
               "Study,Station,Weather SHA256,Year,Month,Irradiation (kWh/m2),Daylight (klx),DLI (mol/m2/day),Radiation "
               "coverage (%),MRT (C),UTCI (C),UTCI valid hours\r\n";
        const auto quote = [] (const std::string& value) {
            std::string text = "\"";
            for (char c : value) {
                if (c == '"')
                    text += '"';
                text += c;
            }
            return text + '"';
        };
        const char* months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        double peak = 0;
        for (size_t m = 0; m < 12; ++m) {
            const double energy = run.coverage[m] > 0 ? run.energyKwh[m] : std::nan ("");
            peak = (std::max) (peak, energy);
            csv << quote (run.studyId) << ',' << quote (run.station) << ',' << run.weatherSha256 << ',' << run.year
                << ',' << months[m];
            for (double value : { energy, run.daylightKlx[m], run.coverage[m] > 0 ? run.dli[m] : std::nan (""),
                                  100 * run.coverage[m], run.mrtC[m], run.utciC[m], run.comfortCoverage[m] }) {
                csv << ',';
                if (std::isfinite (value))
                    csv << std::fixed << std::setprecision (3) << value;
            }
            csv << "\r\n";
        }
        csv.close ();
        GdiplusStartupInput init;
        ULONG_PTR token = 0;
        if (GdiplusStartup (&token, &init, nullptr) != Ok)
            throw std::runtime_error ("Could not start weather report renderer");
        struct Shutdown {
            ULONG_PTR token;
            ~Shutdown ()
            {
                GdiplusShutdown (token);
            }
        } shutdown { token };
        Bitmap image (1100, 630, PixelFormat32bppARGB);
        {
            Graphics g (&image);
            g.Clear (Color (255, 249, 250, 247));
            g.SetTextRenderingHint (TextRenderingHintAntiAliasGridFit);
            Drawing d { g };
            d.Text ("EPW  /  Monthly irradiation", 54, 28, 990, 58, 38, true);
            d.Text (run.station + "  |  " + std::to_string (run.year) + "  |  " + run.studyId, 54, 90, 990, 38, 22);
            d.Text ("Area-weighted solar energy on measured geometry (kWh/m2)", 54, 146, 990, 32, 18);
            SolidBrush bar (Color (255, 203, 141, 54));
            for (int m = 0; m < 12; ++m) {
                const float x = 54.f + m * 82.f;
                const bool valid = run.coverage[m] > 0 && std::isfinite (run.energyKwh[m]);
                const float height = valid && peak > 0 ? float (265 * run.energyKwh[m] / peak) : 0;
                g.FillRectangle (&bar, x + 10, 490.f - height, 54.f, height);
                char value[32] = "--";
                if (valid)
                    std::snprintf (value, sizeof value, "%.1f", run.energyKwh[m]);
                d.Text (value, x, 455 - height, 74, 32, 17, false, true);
                d.Text (months[m], x, 500, 74, 32, 18, true, true);
            }
            d.Text ("Direct + diffuse + ground-reflected energy.  -- = unavailable.  See CSV for coverage and comfort.",
                    54, 559, 990, 36, 17);
        }
        const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e } };
        if (image.Save ((temp / "Monthly irradiation.png").c_str (), &png, nullptr) != Ok)
            throw std::runtime_error ("Could not save monthly irradiation PNG");
        fs::rename (temp, root / name);
    }
    catch (...) {
        std::error_code ignored;
        fs::remove_all (temp, ignored);
        throw;
    }
    return root / name;
}

bool ComposeReportPage (const LayoutReportPage& p, std::vector<uint8_t>& rgba,
                        std::vector<PaperViewportRect>* viewports)
{
    using namespace Gdiplus;
    const bool matrix = UsesClockViews (p.type);
    const bool weather = p.type == ReportTemplate::Weather;
    if (weather && (!p.weather || p.clocks.size () != 2))
        return false;
    const bool planting = p.type == ReportTemplate::Planting;
    const unsigned cols = planting ? unsigned (p.panels.size ())
                          : matrix ? unsigned (p.clocks.size ())
                                   : 3,
                   rows = matrix ? 3 : 1;
    if (!cols || cols > (planting ? unsigned (kPlantingMaxTiles) : 9u) || p.panels.size () != size_t (cols) * rows)
        return false;
    GdiplusStartupInput init;
    ULONG_PTR token = 0;
    if (GdiplusStartup (&token, &init, nullptr) != Ok)
        return false;
    const auto page = ReportPageFormat (weather ? 0 : p.format);
    rgba.assign (size_t (page.width) * page.height * 4, 255);
    bool ok = true;
    if (viewports)
        viewports->clear ();
    {
        Bitmap paper (page.width, page.height, page.width * 4, PixelFormat32bppARGB, rgba.data ());
        Graphics g (&paper);
        g.SetPageUnit (UnitPixel);
        g.SetInterpolationMode (InterpolationModeHighQualityBicubic);
        g.SetTextRenderingHint (TextRenderingHintAntiAliasGridFit);
        const float scale = float (page.width) / 1600, H = page.height / scale, W = 1600;
        g.ScaleTransform (scale, scale);
        Drawing d { g };
        const float m = 54, gap = 12, left = m + (matrix ? 30 : 0), charts = weather ? 490.f : 0.f,
                    cw = (W - m - left - charts - (cols - 1) * gap) / cols;
        if (!weather)
            d.Text (ReportTitle (p.type), m, 32, 1100, 64, 42, true);
        if (weather)
            ok = ClimateSheet (d, p, W, H, viewports);
        else if (planting) {
            const float footer = H - (p.legendHeight ? p.legendHeight / scale + 12 : 85);
            ok = DrawPlanting (g, d, p, W, footer, viewports, H);
            Pen rule (Color (255, 204, 207, 208), 1);
            g.DrawLine (&rule, m, footer, W - m, footer);
            if (!p.legendHeight)
                d.Text (p.site, m, footer + 5, 710, 55, 17);
        }
        else {
            d.Text (matrix ? "Measured receiver area in shade at each local time"
                    : p.type == ReportTemplate::Patterns
                        ? "Distribution of measured shadows before and after solar noon"
                        : "Hours of direct sunlight on measured receivers",
                    m, 96, 1300, 36, 22);
            if (p.type == ReportTemplate::Access && !p.subtitle.empty ())
                d.Text (p.subtitle, m, 132, 1492, 34, 20, true);
            const float header = matrix ? 178 : 220, footer = H - (p.legendHeight ? p.legendHeight / scale + 12 : 85);
            const float rowH = (footer - header - 25) / rows;
            for (unsigned i = 0; i < p.panels.size (); ++i) {
                const auto& t = p.panels[i];
                const unsigned c = i % cols, r = i / cols;
                const float x = left + c * (cw + gap), y = header + r * rowH, maxH = rowH - 48;
                // Fit the whole crop, then anchor labels to the fitted picture edges.
                const float aspect = p.tileAspect > 0      ? p.tileAspect
                                     : t.width && t.height ? float (t.width) / t.height
                                                           : 1.5f;
                const float iw = (std::min) (cw, maxH * aspect), ih = iw / aspect, ix = x + (cw - iw) / 2,
                            iy = y + (maxH - ih) / 2;
                if (viewports)
                    viewports->push_back ({ ix / W, iy / H, iw / W, ih / H });
                if (matrix && !r) {
                    char clock[16];
                    std::snprintf (clock, sizeof (clock), "%02d:%02d", p.clocks[c] / 60, p.clocks[c] % 60);
                    d.Text (clock, x, iy - 36, cw, 34, 25, true, true);
                }
                if (matrix && !c) {
                    auto save = g.Save ();
                    g.TranslateTransform (ix - 8, iy + ih * .5f);
                    g.RotateTransform (-90);
                    d.Text (t.date + "  |  " + t.season, -ih * .5f, -24, ih, 24, 18, true, true);
                    g.Restore (save);
                }
                if (!matrix) {
                    d.Text (t.date + "  |  " + t.season, ix, iy - 64, iw, 32, 23, true);
                    d.Text (t.window, ix, iy - 33, iw, 28, 17);
                }
                if (!DrawTile (g, t, ix, iy, iw, ih, aspect)) {
                    ok = false;
                    break;
                }
                d.Text (t.metric, x, iy + ih + 2, cw, 32, (std::min) (18.f, cw / 14), false, true);
            }
            Pen rule (Color (255, 204, 207, 208), 1);
            g.DrawLine (&rule, m, footer, W - m, footer);
            if (!p.legendHeight) {
                d.Text (p.site, m, footer + 5, 710, 55, 17);
                float k = 800;
                if (p.pending) {
                }
                else if (matrix) {
                    d.Key (k, footer + 18, 0xffeeeeee, "Sunlit", 150);
                    d.Key (k, footer + 18, 0xff545454, "Shaded", 150);
                }
                else if (p.type == ReportTemplate::Patterns) {
                    d.Key (k, footer + 18, 0xffeeeeee, "Neither", 145);
                    d.Key (k, footer + 18, 0xff796ab1, "Morning", 155);
                    d.Key (k, footer + 18, 0xffdf9792, "Evening", 155);
                    d.Key (k, footer + 18, 0xffac819e, "Both", 130);
                }
                else {
                    d.Text ("Direct sun (hours)", k, footer + 10, 190, 32, 16, true);
                    k += 178;
                    LinearGradientBrush ramp (PointF (k, 0), PointF (k + 310, 0), Color (255, 107, 55, 26),
                                              Color (255, 255, 224, 138));
                    g.FillRectangle (&ramp, k, footer + 16, 310.f, 13.f);
                    d.Text ("0 h", k, footer + 30, 100, 25, 15);
                    d.Text ("9 h+", k + 273, footer + 30, 80, 25, 15);
                }
            }
        }
        g.Flush (FlushIntentionSync);
    }
    GdiplusShutdown (token);
    for (size_t i = 0; i < rgba.size (); i += 4)
        std::swap (rgba[i], rgba[i + 2]);
    if (p.legendHeight) {
        if (p.legend.size () != size_t (page.width) * p.legendHeight * 4 || p.legend.size () > rgba.size ())
            return false;
        std::copy (p.legend.begin (), p.legend.end (), rgba.end () - p.legend.size ());
    }
    return ok;
}
} // namespace geomsrv::archviz
