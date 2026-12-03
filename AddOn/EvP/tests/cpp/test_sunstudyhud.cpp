// The sun study section as the viewer draws it (ArchViz/DiligentHudSunStudy.cpp
// and the run form, DiligentHudSunRun.cpp): its widget IDs and the shadow
// views' hover text (#116).
#include "ArchViz/DiligentHud.hpp"
#include "ArchViz/DiligentHudPlantingParts.hpp"
#include "SunStudy/SunStudyKernels.hpp"
#include "ArchViz/DiligentHudSunControls.hpp"
#include "ArchViz/DiligentScene.hpp"
#include "ArchViz/SunPathCompass.hpp"
#include "ArchViz/SunPathPick.hpp"
#include "ArchViz/SunStudyPreview.hpp"
#include "Geometry/MeshStore.hpp"
#include "MeshFixtures.hpp"
#include "ArchViz/PlantingZoneSource.hpp"
#include "NativeCommands/PlantingColumns.hpp"
#include "NativeCommands/SunStudyHudRunner.hpp"
#include "NativeCommands/SunStudyFollowerDriver.hpp"
#include "SunStudy/SunStudyOccluders.hpp"
#include "SunStudy/SunStudyPointProfile.hpp"
#include "SunStudy/SunStudyRustStudy.hpp"
#include "SunStudy/SunStudyStore.hpp"
#include "sunstudy_core_fixture.hpp"
#include "SunStudyHudTestServices.hpp"
#include "SunStudyHudTestWidgets.hpp"

#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
template <class T, class = void> struct HasGridMember : std::false_type {};
template <class T> struct HasGridMember<T, std::void_t<decltype (std::declval<T&> ().grid)>> : std::true_type {};
// Regression: a year-wide 10-minute lattice cost tens of thousands of host
// calls on a year change and had no production reader.
static_assert (!HasGridMember<geomsrv::sunstudyhud::SunPath>::value, "SunPath must not carry the removed year lattice");
} // namespace

// The run service is the add-on's; the section only asks it for a status.
namespace geomsrv::sunstudyhud {
static Status s_status;
static int s_cancels = 0;
static int s_submissions = 0;
static PlantingDli s_weatherMap;
static PlantingClimate s_climate;
bool Submit (const Request&, std::string&, uint64_t* acceptedRun)
{
    ++s_submissions;
    if (acceptedRun)
        *acceptedRun = s_status.runs + 1;
    return true;
}
void CancelRun (uint64_t)
{
}
void Cancel ()
{
}
Status Current ()
{
    return s_status;
}
Status CurrentJob ()
{
    return s_status;
}
void CancelActive ()
{
    ++s_cancels;
}
bool ResumeFollowing (std::string&)
{
    return true;
}
void Shutdown ()
{
}
// The retained period (#152): a test sets what CurrentPeriod reports and reads
// what the panel asked to show.
static PeriodInfo s_period;
static PeriodView s_shownView;
static int s_viewRequests = 0;
static int s_cacheClears = 0;
static std::shared_ptr<const std::vector<KeptDay>> s_kept;
PeriodInfo CurrentPeriod ()
{
    return s_period;
}
bool ShowPeriodView (const PeriodView& view, std::string&)
{
    s_shownView = view;
    ++s_viewRequests;
    return true;
}
std::shared_ptr<const std::vector<KeptDay>> KeptPeriodDays ()
{
    return s_kept;
}
bool ReadPeriodPoints (const std::vector<size_t>&, PeriodPoint& point)
{
    for (int m = 0; m < 12; ++m) {
        point.unoccluded[m] = 31.0 * 2.0;
        point.facing[m] = 31.0 * 4.0;
    }
    return true;
}
void RequestPeriodProfile (const std::vector<size_t>&)
{
}
static std::shared_ptr<PeriodProfile> s_profile = std::make_shared<PeriodProfile> ();
std::shared_ptr<const PeriodProfile> LatestPeriodProfile ()
{
    return s_profile;
}
bool ClearPeriodCache (std::string&)
{
    ++s_cacheClears;
    s_period = {};
    return true;
}
// The Planting tab's runner calls (#278): nothing kept, no store to read.
bool IsPlantingLayerKept (const std::string&)
{
    return false;
}
void ForgetPlantingLayers ()
{
}
bool ReadPlantingAreas (const std::string&, const std::vector<double>&, PlantingAreas&, std::string& error)
{
    error = "no store in the offline HUD tests";
    return false;
}
bool ReadPlantingSite (const std::string&, double, PlantingSite&, std::string& error)
{
    error = "no store in the offline HUD tests";
    return false;
}
void RequestPlantingRoom (const std::string&, double)
{
}
PlantingRoom CurrentPlantingRoom ()
{
    return {};
}
void RequestPlantingClimate (const std::string&, std::shared_ptr<const evp::sunstudy::WeatherData>, int, double)
{
}
PlantingClimate CurrentPlantingClimate ()
{
    return s_climate;
}
// The DLI map (#278): never shown offline.
bool ShowPlantingClimateMap (const std::string&, int, bool, std::string& error)
{
    error = "no store in the offline HUD tests";
    return false;
}
void HidePlantingDli (bool)
{
    s_weatherMap = {};
}
PlantingDli CurrentPlantingDli ()
{
    return s_weatherMap;
}
bool PlantingDliHeldHours (const std::string&, std::vector<double>&)
{
    return false;
}
bool PlantingDliHeldHourAt (const std::string&, size_t, double&)
{
    return false;
}
} // namespace geomsrv::sunstudyhud

namespace geomsrv::archviz::plantingzonesource {
void RequestImport ()
{
}
Imported Latest ()
{
    return {};
}
} // namespace geomsrv::archviz::plantingzonesource

namespace geomsrv::plantingcolumns {
bool Request (std::vector<Column>, double, std::string& error)
{
    error = "no Archicad in the offline HUD tests";
    return false;
}
Status Current ()
{
    return {};
}
} // namespace geomsrv::plantingcolumns

namespace tapioca::test {
void ResetSunStudyHudServices ()
{
    using namespace geomsrv::sunstudyhud;
    s_status = {};
    s_cancels = s_submissions = 0;
    s_weatherMap = {};
    s_period = {};
    s_climate = {};
    s_profile = std::make_shared<PeriodProfile> ();
    s_shownView = {};
    s_viewRequests = s_cacheClears = 0;
    s_kept.reset ();
}

geomsrv::sunstudyhud::PeriodInfo& SunStudyTestPeriod ()
{
    return geomsrv::sunstudyhud::s_period;
}

geomsrv::sunstudyhud::PeriodProfile& SunStudyTestProfile ()
{
    return *geomsrv::sunstudyhud::s_profile;
}

void SetSunStudyTestKeptDays (std::shared_ptr<const std::vector<geomsrv::sunstudyhud::KeptDay>> days)
{
    geomsrv::sunstudyhud::s_kept = std::move (days);
}

int SunStudyTestViewRequests ()
{
    return geomsrv::sunstudyhud::s_viewRequests;
}

const geomsrv::sunstudyhud::PeriodView& SunStudyTestRequestedView ()
{
    return geomsrv::sunstudyhud::s_shownView;
}

geomsrv::sunstudyhud::Status& SunStudyTestStatus ()
{
    return geomsrv::sunstudyhud::s_status;
}

int SunStudyTestSubmissions ()
{
    return geomsrv::sunstudyhud::s_submissions;
}
} // namespace tapioca::test

using namespace geomsrv::archviz;

TEST (SunStudyHud, SolarCutTooltipsNameDurationClockRangeAndActualWonTime)
{
    EXPECT_EQ (SunStudyCutSliceTooltip (705, 825), "Cut Slice 2 hours\nfrom 11:45 to 13:45");
    EXPECT_EQ (SunStudyCutSliceTooltip (705, 765), "Cut Slice 1 hour\nfrom 11:45 to 12:45");
    EXPECT_EQ (SunStudyCutSliceTooltip (705, 840), "Cut Slice 2.25 hours\nfrom 11:45 to 14:00");
    EXPECT_EQ (SunStudyCutSliceTooltip (1380, 1440), "Cut Slice 1 hour\nfrom 23:00 to 24:00");
    EXPECT_EQ (SunStudyCutSurfaceTooltip (750), "Shadowed at 12:30\nAfter Suncut Lit");
    EXPECT_TRUE (SunStudyCutSurfaceTooltip (-1).empty ());
}

TEST (SunStudyHud, SolarCutShowsTheDaysSunHoursUnderItUnlessAskedForTheClockShadow)
{
    // #168: the cut's total effect reads against the whole day, not one step.
    HudState state;
    state.sunView = kSunObstructionView;
    state.sunObstructionMode = 3;
    EXPECT_EQ (SunStudyViewOf (state).viewOverride, 0); // hours, the default
    state.sunCutShowsHours = false;
    EXPECT_EQ (SunStudyViewOf (state).viewOverride, 5); // the single shadow at the clock
    state.sunCutShowsHours = true;
    state.sunObstructionMode = 2;
    EXPECT_EQ (SunStudyViewOf (state).viewOverride, 5); // the whole-day attribution keeps its shadow
}

TEST (SunStudyHud, TheSolarCutIsTheDefaultObstructionWithTheLitSurfaceOverTheClockShadow)
{
    // #168: Time step is gone; the solar cut leads. The lit surface belongs to
    // Shadow at clock, the cells and their outline to Sun hours.
    const HudState state;
    EXPECT_EQ (state.sunObstructionMode, 3);
    EXPECT_TRUE (state.sunCutShowsHours);
    EXPECT_TRUE (state.sunCutShowsCells && state.sunCutShowsOutline);
    EXPECT_TRUE (state.sunCutShowsGain);
    EXPECT_FALSE (state.sunCutStepOnly);
    EXPECT_TRUE (state.sunCutCellsPreset.empty ()); // the hours map's own colours
    EXPECT_TRUE (state.sunCutGainPreset.empty ());  // yellow to amber
}

TEST (SunStudyHud, SolarCutHoverGainSumsRunsAndNamesTheirClockTimes)
{
    using Runs = std::vector<std::array<double, 2>>;
    EXPECT_EQ (SunStudyCutGain (Runs { { 630.0, 705.0 } }), "+1 h 15 min");
    EXPECT_EQ (SunStudyCutGainRuns (Runs { { 630.0, 705.0 } }), "10:30-11:45");
    EXPECT_EQ (SunStudyCutGain (Runs { { 727.5, 742.5 } }), "+15 min");
    EXPECT_EQ (SunStudyCutGain (Runs { { 720.0, 780.0 }, { 800.0, 860.0 } }), "+2 h");
    EXPECT_EQ (SunStudyCutGainRuns (Runs { { 630.0, 660.0 }, { 840.0, 855.0 } }), "10:30-11:00, 14:00-14:15");
    EXPECT_EQ (SunStudyCutGainRuns (Runs { { 0, 30 }, { 60, 90 }, { 120, 150 }, { 180, 210 }, { 240, 270 } }),
               "00:00-00:30, 01:00-01:30, 02:00-02:30 +2 more");
    EXPECT_EQ (SunStudyCutGainRuns (Runs { { 1425.0, 1440.0 } }), "23:45-24:00");
    EXPECT_EQ (SunStudyCutDuration (7.4), "+7 min");
    EXPECT_EQ (SunStudyCutBeforeAfter (5.25, Runs { { 630.0, 705.0 } }),
               "5:15h now -> 6:30h after the cut (+1 h 15 min)");
    EXPECT_TRUE (SunStudyCutBeforeAfter (5.25, {}).empty ());
    EXPECT_TRUE (SunStudyCutGain ({}).empty ());
    EXPECT_TRUE (SunStudyCutGainRuns ({}).empty ());
}

namespace {
struct SectionGui {
    ImGuiContext* previous = ImGui::GetCurrentContext ();
    ImGuiContext* context = ImGui::CreateContext ();
    HudState state;
    DiligentSceneStats scene;
    bool collapsed = false;
    bool runOpen = false;
    int pointOpen = -1;
    bool drawSunPath = false;
    geomsrv::sunstudyhud::SunPathStudyDay pathDay;
    ImDrawList* windowDraw = nullptr;
    float pathMatrix[16] = { 0.01f, 0, 0, 0, 0, 0.01f, 0, 0, 0, 0, 0.01f, 0, 0, 0, 0.3f, 1 };
    SectionGui ()
    {
        tapioca::test::ResetSunStudyHudServices ();
        auto& io = ImGui::GetIO ();
        io.IniFilename = nullptr;
        io.DisplaySize = { 500, 1400 };
        io.DeltaTime = 1.0f / 60;
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        io.Fonts->GetTexDataAsRGBA32 (&pixels, &width, &height);
        SunStudyOverlayStatus& study = scene.sunStudy;
        study.studyId = "sun-1";
        study.drawing = true;
        study.stepCount = 4;
        study.noonStep = 2;
        study.stepMinutes = { 480, 540, 600, 660 };
        study.quantumHours = 1.0f;
    }
    ~SectionGui ()
    {
        ImGui::DestroyContext (context);
        ImGui::SetCurrentContext (previous);
    }
    void Frame (ImVec2 pointer = { -1, -1 }, bool down = false)
    {
        auto& io = ImGui::GetIO ();
        io.AddMousePosEvent (pointer.x, pointer.y);
        io.AddMouseButtonEvent (0, down);
        ImGui::NewFrame ();
        ImGui::SetNextWindowPos ({ 0, 0 });
        ImGui::SetNextWindowSize ({ 400, 1350 });
        ImGui::Begin ("sun study", nullptr, ImGuiWindowFlags_NoSavedSettings);
        // The run form open beside a study on screen: its Roles node and the
        // view selector's Roles button in one window, as the live HUD has them.
        ImGui::GetStateStorage ()->SetInt (ImGui::GetID ("Run sun study"), collapsed ? 0 : 1);
        if (pointOpen >= 0)
            ImGui::GetStateStorage ()->SetInt (ImGui::GetID ("Study point"), pointOpen);
        DrawSunStudyHudSection (state, scene);
        runOpen = ImGui::GetStateStorage ()->GetInt (ImGui::GetID ("Run sun study")) != 0;
        windowDraw = ImGui::GetWindowDrawList ();
        ImGui::End ();
        if (drawSunPath) {
            state.sunPathDay = pathDay; // replace only the native day-publication boundary
            DrawSunStudySunPath (state, pathMatrix, 500, 1400);
        }
        ImGui::Render ();
    }

    void Click (ImVec2 pointer)
    {
        Frame (pointer, true);
        Frame (pointer, false);
    }
};

TEST (SunStudyHud, ActiveWeatherMapKeepsSunStudyButtonAndRestoresItsPalette)
{
    SectionGui gui;
    gui.collapsed = true;
    gui.pointOpen = 0;
    gui.state.sunGradientPreset = "inferno";
    auto& map = geomsrv::sunstudyhud::s_weatherMap;
    map.shown = true;
    map.studyId = gui.scene.sunStudy.studyId;
    gui.Frame ();
    ASSERT_TRUE (gui.state.planting.climateState.geometryPreview);
    EXPECT_TRUE (SunStudyViewOf (gui.state).interpolateCells);
    EXPECT_EQ (SunStudyViewOf (gui.state).ramp[0].rgba, SunStudyRampStops ("viridis").front ().rgba);
    auto* window = ImGui::FindWindowByName ("sun study");
    ASSERT_NE (window, nullptr);
    ImGui::ActivateItemByID (window->GetID ("Sunstudy##sunview"));
    gui.Frame ();
    gui.Frame ();
    EXPECT_FALSE (map.shown);
    EXPECT_FALSE (gui.state.planting.climateState.geometryPreview);
    EXPECT_FALSE (SunStudyViewOf (gui.state).interpolateCells);
    EXPECT_EQ (SunStudyViewOf (gui.state).ramp[0].rgba, SunStudyRampStops ("inferno").front ().rgba);
}

TEST (SunStudyHud, SunBuilderOffersOnlyTheCompletedRunForItsStudyStationAndYear)
{
    SectionGui gui;
    auto file = std::make_shared<evp::sunstudy::WeatherData> ();
    file->identity.sha256 = "station-file";
    gui.state.planting.climateState.data = file;
    auto& run = geomsrv::sunstudyhud::s_climate;
    run.studyId = "host-study";
    run.year = gui.state.sunRunYear;
    run.state = decltype (run.state)::Ready;
    plantinghud::AttachWeatherPage (gui.state, run.studyId);
    EXPECT_FALSE (gui.state.captureFrame.weather);
    run.weatherSha256 = file->identity.sha256;
    plantinghud::AttachWeatherPage (gui.state, "other-study");
    EXPECT_FALSE (gui.state.captureFrame.weather);
    ++run.year;
    plantinghud::AttachWeatherPage (gui.state, run.studyId);
    EXPECT_FALSE (gui.state.captureFrame.weather);
    --run.year;
    plantinghud::AttachWeatherPage (gui.state, run.studyId);
    ASSERT_TRUE (gui.state.captureFrame.weather);
    EXPECT_EQ (gui.state.captureFrame.reportType, int (ReportTemplate::Weather));
}

struct ShadowPathGui : SectionGui {
    std::shared_ptr<const geomsrv::Snapshot> previousMesh;

    ShadowPathGui ()
    {
        collapsed = true;
        pointOpen = 0;
        drawSunPath = true;
        state.sunView = 2; // Single shadow.
        state.sunPathShown = true;
        state.sunRunYear = 2030; // pending form values must not replace the shown study
        state.sunRunMonth = 12;
        state.sunRunDay = 31;
        auto& study = scene.sunStudy;
        study.debugMode = 5;
        study.stepCount = 2;
        study.noonStep = 0;
        study.stepMinutes = { 600, 615 };
        study.quantumHours = 0.25f;
        pathDay.available = true;
        pathDay.studyId = study.studyId;
        pathDay.revision = 23;
        pathDay.year = 2028;
        pathDay.month = 2;
        pathDay.day = 29;
        pathDay.hourFrom = 10;
        pathDay.hourTo = 11;
        pathDay.timestepMinutes = 15;
        evp::sunstudy::SunStep early, late;
        early.time = { 10, 0 };
        early.direction[0] = 0.6f;
        early.direction[2] = 0.8f;
        late.time = { 10, 15 };
        late.direction[1] = 0.8f;
        late.direction[2] = 0.6f;
        pathDay.steps = { early, late };
        auto path = std::make_shared<geomsrv::sunstudyhud::SunPath> ();
        path->ready = true;
        path->year = 2028;
        path->month = 2;
        path->day = 29;
        tapioca::test::SetSunPathTestCapture (path);
        tapioca::test::SetSunPathTestPeriod (nullptr);
        previousMesh = geomsrv::MeshStore::Get ().Current ();
        auto mesh = std::make_shared<geomsrv::Snapshot> ();
        mesh->id = geomsrv::MeshStore::Get ().NextId ();
        mesh->meshes = { evptest::MakeBox ("scene", 0, 0, 0) };
        geomsrv::MeshStore::Get ().Publish (mesh);
        Frame ();
        Frame ();
    }

    ~ShadowPathGui ()
    {
        tapioca::test::SetSunPathTestCapture (nullptr);
        geomsrv::MeshStore::Get ().Publish (previousMesh);
    }

    std::vector<ImVec2> StepForwardButtons () const
    {
        return tapioca::test::SunStudyTestTimelineForwardButtons (windowDraw);
    }
};

std::string InsertPointDayStudy (bool advance = true, evp::sunstudy::StudyRecord** rawRecord = nullptr)
{
    auto snapshot = std::make_shared<geomsrv::Snapshot> ();
    snapshot->id = 81;
    snapshot->meshes = { evptest::MakeBox ("roof", 0, 0, 5) };
    auto record = std::make_unique<evp::sunstudy::StudyRecord> ();
    record->snapshot = snapshot;
    record->snapshotId = snapshot->id;
    record->positions = { 0.0, 0.0, 0.0, 10.0, 0.0, 0.0 };
    record->normals = { 0.0, 0.0, 1.0, 0.0, 0.0, 1.0 };
    record->timestepMinutes = 60;
    record->occluders = evp::sunstudy::BuildSunStudyOccluders (
        *snapshot, evp::sunstudy::kernels::ResolveElementRoles (*snapshot, {}, {}, {}));
    record->traversal = std::make_shared<evp::sunstudy::CpuTraversal> (record->occluders->analysis);
    std::vector<evp::sunstudy::SunStep> steps (4);
    for (size_t index = 0; index < steps.size (); ++index) {
        steps[index].time = evp::sunstudy::TimeOfDay { 6 + int (index), 0 };
        steps[index].direction[2] = 1.0;
        steps[index].altitudeDegrees = 45.0;
    }
    record->series = evp::sunstudy::kernels::SeriesFromSteps (steps, 60);
    evp::sunstudy::StudyInputs inputs;
    inputs.geometryVersion = snapshot->id;
    inputs.sunVersion = record->series.Version ();
    inputs.gridVersion = 1;
    evp::sunstudy::fixture::AttachTestCore (*record, inputs);
    auto& store = evp::sunstudy::SunStudyStore::Get ();
    if (rawRecord != nullptr)
        *rawRecord = record.get ();
    const std::string id = store.Insert (std::move (record));
    if (!advance)
        return id;
    size_t advanced = 0;
    std::string error;
    return store.Advance (id, 4, 1, 0.001, 0.0, advanced, error) ? id : "";
}
} // namespace

TEST (SunStudyHud, DayArcRunsFromFirstSunOnTheLeftOverTheTopToLastSunOnTheRight)
{
    constexpr double pi = 3.14159265358979323846;
    EXPECT_NEAR (SunStudyArcAngle (360, 360, 1080), pi, 1.0e-12);
    EXPECT_NEAR (SunStudyArcAngle (720, 360, 1080), 1.5 * pi, 1.0e-12);
    EXPECT_NEAR (SunStudyArcAngle (1080, 360, 1080), 2.0 * pi, 1.0e-12);
    EXPECT_NEAR (SunStudyArcAngle (0, 360, 1080), pi, 1.0e-12); // clamped, never wrapped
    EXPECT_NEAR (SunStudyArcMinute (-1.0, 0.0, 360, 1080), 360.0, 1.0e-9);
    EXPECT_NEAR (SunStudyArcMinute (0.0, -1.0, 360, 1080), 720.0, 1.0e-9);
    EXPECT_NEAR (SunStudyArcMinute (1.0, 0.0, 360, 1080), 1080.0, 1.0e-9);
    EXPECT_NEAR (SunStudyArcMinute (-1.0, 0.5, 360, 1080), 360.0, 1.0e-9); // below: the nearer end
    EXPECT_NEAR (SunStudyArcMinute (1.0, 0.5, 360, 1080), 1080.0, 1.0e-9);
    evp::sunstudy::PointDay day;
    day.minutes = { 375, 390, 1065 };
    day.hoursPerStep = 0.25;
    double from = 0.0, to = 0.0;
    ASSERT_TRUE (SunStudyDayDomain (day, from, to));
    EXPECT_DOUBLE_EQ (from, 375.0); // non-hour first sun
    EXPECT_DOUBLE_EQ (to, 1080.0);
    EXPECT_FALSE (SunStudyDayDomain (evp::sunstudy::PointDay (), from, to));
}

TEST (SunStudyHud, GroundCompassCaptionNamesTheDisplayedAnalysis)
{
    EXPECT_EQ (SunPathAnalysisCaption (true, "2026-03-21 to 2026-09-23", 20260621, 2027, 1, 1),
               "Analysis period: 2026-03-21 to 2026-09-23");
    EXPECT_EQ (SunPathAnalysisCaption (false, "", 20260621, 2027, 1, 1), "Analysis date: 2026-06-21");
    // Before a result is shown, the preview identifies the run form's date.
    EXPECT_EQ (SunPathAnalysisCaption (false, "", 0, 2027, 1, 2), "Analysis date: 2027-01-02");
    // An empty period label must not hide a valid displayed day.
    EXPECT_EQ (SunPathAnalysisCaption (true, "", 20261221, 2027, 1, 1), "Analysis date: 2026-12-21");
    EXPECT_TRUE (SunPathAnalysisCaption (false, "", 0, 0, 0, 0).empty ());
}

TEST (SunStudyHud, SunPathPreviewScaleIsBoundedAndFinite)
{
    EXPECT_FLOAT_EQ (ClampSunPathScale (0.0f), 0.25f);
    EXPECT_FLOAT_EQ (ClampSunPathScale (0.25f), 0.25f);
    EXPECT_FLOAT_EQ (ClampSunPathScale (2.0f), 2.0f);
    EXPECT_FLOAT_EQ (ClampSunPathScale (4.0f), 4.0f);
    EXPECT_FLOAT_EQ (ClampSunPathScale (8.0f), 4.0f);
    EXPECT_FLOAT_EQ (ClampSunPathScale (std::numeric_limits<float>::quiet_NaN ()), 1.0f);
    EXPECT_FLOAT_EQ (ClampSunPathScale (std::numeric_limits<float>::infinity ()), 1.0f);
}

TEST (SunStudyHud, DraggedSunSnapsToKeyDatesAndSolarNoonOnTheLattice)
{
    // A synthetic lattice: every day, 06:00-18:00 every 10 minutes, highest at 12:00.
    std::vector<geomsrv::sunstudyhud::SunPathGridPoint> grid;
    for (int ordinal = 1; ordinal <= 365; ++ordinal)
        for (int minute = 360; minute <= 1080; minute += 10) {
            geomsrv::sunstudyhud::SunPathGridPoint point;
            point.ordinal = uint16_t (ordinal);
            point.minute = uint16_t (minute);
            const float t = float (minute - 720) / 360.0f;
            point.direction[0] = t;
            point.direction[1] = 0.0f;
            point.direction[2] = 1.0f - t * t;
            grid.push_back (point);
        }
    int month = 0, day = 0;
    SunPathDateOf (SunPathOrdinalOf (6, 21), month, day);
    EXPECT_EQ (month, 6);
    EXPECT_EQ (day, 21);
    EXPECT_EQ (SunPathOrdinalOf (1, 1), 1);
    EXPECT_EQ (SunPathOrdinalOf (12, 31), 365);

    auto pick = SnapSunPathPick (grid, SunPathOrdinalOf (6, 18), 900); // 3 days off, mid-afternoon
    ASSERT_TRUE (pick.valid);
    EXPECT_EQ (pick.month, 6);
    EXPECT_EQ (pick.day, 21);
    ASSERT_NE (pick.snappedDate, nullptr);
    EXPECT_STREQ (pick.snappedDate, "June solstice");
    EXPECT_FALSE (pick.snappedNoon);
    EXPECT_EQ (pick.minute, 900);

    pick = SnapSunPathPick (grid, SunPathOrdinalOf (5, 1), 700); // no key date near; 20 min from noon
    ASSERT_TRUE (pick.valid);
    EXPECT_EQ (pick.snappedDate, nullptr);
    EXPECT_TRUE (pick.snappedNoon);
    EXPECT_EQ (pick.minute, 720);
    EXPECT_EQ (pick.month, 5);

    EXPECT_FALSE (SnapSunPathPick (grid, 100, 1300).valid); // the sun is down then
    EXPECT_NE (SunPathGridAt (grid, 100, 543), nullptr);    // the slider's time on the lattice
    EXPECT_EQ (SunPathGridAt (grid, 100, 300), nullptr);

    float azimuth = 0.0f, altitude = 0.0f;
    const float east[3] = { 0.0f, 0.7071068f, 0.7071068f };
    SunPathAngles (east, azimuth, altitude);
    EXPECT_NEAR (azimuth, 90.0f, 1.0e-3f); // model angle, CCW from +X
    EXPECT_NEAR (altitude, 45.0f, 1.0e-3f);
}

TEST (SunStudyHud, TimeOfDayGradientRunsMorningDayEvening)
{
    EXPECT_EQ (SunStudyTimeOfDayRgba (0), SunStudyTimeOfDayRgba (1440));
    EXPECT_EQ (SunStudyTimeOfDayRgba (360), kAmPmMorningRgba);
    EXPECT_EQ (SunStudyTimeOfDayRgba (720), kSunDiagramDirectRgba);
    EXPECT_NE (SunStudyTimeOfDayRgba (480), SunStudyTimeOfDayRgba (1020));
    EXPECT_STREQ (SunStudyDayPhase (420), "morning");
    EXPECT_STREQ (SunStudyDayPhase (720), "day");
    EXPECT_STREQ (SunStudyDayPhase (1000), "evening");
}

#ifdef TAPIOCA_GEOMETRY_RUST
TEST (SunStudyHud, HoverDayLatchesForPanelAndStationaryPointReadsOnlyOnResultChanges)
{
    auto& store = evp::sunstudy::SunStudyStore::Get ();
    store.Clear ();
    const std::string id = InsertPointDayStudy ();
    ASSERT_FALSE (id.empty ());
    SectionGui gui;
    gui.scene.sunStudy.studyId = id;
    gui.scene.sunStudy.version = 11;
    gui.state.sunReadingState = 1;
    gui.state.sunReadingStudy = id;
    gui.state.sunReadingSample = 1; // open cell, unlike the roof-covered cell 0
    gui.Frame ();
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointDayReads, 1u);
    ASSERT_TRUE (gui.state.sunPointDayReady);
    EXPECT_EQ (gui.state.sunHoverDaySample, 1u);
    EXPECT_EQ (gui.state.sunPointDay.lit, (std::vector<double> { 1.0, 1.0, 1.0, 1.0 }));

    gui.state.sunReadingState = 0; // crossing into the HUD must not erase the preview
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointDayReads, 1u);
    EXPECT_TRUE (gui.state.sunPointDayReady);

    gui.state.sunPointPlaced = true; // a pinned point wins over a different hovered cell
    gui.state.sunPointAt[0] = 0.0;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointDayReads, 2u);
    EXPECT_EQ (gui.state.sunPointDaySamples, (std::vector<size_t> { 0 }));
    EXPECT_EQ (gui.state.sunPointDay.lit, (std::vector<double> { 0.0, 0.0, 0.0, 0.0 }));

    gui.state.sunPointPlaced = false; // removing the pin restores the latched hover preview
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointDayReads, 3u);
    EXPECT_EQ (gui.state.sunPointDaySamples, (std::vector<size_t> { 1 }));
    gui.scene.sunStudy.version = 12; // a new displayed result invalidates the same selection
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointDayReads, 4u);
    store.Clear ();
}
#endif

#ifdef TAPIOCA_GEOMETRY_RUST
TEST (SunStudyHud, CollapsedPointStillLatchesHoverButStaleStudyReadingIsNotRelabelled)
{
    auto& store = evp::sunstudy::SunStudyStore::Get ();
    store.Clear ();
    const std::string id = InsertPointDayStudy ();
    ASSERT_FALSE (id.empty ());
    SectionGui gui;
    gui.scene.sunStudy.studyId = id;
    gui.state.sunReadingState = 1;
    gui.state.sunReadingStudy = id;
    gui.state.sunReadingSample = 1;
    gui.pointOpen = 0;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunHoverDayStudy, id);
    EXPECT_EQ (gui.state.sunHoverDaySample, 1u);
    EXPECT_EQ (gui.state.sunPointDayReads, 0u);
    gui.pointOpen = 1;
    gui.state.sunReadingState = 0;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointDayReads, 1u);
    EXPECT_TRUE (gui.state.sunPointDayReady);

    gui.state.sunReadingState = 1; // a stale reading from the previous displayed study
    gui.state.sunReadingStudy = "another-study";
    gui.state.sunReadingSample = 0;
    gui.scene.sunStudy.studyId = "new-study";
    gui.state.sunHoverDayStudy.clear ();
    gui.state.sunHoverDaySample = SIZE_MAX;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunHoverDaySample, SIZE_MAX);
    EXPECT_FALSE (gui.state.sunPointDayReady && gui.state.sunPointDayStudy == "new-study");
    store.Clear ();
}
#endif

#ifdef TAPIOCA_GEOMETRY_RUST
TEST (SunStudyHud, PointDayRetriesAfterATransientComputingRead)
{
    auto& store = evp::sunstudy::SunStudyStore::Get ();
    store.Clear ();
    evp::sunstudy::StudyRecord* raw = nullptr;
    const std::string id = InsertPointDayStudy (false, &raw);
    ASSERT_FALSE (id.empty ());
    ASSERT_NE (raw, nullptr);
    SectionGui gui;
    gui.scene.sunStudy.studyId = id;
    gui.state.sunReadingState = 1;
    gui.state.sunReadingStudy = id;
    gui.state.sunReadingSample = 1;

    std::unique_lock<std::timed_mutex> hold (raw->sessionMutex);
    size_t advanced = 0;
    std::string advanceError;
    std::thread thread ([&] { store.Advance (id, 4, 1, 0.001, 0.0, advanced, advanceError); });
    evp::sunstudy::PointDay probe;
    std::string error;
    bool computing = false;
    for (int attempt = 0; attempt < 10000; ++attempt) {
        if (!store.PointDayOf (id, { 1 }, probe, error) && error == "computing") {
            computing = true;
            break;
        }
        std::this_thread::yield ();
    }
    if (!computing) {
        hold.unlock ();
        thread.join ();
    }
    ASSERT_TRUE (computing) << error;
    gui.Frame (); // the advancing store refuses; this failed read must not become a cache key
    EXPECT_EQ (gui.state.sunPointDayReads, 1u);
    EXPECT_FALSE (gui.state.sunPointDayReady);
    hold.unlock ();
    thread.join ();
    ASSERT_TRUE (advanceError.empty ()) << advanceError;
    gui.Frame (); // identical selection/version now succeeds after Advance ends
    EXPECT_EQ (gui.state.sunPointDayReads, 2u);
    EXPECT_TRUE (gui.state.sunPointDayReady);
    store.Clear ();
}
#endif

TEST (SunStudyHud, PeriodPointClockKeepsMeanStepsAndExactCellRange)
{
    geomsrv::sunstudyhud::PeriodProfile profile;
    profile.samples = { 0, 1 };
    profile.dayHoursPerStep = { 0.25 };
    profile.dayMinutes = { { 480, 495 } };
    profile.dayStepLit = { { 0.5, 1.0 } };
    profile.dayStepFacing = { { 1.0, 1.0 } };
    profile.dayMinLit = { 0.0 };
    profile.dayMaxLit = { 0.25 };
    const auto day = geomsrv::sunstudyhud::PeriodPointDay (profile, 0);
    EXPECT_EQ (day.samples, 2u);
    EXPECT_EQ (day.lit, (std::vector<double> { 0.5, 1.0 }));
    EXPECT_EQ (day.facing, (std::vector<double> { 1.0, 1.0 }));
    EXPECT_DOUBLE_EQ (day.minDirectHours, 0.0);
    EXPECT_DOUBLE_EQ (day.maxDirectHours, 0.25);
}

TEST (SunStudyHud, DisplayOnlyClockDoesNotMutateAnotherClocksBrush)
{
    SectionGui gui;
    evp::sunstudy::PointDay day;
    day.minutes = { 480 };
    day.lit = day.facing = { 1.0 };
    day.samples = 1;
    ImGui::NewFrame ();
    ImGui::Begin ("season", nullptr, ImGuiWindowFlags_NoSavedSettings);
    gui.state.sunClockBrushActive = true;
    gui.state.sunClockBrushId = 123;
    gui.state.sunClockBrushFrame = ImGui::GetFrameCount () - 1;
    DrawSunStudyDayClock (gui.state, &day, "##displayonly", -1, "", nullptr);
    EXPECT_TRUE (gui.state.sunClockBrushActive);
    EXPECT_EQ (gui.state.sunClockBrushId, 123u);
    ImGui::End ();
    ImGui::Render ();
}

TEST (SunStudyHud, ArcClickSelectsAStepDragSelectsASliceAndOffBarsClears)
{
    SectionGui gui;
    evp::sunstudy::PointDay day;
    day.minutes = { 480, 540 };
    day.lit = { 1.0, 0.0 };
    day.facing = { 1.0, 1.0 };
    day.samples = 1;
    day.hoursPerStep = 1.0; // domain 08:00-10:00
    ImVec2 origin {};
    float width = 0.0f, line = 0.0f;
    int vertices = 0;
    SunStudyClockShown shown { 0.0, 1440.0 };
    const auto frame = [&] (ImVec2 pointer, bool down, SunStudyClockSelection& selection) {
        auto& io = ImGui::GetIO ();
        io.AddMousePosEvent (pointer.x, pointer.y);
        io.AddMouseButtonEvent (0, down);
        ImGui::NewFrame ();
        ImGui::SetNextWindowPos ({ 0, 0 });
        ImGui::SetNextWindowSize ({ 400, 400 });
        ImGui::Begin ("clock", nullptr, ImGuiWindowFlags_NoSavedSettings);
        origin = ImGui::GetCursorScreenPos ();
        width = ImGui::GetContentRegionAvail ().x;
        line = ImGui::GetTextLineHeight ();
        DrawSunStudyDayClock (gui.state, &day, "##testclock", -1, "", &selection, 220.0f, &shown);
        vertices = ImGui::GetWindowDrawList ()->VtxBuffer.Size;
        ImGui::End ();
        ImGui::Render ();
    };
    const auto atMinute = [&] (double minute, float radiusShare = 0.265f) {
        const float size = (std::min) (220.0f, width);
        const ImVec2 centre (origin.x + width * 0.5f, origin.y + size * 0.46f + line * 0.9f);
        const double angle = SunStudyArcAngle (minute, 480.0, 600.0);
        return ImVec2 (centre.x + size * radiusShare * float (std::cos (angle)),
                       centre.y + size * radiusShare * float (std::sin (angle)));
    };
    SunStudyClockSelection selection;
    frame ({ -100, -100 }, false, selection); // establish the chart rectangle
    const int unhoveredVertices = vertices;
    const ImVec2 step = atMinute (570);
    frame (step, false, selection);
    EXPECT_GT (vertices, unhoveredVertices); // the hovered step is outlined immediately
    frame (step, true, selection);
    frame (step, false, selection);
    EXPECT_EQ (selection.step, 1);
    EXPECT_FALSE (selection.slice);
    EXPECT_FALSE (gui.state.sunClockBrushActive);

    // Right to left is a slice too: the arc never wraps.
    const ImVec2 from = atMinute (585), to = atMinute (495);
    frame (from, false, selection);
    frame (from, true, selection);
    frame (to, true, selection);
    frame (to, false, selection);
    EXPECT_EQ (selection.step, -1);
    EXPECT_TRUE (selection.slice);
    EXPECT_NEAR (selection.fromMinute, 495.0, 2.0);
    EXPECT_NEAR (selection.toMinute, 585.0, 2.0);
    EXPECT_FALSE (gui.state.sunClockBrushActive);

    // The committed slice stays drawn without a gesture.
    frame ({ -100, -100 }, false, selection);
    const int plain = vertices;
    shown = { 495.0, 585.0 };
    frame ({ -100, -100 }, false, selection);
    EXPECT_GT (vertices, plain);

    // A click inside the diagram, off the bars, clears it.
    const ImVec2 off = atMinute (540, 0.05f);
    frame (off, false, selection);
    frame (off, true, selection);
    EXPECT_TRUE (selection.clear);
    frame (off, false, selection);
    EXPECT_FALSE (gui.state.sunClockBrushActive);
}

TEST (SunStudyHud, DaySelectionSyncsTheSliderAndClearRestoresTheDay)
{
    SectionGui gui;
    gui.state.sunStepMinutes = { 480, 540, 600, 660 };
    gui.state.sunStep = 0;
    SunStudyClockSelection slice;
    slice.slice = true;
    slice.fromMinute = 530.0;
    slice.toMinute = 650.0;
    ApplySunStudyDaySelection (gui.state, slice);
    EXPECT_EQ (gui.state.sunStep, 1); // the slider moves into the slice
    SunStudyClockSelection inside;
    inside.step = 2;
    ApplySunStudyDaySelection (gui.state, inside);
    EXPECT_FLOAT_EQ (gui.state.sunTimeTo, float (650.0 / 60.0)); // a step inside keeps the slice
    SunStudyClockSelection outside;
    outside.step = 3;
    ApplySunStudyDaySelection (gui.state, outside);
    EXPECT_FLOAT_EQ (gui.state.sunTimeFrom, 0.0f);
    EXPECT_FLOAT_EQ (gui.state.sunTimeTo, 24.0f);
    ApplySunStudyDaySelection (gui.state, slice);
    SunStudyClockSelection clear;
    clear.clear = true;
    ApplySunStudyDaySelection (gui.state, clear);
    EXPECT_FLOAT_EQ (gui.state.sunTimeFrom, 0.0f);
    EXPECT_FLOAT_EQ (gui.state.sunTimeTo, 24.0f);
}

TEST (SunStudyHud, ClockGesturesNeverChangeTheCurrentView)
{
    SectionGui gui;
    for (const int view : { 0, 1, 2, 3, 4, kSunObstructionView }) {
        gui.state.sunView = view;
        gui.state.sunFanInterval = 5;
        SunStudyClockSelection click;
        click.step = 1;
        ApplySunStudyDaySelection (gui.state, click);
        EXPECT_EQ (gui.state.sunView, view);
        EXPECT_EQ (gui.state.sunStep, 1);
        EXPECT_EQ (gui.state.sunFanInterval, 5);
        SunStudyClockSelection slice;
        slice.slice = true;
        slice.fromMinute = 480.0;
        slice.toMinute = 600.0;
        ApplySunStudyDaySelection (gui.state, slice);
        EXPECT_EQ (gui.state.sunView, view);
        EXPECT_EQ (gui.state.sunFanInterval, 5);
        EXPECT_FLOAT_EQ (gui.state.sunTimeFrom, 8.0f);
        EXPECT_FLOAT_EQ (gui.state.sunTimeTo, 10.0f);
    }
}

TEST (SunStudyHud, TimelineLabelsObserveAutomaticAdvanceAndLoopInTheSameFrame)
{
    SectionGui gui;
    int index = 0, observed = -1;
    HudTimeline play;
    play.playing = true;
    play.playedAt = -10.0;
    play.loop = false;
    const auto frame = [&] {
        ImGui::NewFrame ();
        ImGui::SetNextWindowPos ({ 0, 0 });
        ImGui::SetNextWindowSize ({ 400, 200 });
        ImGui::Begin ("timeline", nullptr, ImGuiWindowFlags_NoSavedSettings);
        DrawSunStudyTimeline ("test", index, 0, 2, play, 0.1, [&] {
            observed = index;
            return std::to_string (index);
        });
        ImGui::End ();
        ImGui::Render ();
    };
    frame ();
    EXPECT_EQ (index, 1);
    EXPECT_EQ (observed, 1);
    index = 2;
    play.playing = true;
    play.playedAt = -10.0;
    play.loop = true;
    frame ();
    EXPECT_EQ (index, 0);
    EXPECT_EQ (observed, 0);
}

TEST (SunStudyHud, RealShadowTimelineDrivesExactSunPathAndAutomaticLoop)
{
    ShadowPathGui gui;
    ASSERT_EQ (gui.state.sunStep, 0);
    ASSERT_EQ (gui.state.sunPathMinute, 600);
    const auto expectDirection = [&gui] (const evp::sunstudy::SunStep& expected) {
        ASSERT_TRUE (gui.state.sunPathMarkerValid);
        for (int axis = 0; axis < 3; ++axis)
            EXPECT_FLOAT_EQ (gui.state.sunPathDirection[axis], float (expected.direction[axis]));
    };
    expectDirection (gui.pathDay.steps[0]);
    const std::array<float, 2> earlyMarker { gui.state.sunPathMarker[0], gui.state.sunPathMarker[1] };
    const auto forward = gui.StepForwardButtons ();
    ASSERT_EQ (forward.size (), 1u);
    gui.Click (forward[0]);
    EXPECT_EQ (gui.state.sunStep, 1);
    EXPECT_EQ (gui.state.sunPathSyncSource, SunPathSyncSource::Shadow);
    EXPECT_EQ (gui.state.sunPathMinute, 615);
    expectDirection (gui.pathDay.steps[1]);
    EXPECT_NE ((std::array<float, 2> { gui.state.sunPathMarker[0], gui.state.sunPathMarker[1] }), earlyMarker);
    EXPECT_EQ (gui.state.sunPathDay.year, 2028);
    EXPECT_EQ (gui.state.sunPathDay.month, 2);
    EXPECT_EQ (gui.state.sunPathDay.day, 29);

    const auto playCandidates = tapioca::test::SunStudyTestSmallButtons (gui.windowDraw, "play");
    std::vector<ImVec2> play;
    for (const auto& candidate : playCandidates)
        if (std::abs (candidate.y - forward[0].y) < 0.1f && candidate.x < forward[0].x)
            play.push_back (candidate); // exclude the same-sized 'noon' button above the timeline
    ASSERT_EQ (play.size (), 1u);
    gui.Click (play[0]);
    EXPECT_TRUE (gui.state.sunPlaying);
    EXPECT_EQ (gui.state.sunStep, 1);
    EXPECT_EQ (gui.state.sunPathMinute, 615);
    expectDirection (gui.pathDay.steps[1]);
    gui.state.sunPlayedAt = ImGui::GetTime () - 1.0;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunStep, 0) << "the real player loops from the last step";
    EXPECT_EQ (gui.state.sunPathMinute, 600);
    expectDirection (gui.pathDay.steps[0]);
    EXPECT_EQ ((std::array<float, 2> { gui.state.sunPathMarker[0], gui.state.sunPathMarker[1] }), earlyMarker);
    EXPECT_EQ (gui.state.sunPathSyncSource, SunPathSyncSource::Shadow);
    EXPECT_EQ (tapioca::test::SunStudyTestSubmissions (), 0);
    EXPECT_FALSE (gui.state.sunOverride);
    for (const auto& date : tapioca::test::SunPathTestCaptureDates ())
        EXPECT_EQ (date, (std::array<int, 3> { 2028, 2, 29 }));
}

TEST (SunStudyHud, DetailedPointPlaybackNeedsNoWholeMapDayArchive)
{
    SectionGui gui;
    auto& period = geomsrv::sunstudyhud::s_period;
    period.available = true;
    period.studyId = "sun-1";
    period.representedDays = 3.0;
    period.monthDays[2] = period.monthDays[3] = period.monthDays[4] = 1.0;
    period.siteDaylight[2] = period.siteDaylight[3] = 2.0;
    gui.state.sunPeriodStudyId = "sun-1";
    gui.state.sunPeriodProfile = true;
    gui.state.sunPointPlaced = true;
    gui.state.sunPointSamples = { 0 };
    gui.state.sunPointSamplesFor = "sun-1|0.000";

    auto& profile = *geomsrv::sunstudyhud::s_profile;
    profile.studyId = period.studyId;
    profile.revision = 1;
    auto geometry = std::make_shared<geomsrv::sunstudyhud::SunPathPeriodGeometry> ();
    geometry->studyId = period.studyId;
    geometry->revision = profile.revision;
    geometry->year = 2028;
    gui.state.sunPathPeriod = std::make_shared<geomsrv::sunstudyhud::SunPathPeriodData> (
        geomsrv::sunstudyhud::SunPathPeriodData { geometry, {} });
    profile.samples = { 0 };
    profile.ready = true;
    profile.dayMonth = { 3, 4, 5 };
    profile.dayOfMonth = { 15, 15, 15 };
    profile.dayUp = { 2.0, 2.0, 0.0 };
    profile.dayFacing = { 2.0, 2.0, 0.0 };
    profile.dayLit = { 1.0, 1.0, 0.0 };
    profile.dayHoursPerStep = { 1.0, 1.0, 1.0 };
    profile.dayMinutes = { { 480, 540 }, { 480, 540 }, {} };
    profile.dayStepFacing = { { 1.0, 1.0 }, { 1.0, 1.0 }, {} };
    profile.dayStepLit = { { 1.0, 0.0 }, { 0.0, 1.0 }, {} };

    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayDay, 0);
    EXPECT_EQ (gui.state.sunPointPlayStep, 0);
    gui.state.sunPointPlay.playing = true;
    gui.state.sunPointPlay.playedAt = -10.0;
    gui.state.sunPointPlay.loop = false;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayDay, 0);
    EXPECT_EQ (gui.state.sunPointPlayStep, 1);
    gui.state.sunPointPlay.playing = false;
    gui.state.sunPointPlayMode = 1; // fixed hour
    gui.state.sunPointPlayClock = 540;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayStep, 1);
    gui.state.sunPointPlayClock = 720; // after this two-step day's measured sun
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayStep, -1);
    gui.state.sunPointPlayMode = 2; // day by day
    gui.state.sunPointPlayDay = 1;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayDay, 1);
    EXPECT_EQ (gui.state.sunPointPlayStep, -1);
    gui.state.sunPointPlayMode = 0;
    gui.state.sunPointPlayDay = 2; // a trailing sunless day has no step frame
    gui.state.sunPointPlayStep = 0;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayDay, 1);
    EXPECT_EQ (gui.state.sunPointPlayStep, 1);
    gui.state.sunPointPlayFrom = 500.0; // a clock-brushed slice excludes 08:00, keeps 09:00
    gui.state.sunPointPlayTo = 600.0;
    gui.state.sunPointPlayDay = 0;
    gui.state.sunPointPlayStep = -1;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayDay, 0);
    EXPECT_EQ (gui.state.sunPointPlayStep, 1);
    gui.state.sunPointPlay.playing = true;
    gui.state.sunPointPlay.playedAt = -10.0;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunPointPlayDay, 1);
    EXPECT_EQ (gui.state.sunPointPlayStep, 1);
    EXPECT_FALSE (period.daysKept);
    EXPECT_EQ (geomsrv::sunstudyhud::s_shownView.frame, 0); // the map stayed on its totals
    gui.state.sunPeriodSeasons = true; // display-only small multiples do not alter the map or point selection
    gui.Frame ();
    EXPECT_EQ (geomsrv::sunstudyhud::s_shownView.frame, 0);
    EXPECT_EQ (gui.state.sunPointPlayDay, 1);
    EXPECT_EQ (gui.state.sunPointPlayStep, 1);
}

TEST (SunStudyHud, FreePeriodCacheKeepsTheFrameButRetiresBrowsingAndPlayback)
{
    SectionGui gui;
    auto& status = geomsrv::sunstudyhud::s_status;
    status.stage = "done";
    status.period = true;
    status.studyId = "sun-cache";
    gui.scene.sunStudy.studyId = "sun-cache";
    auto& period = geomsrv::sunstudyhud::s_period;
    period.available = true;
    period.studyId = "sun-cache";
    period.monthDays[3] = 30.0;
    period.siteDaylight[3] = 360.0;
    gui.state.sunPeriodProfile = true;
    gui.state.sunPeriodQuantity = 3;
    gui.state.sunPeriodMonth = 4;
    gui.state.sunPeriodPresetsFor = 3;
    gui.state.sunGradientPreset = "cividis";
    gui.state.sunPeriodPlay.playing = true;
    gui.state.sunPointPlay.playing = true;
    gui.state.sunClockBrushActive = gui.state.sunClockBrushDragged = true;
    gui.state.sunClockBrushId = 42;
    gui.state.sunClockBrushFrame = 10;
    gui.Frame ();
    gui.Frame ();

    // Activate the real SmallButton, wherever the fixed run-result lines put it.
    for (float y = 20; y < 500 && geomsrv::sunstudyhud::s_cacheClears == 0; y += 6)
        for (float x = 20; x < 390 && geomsrv::sunstudyhud::s_cacheClears == 0; x += 12) {
            gui.Frame ({ x, y });
            gui.Frame ({ x, y }, true);
            gui.Frame ({ x, y }, false);
        }
    ASSERT_EQ (geomsrv::sunstudyhud::s_cacheClears, 1);
    EXPECT_EQ (gui.state.sunPeriodStudyId, "sun-cache"); // displayed-period identity survives
    EXPECT_TRUE (gui.state.sunShowsPeriod);
    EXPECT_FALSE (gui.state.sunPeriodProfile);
    EXPECT_FALSE (gui.state.sunPeriodPlay.playing);
    EXPECT_FALSE (gui.state.sunPointPlay.playing);
    EXPECT_FALSE (gui.state.sunClockBrushActive);
    EXPECT_FALSE (gui.state.sunClockBrushDragged);
    EXPECT_EQ (gui.state.sunClockBrushId, 0u);
    EXPECT_EQ (gui.state.sunClockBrushFrame, -1);
    EXPECT_EQ (gui.state.sunPeriodQuantity, 3);
    EXPECT_EQ (gui.state.sunPeriodMonth, 4);
    EXPECT_EQ (gui.state.sunGradientPreset, "cividis");
    EXPECT_EQ (SunLegendUnit (), SunValueUnit::Share);
    gui.Frame ();
    EXPECT_TRUE (gui.state.sunShowsPeriod); // retired frame is not reclassified as a day study
    EXPECT_EQ (gui.state.sunPeriodQuantity, 3);
    EXPECT_EQ (SunLegendUnit (), SunValueUnit::Share);
}

TEST (SunStudyHud, CollapsedSetupStillOffersCancelForManualAndFollowerStages)
{
    for (bool following : { false, true })
        for (const char* stage :
             { "queued", "waiting", "snapshot", "starting", "preparing", "calculating", "displaying", "showing" }) {
            SectionGui gui;
            gui.collapsed = true;
            auto& status = geomsrv::sunstudyhud::s_status;
            status.running = true;
            status.following = following;
            status.stage = stage;
            status.totalSteps = 50;
            status.resolvedSteps = 10;
            gui.Frame ();
            gui.Frame ({ 200, 40 });
            gui.Frame ({ 200, 40 }, true);
            gui.Frame ({ 200, 40 }, false);
            EXPECT_EQ (geomsrv::sunstudyhud::s_cancels, 1) << stage;
            EXPECT_EQ (geomsrv::sunstudyhud::s_submissions, 0);
            EXPECT_TRUE (gui.state.sunRunBusy);
            EXPECT_FALSE (gui.runOpen);
        }
}

TEST (SunStudyHud, CancellingDisablesThePrimaryActionAndAcknowledgementReopensSetup)
{
    SectionGui gui;
    gui.collapsed = true;
    auto& status = geomsrv::sunstudyhud::s_status;
    status.running = status.cancelling = true;
    status.stage = "cancelling";
    gui.Frame ();
    gui.Frame ({ 200, 40 }, true);
    gui.Frame ({ 200, 40 });
    EXPECT_EQ (geomsrv::sunstudyhud::s_cancels, 0);
    EXPECT_EQ (geomsrv::sunstudyhud::s_submissions, 0);
    status.running = status.cancelling = false;
    status.stage = "cancelled";
    gui.Frame ();
    EXPECT_FALSE (gui.state.sunRunBusy);
    EXPECT_TRUE (gui.runOpen);
}

TEST (SunStudyHud, ManualOwnershipAlwaysWinsAndCancelledFollowerProgressIsCleared)
{
    using namespace geomsrv;
    sunstudyhud::Status manual;
    manual.running = true;
    manual.stage = "calculating";
    manual.resolvedSteps = 3;
    manual.totalSteps = 50;
    sunfollow::FollowerStats follower;
    follower.autoFollow = follower.workerBusy = true;
    follower.stage = "preparing";
    follower.totalSteps = 99;
    auto status = sunstudyhud::JobStatusOf (manual, follower);
    EXPECT_FALSE (status.following);
    EXPECT_EQ (status.stage, "calculating");
    EXPECT_EQ (status.totalSteps, 50u);
    manual.running = false;
    status = sunstudyhud::JobStatusOf (manual, follower);
    EXPECT_TRUE (status.following);
    EXPECT_EQ (status.stage, "preparing");
    follower.autoFollow = follower.workerBusy = false;
    follower.paused = true;
    follower.stage = "cancelled";
    status = sunstudyhud::JobStatusOf (manual, follower);
    EXPECT_FALSE (status.running);
    EXPECT_TRUE (status.paused);
    EXPECT_EQ (status.totalSteps, 0u);
}

TEST (SunStudyHud, FailedFollowerOffersRetryRatherThanAnUnendingCancel)
{
    geomsrv::sunfollow::FollowerStats follower;
    follower.autoFollow = follower.dirty = true;
    follower.stage = "failed";
    follower.state = evp::sunstudy::SunStudyFollowState::Failed;
    const auto status = geomsrv::sunstudyhud::JobStatusOf ({}, follower);
    EXPECT_FALSE (status.running);
    EXPECT_EQ (status.stage, "failed");
}

TEST (SunStudyHud, ShadowAndRoleViewsSubmitNoWidgetIdTwice)
{
    // sunView / sunFanInterval for roles, single, morning/evening, fan and obstruction.
    const struct {
        int view, fan, mode;
    } views[] = { { 4, 5, 4 }, { 2, 5, 5 }, { 3, 5, 6 }, { 3, 2, 7 }, { kSunObstructionView, 5, 5 } };
    for (const auto& chosen : views) {
        SectionGui gui;
        gui.state.sunSeenCommandedMode = 0; // the command already seen: the choice stands
        gui.state.sunView = chosen.view;
        gui.state.sunFanInterval = chosen.fan;
        gui.Frame ();
        gui.Frame ();
        size_t hovered = 0;
        for (float y = 8; y < 1300; y += 6)
            for (float x : { 20.0f, 60.0f, 140.0f, 260.0f, 360.0f }) {
                gui.Frame ({ x, y });
                if (gui.context->HoveredId == 0)
                    continue;
                ++hovered;
                gui.Frame ({ x, y });
                EXPECT_LE (gui.context->HoveredIdPreviousFrameItemCount, 1)
                    << "mode " << chosen.mode << " at " << x << ", " << y;
            }
        EXPECT_GT (hovered, 0u) << "mode " << chosen.mode;
    }
}

TEST (SunStudyHud, SmallPeriodArchivesAreKeptSoWholeMapPlayersStayAvailable)
{
    using geomsrv::sunstudyhud::KeepsPeriodDays;
    using geomsrv::sunstudyhud::PeriodArchiveBytes;
    // 96 quarter-hours: 12 bytes a sample and day.
    EXPECT_EQ (PeriodArchiveBytes (1, 1, 0, 24, 15), 12u);
    EXPECT_EQ (PeriodArchiveBytes (0, 365, 0, 24, 15), 0u);
    EXPECT_EQ (PeriodArchiveBytes (10, 10, 8, 8, 15), 0u);
    // A Preview year of a large map is small: the regression this fixes left
    // every whole-year Preview stepping month by month.
    EXPECT_TRUE (KeepsPeriodDays (false, PeriodArchiveBytes (200000, 12, 0, 24, 15)));
    // An every-day year of a modest map fits; a large one needs the checkbox.
    EXPECT_TRUE (KeepsPeriodDays (false, PeriodArchiveBytes (50000, 365, 0, 24, 15)));
    EXPECT_FALSE (KeepsPeriodDays (false, PeriodArchiveBytes (100000, 365, 0, 24, 15)));
    EXPECT_TRUE (KeepsPeriodDays (true, PeriodArchiveBytes (100000, 365, 0, 24, 15)));
    EXPECT_FALSE (KeepsPeriodDays (false, 0));
}

TEST (SunStudyHud, ShadowRunsMergeConsecutiveStepsAndEndAQuantumLater)
{
    const std::vector<uint16_t> minutes = { 480, 495, 510, 525, 540, 555 };
    const std::vector<uint8_t> lit = { 0, 0, 1, 0, 1, 0 };
    const auto runs = SunStudyShadowRuns (lit, minutes, 0, 6, 15);
    ASSERT_EQ (runs.size (), 3u);
    EXPECT_EQ (runs[0].from, 480u);
    EXPECT_EQ (runs[0].to, 510u);
    EXPECT_EQ (runs[2].from, 555u);
    EXPECT_EQ (runs[2].to, 570u);
    EXPECT_EQ (SunStudyShadowTimes (runs, 480, 570), "Shadow 08:00-08:30, 08:45-09:00, 09:15-09:30");
    EXPECT_EQ (SunStudyShadowTimes (runs, 480, 570, 2), "Shadow 08:00-08:30, 08:45-09:00, +1 more");
    // The views' Hours range: only steps in [first, end) count.
    EXPECT_EQ (SunStudyShadowTimes (SunStudyShadowRuns (lit, minutes, 2, 3, 15), 510, 525), "No shadow");
    EXPECT_EQ (SunStudyShadowTimes (SunStudyShadowRuns (lit, minutes, 0, 2, 15), 480, 510),
               "Shadow all of 08:00-08:30");
    EXPECT_EQ (SunStudyShadowedSteps (lit, 0, 3), 2u);
    EXPECT_EQ (SunStudyShadowedSteps (lit, 3, 6), 2u);
    // Fewer flags than steps (a study still converging) never reads past them.
    EXPECT_EQ (SunStudyShadowRuns ({ 0 }, minutes, 0, 6, 15).size (), 1u);
}

TEST (SunStudyHud, WindRoseUsesFileIntervalAndResetsWhenTheWeatherChanges)
{
    using namespace evp::sunstudy;
    geomsrv::archviz::planting::ClimateState climate;
    auto file = std::make_shared<WeatherData> ();
    file->identity.recordsPerHour = 4;
    for (const auto& pair : { std::pair { 0.1, std::nan ("") }, std::pair { 2.0, 360.0 }, std::pair { 2.0, 90.0 },
                              std::pair { 2.0, std::nan ("") } }) {
        WeatherRecord record;
        record.values[size_t (WeatherField::WindSpeed)] = pair.first;
        record.values[size_t (WeatherField::WindDirection)] = pair.second;
        file->records.push_back (record);
    }
    climate.data = file;
    geomsrv::archviz::plantinghud::PrepareWeatherCharts (climate);
    EXPECT_DOUBLE_EQ (climate.calmHours, .25);
    EXPECT_DOUBLE_EQ (climate.windBandHours[0][1], .25);
    EXPECT_DOUBLE_EQ (climate.windBandHours[4][1], .25);
    EXPECT_DOUBLE_EQ (climate.windMissingHours, .25);
    climate.timelineDay = 3;
    climate.data = std::make_shared<const WeatherData> ();
    geomsrv::archviz::plantinghud::PrepareWeatherCharts (climate);
    EXPECT_DOUBLE_EQ (climate.windBandHours[0][1], 0);
    EXPECT_EQ (climate.timelineDay, 0);
}

TEST (SunStudyHud, TheOverlapSwatchIsMorningAndEveningInEqualShares)
{
    // Rounded halves of 0x796AB1 and 0xDF9792: the legend's old 0xAC80A2 to a step.
    EXPECT_EQ (SunStudyAmPmOverlapRgba (kAmPmMorningRgba, kAmPmEveningRgba), 0xAC81A2FFu);
    EXPECT_EQ (SunStudyAmPmOverlapRgba (0xFF000080u, 0x00FF0010u) & 0xffu, 0xffu) << "opaque";
}

// #152: a finished period on screen offers its views; each quantity asks the
// runner once, shares are stretched over the ramp and read as percentages,
// and the colours follow the quantity and come back with it.
TEST (SunStudyHud, APeriodViewAsksOnceAndSharesReadAsPercent)
{
    SectionGui gui;
    auto& status = geomsrv::sunstudyhud::s_status;
    status.stage = "done";
    status.period = true;
    status.studyId = "sun-1";
    auto& period = geomsrv::sunstudyhud::s_period;
    period.available = true;
    period.studyId = "sun-1";
    period.representedDays = 365.0;
    for (int m = 0; m < 12; ++m) {
        period.monthDays[m] = 30.0;
        period.siteDaylight[m] = 30.0 * 12.0;
    }
    period.edges[3] = 2.0;
    gui.Frame ();
    gui.Frame ();
    EXPECT_TRUE (gui.state.sunShowsPeriod);
    EXPECT_EQ (geomsrv::sunstudyhud::s_viewRequests, 0); // the applied view is the default
    const std::string direct = gui.state.sunGradientPreset;

    gui.state.sunPeriodQuantity = 3; // as the Access button does
    gui.state.sunPeriodPresetsFor = 0;
    gui.state.sunGradientPreset = gui.state.sunPeriodPresets[3];
    gui.state.sunPeriodPresetsFor = 3;
    gui.Frame ();
    gui.Frame ();
    EXPECT_EQ (geomsrv::sunstudyhud::s_viewRequests, 1);
    EXPECT_EQ (geomsrv::sunstudyhud::s_shownView.quantity, 3);
    EXPECT_DOUBLE_EQ (geomsrv::sunstudyhud::s_shownView.scale, double (kSunRampTop));
    EXPECT_EQ (SunLegendUnit (), SunValueUnit::Share);
    EXPECT_EQ (SunStudyValueText (5.0), "50%");
    // The screenshot legend's title names what the map shows (#156).
    EXPECT_EQ (gui.state.sunMapTitle, "Sun access, % of possible -- Whole period (365 days)");
    gui.state.sunPeriodMonth = 3;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunMapTitle, "Sun access, % of possible -- March (30 days)");
    gui.state.sunPeriodQuantity = 4;
    gui.state.sunPeriodThreshold = 3;
    gui.Frame ();
    EXPECT_EQ (gui.state.sunMapTitle, "Days with at least 2:00h of direct sun, % of days -- whole period");

    // Leaving the period: hours again, and the direct-sun colours back.
    status.period = false;
    status.studyId = "sun-2";
    period.available = false;
    gui.Frame ();
    gui.Frame ();
    EXPECT_FALSE (gui.state.sunShowsPeriod);
    EXPECT_EQ (SunLegendUnit (), SunValueUnit::Hours);
    EXPECT_TRUE (gui.state.sunMapTitle.empty ());
    EXPECT_EQ (gui.state.sunGradientPreset, direct);
}
