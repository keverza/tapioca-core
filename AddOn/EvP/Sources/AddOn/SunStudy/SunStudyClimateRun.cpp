#include "SunStudy/SunStudyClimateRun.hpp"
#include "SunStudy/SunStudyClimateElements.hpp"
#include "SunStudy/ITraversal.hpp"

#include <cmath>
#include <limits>

namespace evp::sunstudy {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN ();

// Spread the traced samples' rows back over the request's samples.
std::vector<rust::Monthly> Spread (const std::vector<rust::Monthly>& traced, const std::vector<size_t>& index,
                                   size_t count)
{
    rust::Monthly missing;
    missing.fill (kNaN);
    std::vector<rust::Monthly> out (count, missing);
    for (size_t k = 0; k < index.size () && k < traced.size (); ++k)
        out[index[k]] = traced[k];
    return out;
}

} // namespace

bool RunClimate (const ITraversal& traversal, const ClimateRunRequest& request, const std::function<bool ()>& cancelled,
                 const ClimateProgress& progress, ClimateRunResult& result, std::string& error)
{
    const size_t count = request.positions.size () / 3;
    if (!request.comfortWeather.empty () && request.comfortWeather.size () != request.intervals.size ()) {
        error = "ClimateRun: comfort weather must match the light intervals";
        return false;
    }
    if (request.positions.size () % 3 != 0 || request.normals.size () != request.positions.size () ||
        (!request.available.empty () && request.available.size () != count) ||
        (!request.comfortAreas.empty () && request.comfortAreas.size () != count)) {
        error = "ClimateRun: positions, normals and availability must describe the same samples";
        return false;
    }
    // The traced subset, in request order.
    std::vector<size_t> index;
    std::vector<double> positions, normals;
    for (size_t s = 0; s < count; ++s) {
        if (!request.available.empty () && request.available[s] == 0)
            continue;
        index.push_back (s);
        positions.insert (positions.end (), request.positions.begin () + static_cast<std::ptrdiff_t> (3 * s),
                          request.positions.begin () + static_cast<std::ptrdiff_t> (3 * s + 3));
        normals.insert (normals.end (), request.normals.begin () + static_cast<std::ptrdiff_t> (3 * s),
                        request.normals.begin () + static_cast<std::ptrdiff_t> (3 * s + 3));
    }

    std::vector<rust::SkyPatch> patches;
    std::vector<rust::SkyCell> cells;
    if (!rust::SkyPatches (request.set, request.rotation, patches, error) ||
        !rust::SkyCells (request.set, request.rotation, request.cellsPerSide, cells, error))
        return false;
    rust::ClimateSetup setup;
    setup.set = request.set;
    setup.rotation = request.rotation;
    setup.sky = request.sky;
    setup.canopyTransmittance = request.canopyTransmittance;
    setup.luxThreshold = request.luxThreshold;
    setup.luxEfficacyOnly = request.luxEfficacyOnly;
    setup.normals = normals;
    if (!TraceSkyMasks (traversal, positions, normals, cells, patches.size (), request.mask, cancelled, setup.open,
                        error))
        return false;
    auto run = rust::RustClimate::Create (setup, error);
    if (!run)
        return false;
    const size_t total = request.intervals.size ();
    if (progress)
        progress (0, total);

    size_t beamPasses = 0;
    ClimateRunResult out;
    std::vector<std::pair<size_t, ComfortView>> views;
    std::vector<size_t> tilted;
    std::vector<double> standingOrigins, up;
    auto standingOptions = request.mask;
    standingOptions.normalOffset = 0.0; // origins already lifted off their host surface
    if (!request.comfortWeather.empty ()) {
        out.comfort.resize (count);
        for (size_t s = 0; s < index.size (); ++s) {
            if (normals[3 * s + 2] >= 1.0 - 1e-8) {
                views.emplace_back (s, StandingView (patches, &setup.open[s * patches.size ()]));
                continue;
            }
            tilted.push_back (s);
            for (size_t axis = 0; axis < 3; ++axis)
                standingOrigins.push_back (positions[3 * s + axis] + normals[3 * s + axis] * request.mask.normalOffset);
            up.insert (up.end (), { 0.0, 0.0, 1.0 });
        }
    }
    std::vector<ComfortView> tiltedViews;
    if (!tilted.empty ()) {
        std::vector<uint8_t> open;
        if (!TraceSkyMasks (traversal, standingOrigins, up, cells, patches.size (), standingOptions, cancelled, open,
                            error))
            return false;
        for (size_t k = 0; k < tilted.size (); ++k)
            tiltedViews.push_back (StandingView (patches, &open[k * patches.size ()]));
    }
    std::vector<uint8_t> beam;
    double scenarioWeight = 0;
    for (size_t k = 0; k < total; ++k) {
        if (cancelled && cancelled ()) {
            error = "Cancelled";
            return false;
        }
        const rust::ClimateInterval& interval = request.intervals[k];
        beam.clear ();
        if (interval.NeedsBeam () && !positions.empty ()) {
            if (!TraceBeam (traversal, positions, normals, interval.sun, request.mask, beam, error))
                return false;
            ++beamPasses;
        }
        if (!run->Add (interval, beam, error)) {
            error = "interval " + std::to_string (k) + ": " + error;
            return false;
        }
        if (!request.comfortWeather.empty ()) {
            ComfortInterval comfort (request.comfortWeather[k], interval);
            auto sheltered = request.comfortWeather[k];
            sheltered.wind10m = .5;
            ComfortInterval noWind (sheltered, interval);
            std::vector<double>* snapshot = nullptr;
            for (size_t date = 0; date < request.noonIntervals.size (); ++date)
                if (request.noonIntervals[date] == k) {
                    snapshot = &out.noonUtci[date];
                    snapshot->assign (count, kNaN);
                }
            double weighted = 0, area = 0;
            const auto add = [&] (size_t s, ComfortView view, bool lit) {
                const double value = comfort.Add (view, lit, out.comfort[index[s]]);
                if (snapshot)
                    (*snapshot)[index[s]] = value;
                if (!request.comfortAreas.empty () && std::isfinite (value)) {
                    const double a = request.comfortAreas[index[s]];
                    if (!(a > 0) || !std::isfinite (a))
                        return;
                    weighted += a * value;
                    area += a;
                    const double weight = a * interval.hours;
                    const double shade = comfort.RadiantTemperature (view, false);
                    const double baseline = lit ? comfort.RadiantTemperature (view, true) : shade;
                    bool limited;
                    out.scenarioMeans[0] += weight * value;
                    out.scenarioMeans[1] += weight * comfort.Utci (shade, limited);
                    out.scenarioMeans[2] += weight * noWind.Utci (baseline, limited);
                    out.scenarioMeans[3] += weight * noWind.Utci (shade, limited);
                    scenarioWeight += weight;
                }
            };
            for (const auto& [s, view] : views)
                add (s, view, !beam.empty () && beam[s] == uint8_t (rust::SkyPath::Open));
            std::vector<uint8_t> standingBeam;
            if (interval.NeedsBeam () && !tilted.empty () &&
                !TraceBeam (traversal, standingOrigins, up, interval.sun, standingOptions, standingBeam, error))
                return false;
            for (size_t t = 0; t < tilted.size (); ++t)
                add (tilted[t], tiltedViews[t],
                     !standingBeam.empty () && standingBeam[t] == uint8_t (rust::SkyPath::Open));
            if (!request.comfortAreas.empty ())
                out.intervalUtci.push_back (area > 0 ? weighted / area : kNaN);
        }
        if (progress)
            progress (k + 1, total);
    }

    for (double& value : out.scenarioMeans)
        value = scenarioWeight > 0 ? value / scenarioWeight : kNaN;
    rust::ClimateTotals totals;
    std::vector<rust::Monthly> dli;
    if (!run->Read (totals, error) || !run->DailyLightIntegral (request.par, dli, error))
        return false;
    out.direct = Spread (totals.direct, index, count);
    out.diffuse = Spread (totals.diffuse, index, count);
    out.reflected = Spread (totals.reflected, index, count);
    out.dli = Spread (dli, index, count);
    if (totals.report.luxKept) {
        out.luxHours = Spread (totals.luxHours, index, count);
        out.hoursAbove = Spread (totals.hoursAbove, index, count);
    }
    out.skyView.assign (count, kNaN);
    for (size_t k = 0; k < index.size () && k < totals.skyView.size (); ++k)
        out.skyView[index[k]] = totals.skyView[k];
    out.report = totals.report;
    out.skyExposure = std::move (totals.skyExposure);
    out.sunSource = request.sunSource;
    out.set = request.set;
    out.cellsPerSide = request.cellsPerSide;
    out.traced = index.size ();
    out.excluded = count - index.size ();
    out.beamPasses = beamPasses;
    result = std::move (out);
    error.clear ();
    return true;
}

void ConvertToDaylightKlx (std::vector<rust::Monthly>& luxHours, const rust::ClimateReport& report)
{
    rust::Monthly scale;
    for (size_t m = 0; m < 12; ++m) {
        const double valid = report.luxFileHours[m] + report.luxEfficacyHours[m];
        scale[m] = valid > 0.0 ? 0.001 / valid : kNaN;
    }
    for (auto& sample : luxHours)
        for (size_t m = 0; m < 12; ++m)
            sample[m] *= scale[m];
}

double AreaWeightedMean (const std::vector<rust::Monthly>& values, const std::vector<double>& areas, int month)
{
    if (month < 0 || month > 11)
        return kNaN;
    double sum = 0.0, area = 0.0;
    for (size_t s = 0; s < values.size () && s < areas.size (); ++s) {
        const double v = values[s][static_cast<size_t> (month)];
        if (std::isnan (v) || !(areas[s] > 0.0))
            continue;
        sum += v * areas[s];
        area += areas[s];
    }
    return area > 0.0 ? sum / area : kNaN;
}

std::map<std::string, ElementClimate> ClimateByElement (const ClimateRunResult& result,
                                                        const std::vector<double>& areas,
                                                        const std::vector<uint32_t>& groups,
                                                        const std::vector<std::string>& guids)
{
    std::map<std::string, ElementClimate> sums, weights;
    for (size_t s = 0; s < areas.size (); ++s) {
        if (groups[s] >= guids.size () || guids[groups[s]].empty () || !(areas[s] > 0.0))
            continue;
        const auto& guid = guids[groups[s]];
        auto& row = sums[guid];
        auto& weight = weights[guid];
        for (size_t m = 0; m < 12; ++m) {
            const auto add = [&] (double v, double& sum, double& area) {
                if (std::isfinite (v)) {
                    sum += areas[s] * v;
                    area += areas[s];
                }
            };
            if (result.report.validHours[m] > 0.0)
                add ((result.direct[s][m] + result.diffuse[s][m] + result.reflected[s][m]) * 0.001, row.energyKwh[m],
                     weight.energyKwh[m]);
            if (!result.luxHours.empty () && result.report.luxFileHours[m] + result.report.luxEfficacyHours[m] > 0.0)
                add (result.luxHours[s][m], row.luxHours[m], weight.luxHours[m]);
            if (!result.comfort.empty () && result.comfort[s].validHours[m] > 0.0) {
                add (result.comfort[s].comfortableHours[m], row.comfortableHours[m], weight.comfortableHours[m]);
                add (result.comfort[s].validHours[m], row.comfortValidHours[m], weight.comfortValidHours[m]);
                add (result.comfort[s].clampedHours[m], row.comfortClampedHours[m], weight.comfortClampedHours[m]);
            }
        }
    }
    for (auto& [guid, row] : sums) {
        const auto& weight = weights.at (guid);
        for (auto field : { &ElementClimate::energyKwh, &ElementClimate::luxHours, &ElementClimate::comfortableHours,
                            &ElementClimate::comfortValidHours, &ElementClimate::comfortClampedHours })
            for (size_t m = 0; m < 12; ++m)
                (row.*field)[m] = (weight.*field)[m] > 0.0 ? (row.*field)[m] / (weight.*field)[m] : std::nan ("");
    }
    return sums;
}

} // namespace evp::sunstudy
