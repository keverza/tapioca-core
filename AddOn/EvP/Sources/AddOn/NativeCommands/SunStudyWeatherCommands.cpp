#include "APIEnvir.h"
#include "ACAPinc.h"
#include "NativeCommands/CommandBase.hpp"
#include "NativeCommands/SunStudyCommandsSupport.hpp"
#include "NativeCommands/SunStudyWeatherCommands.hpp"
#include "NativeCommands/SunStudyWeatherSun.hpp"
#include "NativeCommands/SunStudyHudRunner.hpp"
#include "SunStudy/SunStudyWeather.hpp"
#include "SunStudy/SunStudyStore.hpp"

#include <filesystem>
#include <cmath>
#include <vector>

namespace geomsrv {

namespace {

using sunstudysupport::Text;

// ---------------------------------------------------------------------------
// Tapioca.CheckWeatherSun
// ---------------------------------------------------------------------------
class CheckWeatherSunCommand : public MainThreadCommand {
  public:
    GS::String GetName () const override
    {
        return "CheckWeatherSun";
    }

    NativeCommandResult ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const override
    {
        const std::string path = sunstudysupport::ReadString (params, "weatherFile", "");
        if (path.empty ())
            return NativeCommandResult::Failure ("weatherFile is required: an .epw file, or a .zip holding one");
        evp::sunstudy::WeatherData weather;
        std::string error;
        if (!evp::sunstudy::ReadWeatherFile (std::filesystem::u8path (path), weather, error))
            return NativeCommandResult::Failure (Text (error));

        WeatherSunRequest request;
        request.year = sunstudysupport::ReadInt (params, "year", 2026);
        request.recordsPerHour = static_cast<int> (weather.identity.recordsPerHour);
        request.stationOffsetHours = weather.identity.timeZoneHours;
        request.stamps.reserve (weather.records.size ());
        for (const auto& r : weather.records)
            request.stamps.push_back ({ r.month, r.day, r.hour, r.minute });
        // A leap-day record cannot be placed in a common year: drop it, say so.
        size_t leapDays = 0;
        const bool leapYear = request.year % 4 == 0 && (request.year % 100 != 0 || request.year % 400 == 0);
        if (!leapYear) {
            const auto before = request.stamps.size ();
            std::erase_if (request.stamps, [] (const auto& s) { return s.month == 2 && s.day == 29; });
            leapDays = before - request.stamps.size ();
        }

        WeatherSunCapture capture;
        if (!CaptureWeatherSun (request, capture, error))
            return NativeCommandResult::Failure (Text (error));

        GS::ObjectState os;
        os.Add ("station", Text (weather.identity.city + ", " + weather.identity.country));
        os.Add ("sha256", Text (weather.identity.sha256));
        os.Add ("records", (GS::Int32) request.stamps.size ());
        os.Add ("leapDayRecordsDropped", (GS::Int32) leapDays);
        os.Add ("captured", (GS::Int32) (request.stamps.size () - capture.failedCalls));
        os.Add ("failedSunCalls", (GS::Int32) capture.failedCalls);
        os.Add ("compared", (GS::Int32) capture.check.compared);
        os.Add ("meanDeg", capture.check.meanDegrees);
        os.Add ("maxDeg", capture.check.maxDegrees);
        os.Add ("accepted", capture.check.accepted && capture.failedCalls == 0);
        os.Add ("bestTurnDeg", capture.bestTurnDegrees);
        os.Add ("turnSpreadDeg", capture.turnSpreadDegrees);
        os.Add ("latitude", capture.latitude);
        os.Add ("longitude", capture.longitude);
        os.Add ("altitude", capture.altitude);
        os.Add ("northRad", capture.north);
        os.Add ("timeZoneInMinutes", (GS::Int32) capture.timeZoneInMinutes);
        os.Add ("projectSumTime", capture.projectSumTime);
        os.Add ("stationOffsetHours", weather.identity.timeZoneHours);
        os.Add ("assumedRotationRad", capture.rotation);
        return os;
    }
};

class RunElementClimateCommand : public MainThreadCommand {
  public:
    GS::String GetName () const override
    {
        return "RunElementClimate";
    }
    bool NeedsMainThread () const override
    {
        return false;
    }
    NativeCommandResult ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const override
    {
        const auto id = sunstudysupport::ReadString (params, "studyId", "");
        const auto file = sunstudysupport::ReadString (params, "weatherFile", "");
        const int year = sunstudysupport::ReadInt (params, "year", 2026);
        const double threshold = sunstudysupport::ReadDouble (params, "luxThreshold", 10000.0);
        if (id.empty () || file.empty () || !(threshold > 0.0))
            return NativeCommandResult::Failure (
                "a completed surface study, weatherFile and positive lux threshold are required");
        const auto record = evp::sunstudy::SunStudyStore::Get ().CompletedRecord (id);
        if (!record || !record->traversal || (record->sampleGrid.areas.empty () && record->patchGrid.areas.empty ()))
            return NativeCommandResult::Failure ("the study needs completed surface cells and a retained traversal");
        auto weather = std::make_shared<evp::sunstudy::WeatherData> ();
        std::string error;
        if (!evp::sunstudy::ReadWeatherFile (std::filesystem::u8path (file), *weather, error))
            return NativeCommandResult::Failure (Text (error));
        sunstudyhud::RequestPlantingClimate (id, weather, year, threshold);
        GS::ObjectState os;
        os.Add ("studyId", Text (id));
        os.Add ("sha256", Text (weather->identity.sha256));
        return os;
    }
};

class GetElementClimateCommand : public MainThreadCommand {
  public:
    GS::String GetName () const override
    {
        return "GetElementClimate";
    }
    bool NeedsMainThread () const override
    {
        return false;
    }
    NativeCommandResult ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const override
    {
        const auto run = sunstudyhud::CurrentPlantingClimate ();
        const auto id = sunstudysupport::ReadString (params, "studyId", "");
        using State = sunstudyhud::PlantingClimate::State;
        if (id.empty () || id != run.studyId || run.state == State::Idle)
            return NativeCommandResult::Failure ("no retained climate run for this study");
        if (run.state == State::Failed)
            return NativeCommandResult::Failure (Text (run.error));
        const auto record = evp::sunstudy::SunStudyStore::Get ().CompletedRecord (id);
        if (!record || record->storeRevision != run.studyRevision)
            return NativeCommandResult::Failure ("the climate run's study was released or replaced");
        GS::ObjectState os;
        os.Add ("studyId", Text (id));
        os.Add ("sha256", Text (run.weatherSha256));
        os.Add ("year", run.year);
        os.Add ("luxThreshold", run.luxThreshold);
        os.Add ("ready", run.state == State::Ready);
        if (run.state != State::Ready || !run.elements)
            return os;
        os.Add ("station", Text (run.station));
        os.Add ("skyModel", GS::UniString ("Perez 1993, Tregenza 145"));
        os.Add ("comfortModel",
                GS::UniString ("Standing isotropic diffuse, surfaces at air temperature, UTCI v0.002, COST 730"));
        GS::Array<GS::ObjectState> rows;
        for (const auto& [guid, element] : *run.elements)
            for (size_t m = 0; m < 12; ++m) {
                GS::ObjectState row;
                row.Add ("guid", Text (guid));
                row.Add ("month", GS::Int32 (m + 1));
                if (std::isfinite (element.energyKwh[m]))
                    row.Add ("irradiationKwhM2", element.energyKwh[m]);
                if (std::isfinite (element.luxHours[m]))
                    row.Add ("luxHours", element.luxHours[m]);
                if (std::isfinite (element.comfortableHours[m])) {
                    row.Add ("noStressHours", element.comfortableHours[m]);
                    row.Add ("comfortValidHours", element.comfortValidHours[m]);
                    row.Add ("comfortClampedHours", element.comfortClampedHours[m]);
                }
                rows.Push (row);
            }
        os.Add ("elementMonths", rows);
        return os;
    }
};

const NativeCommandRegistration kSunStudyWeatherRegistrations[] = {
    { "RunElementClimate", &MakeRegisteredNativeCommand<RunElementClimateCommand>, false,
      R"json({"type":"object","properties":{"studyId":{"type":"string"},"weatherFile":{"type":"string"},
        "year":{"type":"integer"},"luxThreshold":{"type":"number","exclusiveMinimum":0}},
        "required":["studyId","weatherFile"],"additionalProperties":false})json",
      R"json({"type":"object","properties":{"studyId":{"type":"string"},"sha256":{"type":"string"}},
        "required":["studyId","sha256"],"additionalProperties":false})json" },
    { "GetElementClimate", &MakeRegisteredNativeCommand<GetElementClimateCommand>, false,
      R"json({"type":"object","properties":{"studyId":{"type":"string"}},"required":["studyId"],"additionalProperties":false})json",
      R"json({"type":"object","properties":{"studyId":{"type":"string"},"sha256":{"type":"string"},
        "year":{"type":"integer"},"luxThreshold":{"type":"number"},"ready":{"type":"boolean"},"station":{"type":"string"},
        "skyModel":{"type":"string"},"comfortModel":{"type":"string"},"elementMonths":{"type":"array","items":{"type":"object",
        "properties":{"guid":{"type":"string"},"month":{"type":"integer"},"irradiationKwhM2":{"type":"number"},
        "luxHours":{"type":"number"},"noStressHours":{"type":"number"},"comfortValidHours":{"type":"number"},
        "comfortClampedHours":{"type":"number"}},"required":["guid","month"],"additionalProperties":false}}},
        "required":["studyId","sha256","year","luxThreshold","ready"],"additionalProperties":false})json" },
    { "CheckWeatherSun", &MakeRegisteredNativeCommand<CheckWeatherSunCommand>, false,
      R"json({
            "type":"object",
            "properties":{
                "weatherFile":{"type":"string"},
                "year":{"type":"integer"}
            },
            "additionalProperties":false,
            "required":["weatherFile"]
        })json",
      R"json({
            "type":"object",
            "properties":{
                "station":{"type":"string"},
                "sha256":{"type":"string"},
                "records":{"type":"integer"},
                "leapDayRecordsDropped":{"type":"integer"},
                "captured":{"type":"integer"},
                "failedSunCalls":{"type":"integer"},
                "compared":{"type":"integer"},
                "meanDeg":{"type":"number"},
                "maxDeg":{"type":"number"},
                "accepted":{"type":"boolean"},
                "bestTurnDeg":{"type":"number"},
                "turnSpreadDeg":{"type":"number"},
                "latitude":{"type":"number"},
                "longitude":{"type":"number"},
                "altitude":{"type":"number"},
                "northRad":{"type":"number"},
                "timeZoneInMinutes":{"type":"integer"},
                "projectSumTime":{"type":"boolean"},
                "stationOffsetHours":{"type":"number"},
                "assumedRotationRad":{"type":"number"}
            },
            "additionalProperties":false,
            "required":["records","compared","meanDeg","maxDeg","accepted"]
        })json" },
};

} // namespace

NativeCommandRegistrations GetSunStudyWeatherCommandRegistrations ()
{
    return MakeRegistrationView (kSunStudyWeatherRegistrations);
}

} // namespace geomsrv
