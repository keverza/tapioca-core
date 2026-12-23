// ⚠️ BOUND BY OVERLAY-INVARIANTS.md -- sixty live runs bought those findings
// and each cost at least one. Composition stays at Present, a resize rebinds
// rather than relearns, and no production path may depend on a diagnostic.
// ArchViz/ModelContentWatch -- see the header.

#include "APIEnvir.h"
#include "ACAPinc.h"

#include "ArchViz/ModelContentWatch.hpp"

#include "ArchViz/ArchVizLog.hpp"
#include "ArchViz/DiligentViewport.hpp"
#include "ArchViz/ExtractionThread.hpp"
#include "ArchViz/ModelWatch.hpp"
#include "Geometry/GeometryExtractor.hpp"
#include "Python/MainThreadGate.hpp"

#include <Model.hpp>
#include <ModelElement.hpp>
#include <ModelMeshBody.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <string>
#include <unordered_map>

namespace geomsrv {
namespace archviz {
namespace modelcontentwatch {

namespace {

Reading Read (const ModelerAPI::Model& model)
{
    Reading reading;
    reading.count = ModelElementCount (model);
    if (reading.count > 0) {
        reading.first = ElementGuidAt (model, 1);
        reading.middle = ElementGuidAt (model, (reading.count + 1) / 2);
        reading.last = ElementGuidAt (model, reading.count);
    }
    return reading;
}

// Ticks between attempts after an acquire failed.
constexpr uint32_t kAcquireBackoffTicks = 8;

// ---- the sweep: the detector (see the header) ---------------------------------
//
// ⚠️ A HIDE THAT KEEPS THE ELEMENT IN THE MODEL'S LIST IS INVISIBLE TO `Read`: three elements
// hidden at 11:45 left the count at 3889 and the sampled GUIDs alone, and only the difference
// generator saw them -- whose poll costs up to 2833 ms of the main thread on that project, so it
// runs every 30 s. The walk sees them: measured 12:30-12:31, ~5.4 ms a walk over 3 ticks, a hide
// seen 12 s and an edit 10 s before the generator reported them.

constexpr double kSweepBudgetMs = 2.0;
// A sweep that found nothing different still says what it cost, this often.
constexpr uint32_t kSweepHeartbeat = 20;

Signatures g_sweepPrevious;
Signatures g_sweepCurrent;
int32_t g_sweepNext = 1; // 1-based, like every ModelerAPI index
int32_t g_sweepCount = 0;
int32_t g_sweepPreviousCount = -1;
double g_sweepMs = 0.0;
double g_sweepTickMaxMs = 0.0;
uint32_t g_sweepTicks = 0;
uint32_t g_sweeps = 0;
// The walk in progress is the first of a model acquired against a kept baseline (`Compare`).
bool g_sweepAcrossModels = false;

std::string SampleOf (const std::vector<std::string>& guids)
{
    std::string sample;
    for (size_t i = 0; i < guids.size () && i < 3; ++i)
        sample += (i > 0 ? " " : "") + guids[i];
    return sample;
}

void FinishSweep ()
{
    ++g_sweeps;
    const SweepDiff diff =
        g_sweepPrevious.empty () ? SweepDiff {} : Compare (g_sweepPrevious, g_sweepCurrent, !g_sweepAcrossModels);
    g_sweepAcrossModels = false;
    const std::vector<std::string>& stamped = diff.stamped;
    const std::vector<std::string>& reshaped = diff.reshaped;
    const bool changed = diff.Any ();
    if (g_sweeps == 1 || changed || g_sweeps % kSweepHeartbeat == 0) {
        char cost[200] = {};
        std::snprintf (cost, sizeof (cost), "%d elements in %.1f ms over %u ticks (at most %.2f ms a tick)",
                       g_sweepCount, g_sweepMs, g_sweepTicks, g_sweepTickMaxMs);
        std::string line = "model watch: content sweep #" + std::to_string (g_sweeps) + ", " + cost;
        if (changed)
            line += "; since the last: change stamp moved on " + std::to_string (stamped.size ()) + " (" +
                    std::to_string (diff.stampedAndReshaped) + " of them reshaped), vertices changed on " +
                    std::to_string (reshaped.size ()) + " (to none " + std::to_string (diff.emptied) + ", from none " +
                    std::to_string (diff.filled) + "), appeared " + std::to_string (diff.appeared.size ()) +
                    ", vanished " + std::to_string (diff.vanished.size ()) + " -- e.g. stamp [" + SampleOf (stamped) +
                    "] vertices [" + SampleOf (reshaped) + "]";
        ArchVizLog (line);
    }
    // ⚠️ AND WHAT DIFFERS IS UPDATED: exactly those elements, or the model when they are many.
    if (changed)
        modelwatch::NoteSweepChange (diff.Changed (), size_t (std::max (g_sweepCount, 0)),
                                     g_sweepPreviousCount >= 0 && g_sweepPreviousCount != g_sweepCount);
    g_sweepPrevious.swap (g_sweepCurrent);
    g_sweepPreviousCount = g_sweepCount;
    g_sweepCurrent.clear ();
}

void SweepTick (const ModelerAPI::Model& model)
{
    if (g_sweepNext == 1) {
        g_sweepCount = model.GetElementCount ();
        g_sweepCurrent.clear ();
        g_sweepCurrent.reserve (size_t (std::max (g_sweepCount, 0)));
        g_sweepMs = 0.0;
        g_sweepTickMaxMs = 0.0;
        g_sweepTicks = 0;
    }
    if (g_sweepCount <= 0 || model.GetElementCount () != g_sweepCount) {
        g_sweepNext = 1; // the content changed under the walk; the next one starts over
        return;
    }
    const auto started = std::chrono::steady_clock::now ();
    double elapsed = 0.0;
    do {
        ModelerAPI::Element element;
        model.GetElement (g_sweepNext, &element);
        Signature signature;
        signature.genId = element.GetGenId ();
        const Int32 bodies = element.GetTessellatedBodyCount ();
        for (Int32 body = 1; body <= bodies; ++body) {
            ModelerAPI::MeshBody mesh;
            element.GetTessellatedBody (body, &mesh);
            signature.vertices += mesh.GetVertexCount ();
        }
        g_sweepCurrent[APIGuidToString (GSGuid2APIGuid (element.GetElemGuid ())).ToCStr ().Get ()] = signature;
        ++g_sweepNext;
        elapsed = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now () - started).count ();
    } while (g_sweepNext <= g_sweepCount && elapsed < kSweepBudgetMs);
    g_sweepMs += elapsed;
    g_sweepTickMaxMs = std::max (g_sweepTickMaxMs, elapsed);
    ++g_sweepTicks;
    if (g_sweepNext > g_sweepCount) {
        FinishSweep ();
        g_sweepNext = 1;
    }
}

ModelerAPI::Model* g_model = nullptr;
Settle g_settle;
uint32_t g_acquireWait = 0;
Stats g_stats;
// What the viewer's scene was last read from, or last sent to be updated to. Outlives the held
// model, not the viewer's session (`StopFollowing`).
std::optional<Reading> g_shown;

// Let the model go and keep what it was compared with.
void DropModel ()
{
    delete g_model; // on the main thread, where it was made
    g_model = nullptr;
    g_stats.elements = -1;
    g_sweepCurrent.clear ();
    g_sweepNext = 1;
}

// ---- the viewer's own ticks ------------------------------------------------------------
constexpr UINT kViewerTickMs = 250; // at most kSweepBudgetMs of each

UINT_PTR g_viewerTimer = 0;
bool g_viewerPosted = false;
uint64_t g_viewerSession = 0; // a job queued before a Stop belongs to no later session
bool g_viewerPostFailed = false;

void ViewerJob (uint64_t session)
{
    if (session != g_viewerSession)
        return;
    g_viewerPosted = false;
    // The overlay's runtime ticks the same watch; and there is nobody to follow for without a
    // viewport (modelwatch stops itself on its next poll).
    if (g_viewerTimer == 0 || modelwatch::HostInputActive () || modelwatch::KeptAlive () ||
        !DiligentViewport::Get ().IsRunning ())
        return;
    API_WindowInfo info = {};
    Tick (ACAPI_Window_GetCurrentWindow (&info) == NoError && info.typeID == APIWind_3DModelID, /*viewer*/ true);
}

void CALLBACK ViewerTimerProc (HWND, UINT, UINT_PTR, DWORD)
{
    // No ACAPI here: a nested host command can pump this timer mid-modification (#181).
    if (g_viewerPosted || g_viewerTimer == 0)
        return;
    GS::UniString error;
    g_viewerPosted =
        evp::MainThreadGate::Get ().PostDeferred ([session = g_viewerSession] () { ViewerJob (session); }, error);
    if (!g_viewerPosted && !g_viewerPostFailed)
        ArchVizLog (std::string ("model watch: could not defer the viewer's content check; later ticks retry -- ") +
                    error.ToCStr ().Get ());
    g_viewerPostFailed = !g_viewerPosted;
}

} // namespace

void FollowViewer ()
{
    if (g_viewerTimer != 0)
        return;
    ++g_viewerSession;
    g_viewerPosted = g_viewerPostFailed = false;
    g_viewerTimer = ::SetTimer (nullptr, 0, kViewerTickMs, ViewerTimerProc);
    if (g_viewerTimer == 0)
        ArchVizLog ("model watch: the content timer could not be set; the viewer will not follow isolation, "
                    "layers or 3D filters. Use Refresh.");
}

void StopFollowing ()
{
    ++g_viewerSession;
    if (g_viewerTimer != 0)
        ::KillTimer (nullptr, g_viewerTimer);
    g_viewerTimer = 0;
    g_viewerPosted = false;
    g_shown.reset ();
    if (!modelwatch::KeptAlive ()) // the overlay's runtime holds the model for itself
        Release ();
}

void NoteExtracted (const ModelerAPI::Model& model)
{
    g_shown = Read (model);
    // With no model held, the kept walk is older than the scene this pass makes.
    if (g_model == nullptr)
        g_sweepPrevious.clear ();
}

void Release ()
{
    DropModel ();
    g_settle.Reset (Reading {});
    // A model taken afresh is compared with nothing: its first sweep is the baseline.
    g_sweepPrevious.clear ();
    g_sweepAcrossModels = false;
    g_sweepPreviousCount = -1;
    g_sweeps = 0;
}

void Tick (bool threeDInFront, bool viewer)
{
    // The runtime itself is reached from host callbacks and nested message pumps.
    // Do not touch even an already-held ModelerAPI model during host input (#181).
    if (modelwatch::HostInputActive ())
        return;
    if (!threeDInFront) {
        if (viewer)
            DropModel ();
        else
            Release ();
        return;
    }
    modelwatch::ServePending ();
    const bool passRunning = ExtractionWorker::Get ().IsRunning ();
    if (g_model == nullptr) {
        // ⚠️ NOT BEFORE A PASS IN FLIGHT HAS ACQUIRED ITS OWN: until then Archicad may still be
        // generating the 3D, and acquiring would wait for it here, on the main thread.
        const std::string phase = passRunning ? ExtractionWorker::Get ().Snapshot ().phase : std::string ();
        if (passRunning && phase != "extracting" && phase != "re-extracting")
            return;
        if (g_acquireWait > 0) {
            --g_acquireWait;
            return;
        }
        ModelerAPI::Model* model = new ModelerAPI::Model ();
        if (!AcquireCurrentModel (*model)) {
            delete model;
            g_acquireWait = kAcquireBackoffTicks;
            return;
        }
        g_model = model;
        const Reading acquired = Read (*g_model);
        // The viewer's baseline is what it last read: the content may have changed while no model
        // was held, and a baseline taken now would call that change the starting point.
        g_settle.Reset (viewer && g_shown ? *g_shown : acquired);
        g_sweepAcrossModels = !g_sweepPrevious.empty ();
        g_stats.elements = acquired.count;
        ++g_stats.acquires;
        return;
    }

    const Reading now = Read (*g_model);
    const int32_t before = g_settle.Baseline ().count;
    if (g_settle.Observe (now)) {
        // ⚠️ THE REVISION MOVES AT ONCE, SO THE CAMERA RE-PINS; WHICH ELEMENTS TO READ IS THE
        // SWEEP'S, a walk later (~1 s) -- unless there is no walk to compare with yet.
        const bool sweepReads = !g_sweepPrevious.empty ();
        ++g_stats.changes;
        ArchVizLog ("model watch: the 3D window's content changed, " + std::to_string (before) + " -> " +
                    std::to_string (now.count) + " elements (isolation, a layer or a filter) -- " +
                    (sweepReads ? std::string ("the content sweep says which")
                                : std::string (passRunning ? "the pass in flight starts again on it"
                                                           : "re-extracting what it shows now")));
        g_stats.elements = now.count;
        g_shown = now;
        // The viewer asks for a full pass even while one runs (it then waits its turn): an update in
        // flight starts again over ITS elements only, and with no walk yet nothing would name the rest.
        modelwatch::NoteContentChanged (/*extract*/ !sweepReads && (viewer || !passRunning));
    }
    // ⚠️ NO FIRST WALK OF A CONTENT STILL SETTLING: it would be the baseline before the change is
    // acted on, and the sweep asked "which" would then compare the new content with itself.
    if (g_sweepPrevious.empty () && now != g_settle.Baseline ())
        return;
    SweepTick (*g_model);
}

Stats Get ()
{
    return g_stats;
}

} // namespace modelcontentwatch
} // namespace archviz
} // namespace geomsrv
