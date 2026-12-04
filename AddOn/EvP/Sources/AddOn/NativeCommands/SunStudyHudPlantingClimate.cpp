// Weather-weighted light on a planting layer (#278 Stage 5):
// RequestPlantingClimate and CurrentPlantingClimate, declared with the
// runner's other plain-value calls in SunStudyHudRunner.hpp. One worker
// thread: Archicad's sun for the weather year through the main-thread gate
// (SunStudyWeatherSun, refused unless its cross-check passes), then the
// climate run (SunStudyClimateRun) on the completed layer's own samples and
// traversal, then the layer's area-weighted monthly figures.
//
// ⚠️ THE GATE JOB CAPTURES BY VALUE. It holds a shared_ptr to its own request
// and answer, never a reference to this thread's locals: a timed-out job may
// still run later.

#include "NativeCommands/SunStudyHudPeriod.hpp"
#include "NativeCommands/SunStudyHudRunner.hpp"
#include "NativeCommands/SunStudyWeatherSun.hpp"
#include "Python/MainThreadGate.hpp"
#include "SunStudy/SunStudyClimateRun.hpp"
#include "SunStudy/SunStudyStore.hpp"
#include "SunStudy/SunStudyThreadPolicy.hpp"
#include "Geometry/QueryEngine.hpp"
#include "SunStudy/SunStudyReading.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <cstdio>
#include <functional>
#include <optional>
#include <thread>

namespace geomsrv::sunstudyhud {

namespace {

namespace ss = evp::sunstudy;

constexpr int kSunCaptureTimeoutMs = 120000; // 8 784 host calls take ~0.4 s

struct Want {
    std::string studyId;
    uint64_t studyRevision;
    std::shared_ptr<const ss::WeatherData> weather;
    int year = 2026;
    double luxThreshold = 0.0;
};

std::mutex gMutex; // guards everything below
PlantingClimate gClimate;
std::optional<Want> gWant;
std::thread gWorker;
bool gWorkerRunning = false;
std::atomic<bool> gCancel { false };
std::atomic<size_t> gDone { 0 };

bool LeapYear (int year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

// The gate job's own state: shared, so a late run touches nothing freed.
struct SunJob {
    WeatherSunRequest request;
    WeatherSunCapture capture;
    std::string error;
    bool ok = false;
};

void Publish (const Want& want, const std::function<void (PlantingClimate&)>& edit)
{
    std::lock_guard<std::mutex> lock (gMutex);
    if (!gCancel.load () && gClimate.studyId == want.studyId && gClimate.studyRevision == want.studyRevision &&
        gClimate.year == want.year && want.weather && gClimate.weatherSha256 == want.weather->identity.sha256 &&
        gClimate.luxThreshold == want.luxThreshold)
        edit (gClimate);
}

// One oblique orthographic view of the captured geometry. All monthly maps
// reuse these exact intersections; only the measured quantity changes.
std::vector<int> PaperGeometry (const ss::StudyRecord& record, double bearing, double tilt, double zoom)
{
    const auto scene = QueryIndexCache::Get ().For (record.snapshot);
    if (!scene || record.positions.empty ())
        return {};
    constexpr int width = ss::ClimatePaperData::width, height = ss::ClimatePaperData::height;
    const double c = std::cos (bearing), s = std::sin (bearing);
    double left = INFINITY, right = -INFINITY, low = INFINITY, high = -INFINITY;
    for (size_t i = 0; i < record.positions.size (); i += 3) {
        const double u = c * record.positions[i] + s * record.positions[i + 1];
        left = std::min (left, u);
        right = std::max (right, u);
        const double v = -s * record.positions[i] + c * record.positions[i + 1] + tilt * record.positions[i + 2];
        low = std::min (low, v);
        high = std::max (high, v);
    }
    double z = record.positions[2];
    for (const auto& mesh : record.snapshot->meshes)
        z = std::max (z, mesh.bounds.mx[2]);
    z += 1;
    const double pitch =
        1.08 / zoom *
        std::max ((right - left + record.gridSpacing) / width, (high - low + record.gridSpacing) / height);
    const double dir[] = { -s * tilt, c * tilt, -1 };
    std::vector<int> pixels (width * height, -1);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const double u = .5 * (right + left) + (x + .5 - .5 * width) * pitch;
            const double v = .5 * (high + low) + (.5 * height - y - .5) * pitch - tilt * z;
            const double origin[] = { c * u - s * v, s * u + c * v, z };
            const auto hit = scene->Raycast (origin, dir, 0);
            if (!hit.hit)
                continue;
            ss::SunStudyReading reading;
            uint8_t role;
            double ceiling;
            std::string error;
            const bool ok = ss::SunStudyStore::Get ().ReadAt (record.id, record.snapshotId, hit.tri, hit.meshIndex,
                                                              hit.point, reading, role, ceiling, error);
            pixels[y * width + x] = ok && reading.measured && !reading.nearest ? int (reading.sample) : -2;
        }
    return pixels;
}

void Run (const Want& want)
{
    const auto started = std::chrono::steady_clock::now ();
    auto fail = [&] (const std::string& error) {
        Publish (want, [&] (PlantingClimate& c) {
            c.state = PlantingClimate::State::Failed;
            c.error = error;
        });
    };
    const ss::WeatherData& weather = *want.weather;
    const auto record = ss::SunStudyStore::Get ().CompletedRecord (want.studyId);
    if (record == nullptr || record->storeRevision != want.studyRevision || record->traversal == nullptr) {
        fail ("the layer's study is not complete or has no geometry");
        return;
    }
    ss::SunStudyStore::SampleCells site;
    std::string error;
    if (!ss::SunStudyStore::Get ().Cells (want.studyId, site, error)) {
        fail (error);
        return;
    }
    if (site.patchDomain) {
        // A span already names its element. Two meshes of the same element
        // make a mesh index ambiguous, but not the owning GUID.
        site.groups = site.owners;
        site.meshGuids.clear ();
        for (const auto& span : record->patchGrid.spans)
            site.meshGuids.push_back (span.key.element);
    }
    if (site.areas.size () * 3 != record->positions.size () || site.groups.size () != site.areas.size () ||
        record->normals.size () != record->positions.size ()) {
        fail ("the layer's samples and areas do not match");
        return;
    }

    // The records to place: 29 February only in a leap year.
    const bool leap = LeapYear (want.year);
    std::vector<size_t> kept;
    auto job = std::make_shared<SunJob> ();
    job->request.year = want.year;
    job->request.recordsPerHour = static_cast<int> (weather.identity.recordsPerHour);
    job->request.stationOffsetHours = weather.identity.timeZoneHours;
    for (size_t k = 0; k < weather.records.size (); ++k) {
        const ss::WeatherRecord& r = weather.records[k];
        if (!leap && r.month == 2 && r.day == 29)
            continue;
        kept.push_back (k);
        job->request.stamps.push_back ({ r.month, r.day, r.hour, r.minute });
    }

    // Archicad's sun, on the main thread.
    GS::UniString gateError;
    const bool ran = evp::MainThreadGate::Get ().InvokeUnlessStopped (
        [job] { job->ok = CaptureWeatherSun (job->request, job->capture, job->error); }, kSunCaptureTimeoutMs, gCancel,
        gateError);
    if (gCancel.load ())
        return;
    if (!ran) {
        fail ("Archicad's sun could not be read: " + std::string (gateError.ToCStr (0, MaxUSize, CC_UTF8).Get ()));
        return;
    }
    if (!job->ok) {
        fail (job->error);
        return;
    }
    const WeatherSunCapture& sun = job->capture;
    if (sun.failedCalls != 0 || !sun.check.accepted) {
        char text[200];
        std::snprintf (text, sizeof text,
                       "Archicad's sun does not match the weather file's clock (mean %.2f deg, max %.2f deg, %zu "
                       "failed): nothing was computed.",
                       sun.check.meanDegrees, sun.check.maxDegrees, sun.failedCalls);
        fail (text);
        return;
    }

    // The intervals, with the host's sun.
    ss::ClimateRunRequest request;
    request.positions = record->positions;
    request.comfortAreas = site.areas;
    request.normals = record->normals;
    request.sunSource = ss::SunSource::Host;
    request.rotation = sun.rotation;
    request.luxThreshold = want.luxThreshold;
    request.intervals.reserve (kept.size ());
    for (size_t i = 0; i < kept.size (); ++i) {
        const ss::WeatherRecord& r = weather.records[kept[i]];
        constexpr int months[] = { 3, 6, 9, 12 }, days[] = { 20, 21, 22, 21 };
        if (r.hour == 12 && (r.minute == 0 || r.minute == 60 || weather.IntervalHours () == 1))
            for (size_t date = 0; date < 4; ++date)
                if (r.month == months[date] && r.day == days[date])
                    request.noonIntervals[date] = i;
        const auto& instant = sun.instants[i];
        ss::rust::ClimateInterval interval;
        interval.sun = sun.host[i];
        interval.hours = instant.hours;
        interval.dni = r.Get (ss::WeatherField::DirectNormal);
        interval.dhi = r.Get (ss::WeatherField::DiffuseHorizontal);
        interval.albedo = r.Get (ss::WeatherField::Albedo);
        interval.dewPointC = r.Get (ss::WeatherField::DewPoint);
        interval.ghi = r.Get (ss::WeatherField::GlobalHorizontal); // the file check only
        interval.fileLux = { r.Get (ss::WeatherField::GlobalIlluminance), r.Get (ss::WeatherField::DirectIlluminance),
                             r.Get (ss::WeatherField::DiffuseIlluminance) };
        interval.dayOfYear = instant.dayOfYear;
        interval.month = int (r.month) - 1;
        request.intervals.push_back (interval);
        request.comfortWeather.push_back (
            { r.Get (ss::WeatherField::DryBulb), r.Get (ss::WeatherField::RelativeHumidity),
              r.Get (ss::WeatherField::WindSpeed), r.Get (ss::WeatherField::HorizontalInfrared) });
    }
    Publish (want, [&] (PlantingClimate& c) {
        c.state = PlantingClimate::State::Tracing;
        c.total = request.intervals.size ();
        c.sunMeanDegrees = sun.check.meanDegrees;
        c.sunMaxDegrees = sun.check.maxDegrees;
    });

    ss::ClimateRunResult result;
    if (!ss::RunClimate (
            *record->traversal, request, [] { return gCancel.load (); }, [] (size_t done, size_t) { gDone = done; },
            result, error)) {
        if (!gCancel.load ())
            fail (error);
        return;
    }

    // The layer's figures.
    PlantingClimate figures;
    auto elements = std::make_shared<const std::map<std::string, ss::ElementClimate>> (
        ss::ClimateByElement (result, site.areas, site.groups, site.meshGuids));
    double area = 0.0;
    ss::rust::Monthly mrtAreaHours {};
    for (size_t s = 0; s < result.comfort.size (); ++s) {
        const auto& sample = result.comfort[s];
        const double a = site.areas[s];
        if (!(a > 0.0))
            continue;
        area += a;
        for (size_t m = 0; m < 12; ++m) {
            figures.mrtC[m] += a * sample.mrtSum[m];
            mrtAreaHours[m] += a * sample.mrtHours[m];
            figures.utciC[m] += a * sample.utciSum[m];
            figures.comfortCoverage[m] += a * sample.validHours[m];
            figures.clampedHours[m] += a * sample.clampedHours[m];
        }
        for (size_t b = 0; b < figures.stressHours.size (); ++b)
            figures.stressHours[b] += a * sample.stressHours[b];
    }
    for (double& h : figures.stressHours)
        h = area > 0.0 ? h / area : std::nan ("");
    std::vector<ss::rust::Monthly> totals (result.direct.size ());
    for (size_t s = 0; s < totals.size (); ++s)
        for (size_t m = 0; m < 12; ++m)
            totals[s][m] = (result.direct[s][m] + result.diffuse[s][m] + result.reflected[s][m]) / 1000.0;
    double viewSum = 0.0, viewArea = 0.0;
    for (size_t s = 0; s < result.skyView.size (); ++s)
        if (!std::isnan (result.skyView[s]) && site.areas[s] > 0.0) {
            viewSum += result.skyView[s] * site.areas[s];
            viewArea += site.areas[s];
        }
    const double nan = std::numeric_limits<double>::quiet_NaN ();
    ss::ConvertToDaylightKlx (result.luxHours, result.report);
    for (int m = 0; m < 12; ++m) {
        figures.dli[size_t (m)] = ss::AreaWeightedMean (result.dli, site.areas, m);
        figures.energyKwh[size_t (m)] = ss::AreaWeightedMean (totals, site.areas, m);
        const double valid = result.report.validHours[size_t (m)];
        const double all = valid + result.report.missingHours[size_t (m)];
        const double areaHours = figures.comfortCoverage[m];
        figures.mrtC[m] = mrtAreaHours[m] > 0.0 ? figures.mrtC[m] / mrtAreaHours[m] : nan;
        figures.utciC[m] = areaHours > 0.0 ? figures.utciC[m] / areaHours : nan;
        figures.comfortCoverage[m] = area > 0.0 ? areaHours / area : nan;
        figures.clampedHours[m] = area > 0.0 ? figures.clampedHours[m] / area : nan;
        figures.coverage[size_t (m)] = all > 0.0 ? valid / all : nan;
        // Illuminance: lux-hours over the daylight hours that had it, and the
        // hours above over the month's days in the file.
        const auto& r = result.report;
        const double daylight = r.luxFileHours[size_t (m)] + r.luxEfficacyHours[size_t (m)];
        const double days = all / 24.0;
        if (result.luxHours.empty () || daylight <= 0.0 || days <= 0.0) {
            figures.daylightKlx[size_t (m)] = nan;
            figures.hoursAboveDay[size_t (m)] = nan;
            continue;
        }
        figures.daylightKlx[size_t (m)] = ss::AreaWeightedMean (result.luxHours, site.areas, m);
        figures.hoursAboveDay[size_t (m)] = ss::AreaWeightedMean (result.hoursAbove, site.areas, m) / days;
    }
    double fileHours = 0.0, lightHours = 0.0, unavailable = 0.0;
    for (size_t m = 0; m < 12; ++m) {
        fileHours += result.report.luxFileHours[m];
        lightHours += result.report.luxFileHours[m] + result.report.luxEfficacyHours[m];
        unavailable += result.report.luxUnavailableHours[m];
    }
    auto sampleDli = std::make_shared<const std::vector<ss::rust::Monthly>> (std::move (result.dli));
    auto paper = std::make_shared<ss::ClimatePaperData> ();
    paper->noonUtci = std::move (result.noonUtci);
    paper->scenarioMeans = result.scenarioMeans;
    paper->validHours = result.report.validHours;
    paper->missingHours = result.report.missingHours;
    paper->areas = site.areas;
    paper->skyView = std::move (result.skyView);
    double diffuse = 0, incoming = 0;
    for (size_t s = 0; s < site.areas.size (); ++s) {
        const double a = site.areas[s];
        for (size_t m = 0; m < 12; ++m) {
            if (!(paper->validHours[m] > 0) || !std::isfinite (totals[s][m]))
                continue;
            diffuse += a * result.diffuse[s][m];
            incoming += a * totals[s][m] * 1000;
        }
    }
    paper->diffuseFraction = incoming > 0 ? diffuse / incoming : nan;
    std::array<double, 372> weights {};
    paper->dailyUtci.fill (0);
    for (size_t k = 0; k < result.intervalUtci.size (); ++k) {
        const auto& r = weather.records[kept[k]];
        const size_t day = (r.month - 1) * 31 + r.day - 1;
        if (std::isfinite (result.intervalUtci[k])) {
            paper->dailyUtci[day] += result.intervalUtci[k] * request.intervals[k].hours;
            weights[day] += request.intervals[k].hours;
        }
    }
    for (size_t d = 0; d < weights.size (); ++d)
        paper->dailyUtci[d] = weights[d] > 0 ? paper->dailyUtci[d] / weights[d] : nan;
    paper->project = [record] (double bearing, double tilt, double zoom) {
        const auto current = [&] { return ss::SunStudyStore::Get ().CompletedRecord (record->id) == record; };
        auto pixels = current () ? PaperGeometry (*record, bearing, tilt, zoom) : std::vector<int> {};
        return current () ? std::move (pixels) : std::vector<int> {};
    };
    paper->pixels = paper->project (0, .45, 1);
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now () - started).count ();
    figures.station = weather.identity.city + ", " + weather.identity.country;
    figures.studyId = want.studyId;
    figures.year = want.year;
    figures.weatherSha256 = weather.identity.sha256;
    if (gCancel.load ())
        return;
    Publish (want, [&] (PlantingClimate& c) {
        if (gCancel.load ())
            return;
        c.state = PlantingClimate::State::Ready;
        c.station = figures.station;
        c.paper = paper;
        c.skyRotation = request.rotation;
        if (std::any_of (result.report.validHours.begin (), result.report.validHours.end (),
                         [] (double h) { return h > 0; }))
            c.skyExposure = std::make_shared<const std::vector<double>> (std::move (result.skyExposure));
        c.samples = result.traced;
        c.dli = figures.dli;
        c.energyKwh = figures.energyKwh;
        c.coverage = figures.coverage;
        c.skyView = viewArea > 0.0 ? viewSum / viewArea : nan;
        c.seconds = seconds;
        c.sampleDli = sampleDli;
        c.elements = elements;
        c.mrtC = figures.mrtC;
        c.utciC = figures.utciC;
        c.comfortCoverage = figures.comfortCoverage;
        c.clampedHours = figures.clampedHours;
        c.stressHours = figures.stressHours;
        c.sampleDaylightKlx = std::make_shared<const std::vector<ss::rust::Monthly>> (std::move (result.luxHours));
        c.closureMonthly = result.report.closureMonthly;
        c.closureAnnual = result.report.closureAnnual;
        c.closureTolerance = result.report.closureTolerance;
        c.closureWithin = result.report.closureWithin;
        c.daylightKlx = figures.daylightKlx;
        c.hoursAboveDay = figures.hoursAboveDay;
        c.luxFileShare = lightHours > 0.0 ? fileHours / lightHours : nan;
        c.luxUnavailableHours = unavailable;
    });
}

void Worker ()
{
    (void) ss::UseInteractiveStudyPriority ();
    for (;;) {
        Want want;
        {
            std::lock_guard<std::mutex> lock (gMutex);
            if (!gWant) {
                gWorkerRunning = false;
                return;
            }
            want = std::move (*gWant);
            gWant.reset ();
            gCancel = false;
            gDone = 0;
        }
        try {
            Run (want);
        }
        catch (const std::exception& e) {
            Publish (want, [&] (PlantingClimate& c) {
                c.state = PlantingClimate::State::Failed;
                c.error = e.what ();
            });
        }
    }
}

} // namespace

void RequestPlantingClimate (const std::string& studyId, std::shared_ptr<const evp::sunstudy::WeatherData> weather,
                             int year, double luxThreshold)
{
    if (studyId.empty () || weather == nullptr)
        return;
    const auto record = ss::SunStudyStore::Get ().CompletedRecord (studyId);
    const uint64_t revision = record ? record->storeRevision : 0;
    std::lock_guard<std::mutex> lock (gMutex);
    if (gClimate.studyId == studyId && gClimate.studyRevision == revision && gClimate.year == year &&
        gClimate.weatherSha256 == weather->identity.sha256 && gClimate.luxThreshold == luxThreshold &&
        gClimate.state != PlantingClimate::State::Idle && gClimate.state != PlantingClimate::State::Failed)
        return;
    gClimate = PlantingClimate ();
    gClimate.studyId = studyId;
    gClimate.studyRevision = revision;
    gClimate.weatherSha256 = weather->identity.sha256;
    gClimate.year = year;
    gClimate.luxThreshold = luxThreshold;
    gClimate.state = PlantingClimate::State::Capturing;
    gWant = Want { studyId, revision, std::move (weather), year, luxThreshold };
    gCancel = true; // a run for something else stops; the worker then takes this one
    if (gWorkerRunning)
        return;
    if (gWorker.joinable ())
        gWorker.join (); // finished: its last act was to clear the flag
    gWorkerRunning = true;
    gWorker = std::thread (Worker);
}

PlantingClimate CurrentPlantingClimate ()
{
    std::lock_guard<std::mutex> lock (gMutex);
    PlantingClimate climate = gClimate;
    if (climate.state == PlantingClimate::State::Tracing)
        climate.done = gDone.load ();
    return climate;
}

namespace plantingclimate {

void Shutdown ()
{
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock (gMutex);
        gWant.reset ();
        gCancel = true;
        worker = std::move (gWorker);
    }
    if (worker.joinable ())
        worker.join ();
    std::lock_guard<std::mutex> lock (gMutex);
    gClimate = PlantingClimate ();
}

} // namespace plantingclimate

} // namespace geomsrv::sunstudyhud
