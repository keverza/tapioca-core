#include "APIEnvir.h"
#include "ACAPinc.h"

#include "ArchViz/ModelWatch.hpp"

#include "ArchViz/ArchVizLog.hpp" // ArchVizLog -- one log for the whole viewer
#include "ArchViz/HudConsole.hpp" // the Debug tab's console: what the user checks when something fails
#include "ArchViz/DiligentViewport.hpp"
#include "ArchViz/ExtractionEnvironment.hpp" // ReadEnvironment, ForgetEnvironmentLog
#include "ArchViz/ExtractionThread.hpp"
#include "ArchViz/ModelContentWatch.hpp" // the held model's element count
#include "ArchViz/ModelStampWalk.hpp"    // the per-edit detector; the 3D generator is the backstop
#include "ArchViz/SceneCmdQueue.hpp"
#include "ArchViz/Dxgi/CameraRecognizer.hpp" // census::NoteModelRevision
#include "ArchViz/Dxgi/HostOccluders.hpp"    // hostocclusion::SetModelRevision
#include "Notify/ModelDiff.hpp"
#include "Notify/ElementChangeJournal.hpp"
#include "Preview/PublicationAdmission.hpp"
#include "Geometry/MeshStore.hpp"
#include "Python/MainThreadGate.hpp"

#include <windows.h>

#include <algorithm>
#include <set>
#include <string>
#include <memory>
#include <vector>

namespace geomsrv {
namespace archviz {
namespace modelwatch {

namespace {

tapioca::sync::ElementChangeJournal& ChangeJournal ()
{
    auto& journal = tapioca::sync::ElementChanges ();
    journal.SetEpoch (tapioca::preview::PublicationState ().Epoch ());
    return journal;
}

// The diff may occupy at most 1/kDutyDivisor of the interval. At 20, a diff
// measuring 40 ms settles the cadence at 800 ms; one measuring 500 ms settles it
// at 10 s. The point is not the constant, it is that the number comes from a
// MEASUREMENT of this project rather than from an assumption about projects.
constexpr int64_t kDutyDivisor = 20;

// However slow the diff turns out to be, stop backing off here: past this the
// viewer is no longer meaningfully following anything and the user should be
// reaching for Refresh instead. Logged when it is hit, so the ceiling explains
// itself rather than looking like the watch having died.
constexpr uint32_t kCeilingMs = 30000;

UINT_PTR gTimer = 0;
uint32_t gFloorMs = 750;
uint32_t gIntervalMs = 0;
bool gCeilingLogged = false;

Stats gStats;

PollDispatch s_dispatch;
std::string s_lastPostError;

void DispatchDeferred (uint64_t generation);

void QueueDeferred ()
{
    const uint64_t generation = s_dispatch.Generation ();
    GS::UniString error;
    if (evp::MainThreadGate::Get ().PostDeferred ([generation] () { DispatchDeferred (generation); }, error)) {
        s_lastPostError.clear ();
        return;
    }

    s_dispatch.PostFailed (generation);
    const std::string message = error.ToCStr ().Get ();
    if (message != s_lastPostError) {
        s_lastPostError = message;
        ArchVizLog ("model watch: could not defer a poll; a later tick will retry -- " + message);
    }
}

void RequestBaseline ()
{
    if (s_dispatch.RequestBaseline ())
        QueueDeferred ();
}

void RequestWatch (bool early)
{
    if (s_dispatch.RequestWatch (early))
        QueueDeferred ();
}

void RequestStamp ()
{
    if (s_dispatch.RequestStamp ())
        QueueDeferred ();
}

void RequestPending ()
{
    if (s_dispatch.RequestPending ())
        QueueDeferred ();
}

// ⚠️ THE WATCH'S OWN BASELINE, never shared with the bus. Polling ADOPTS the
// current state as the next comparison point, so if the viewer and a script
// called `EvP.GetModelDiff` against one baseline, whichever asked first would
// consume the change and the other would see an unchanged model. Notify/ModelDiff
// says the same thing at more length; this is the second consumer that makes it
// true rather than theoretical.
std::unique_ptr<modeldiff::Baseline> gBaseline;

void Rearm (uint32_t intervalMs, bool early = false);

// The early poll (NoteProjectChanged): when the timer will next fire, the regular
// interval to go back to, the burst of events being waited out, when the last
// poll ended, and whether early polls have stopped earning their cost.
int64_t gNextDueMs = 0;
uint32_t gRegularMs = 0;
int64_t gBurstStartMs = 0;
int64_t gLastPollEndMs = 0;
bool gEarlyPending = false;
uint32_t gEarlyMisses = 0;

// The stamp timer (JudgeStamp): the project's modiStamp and selection as last
// adopted, and whether the watch's own extraction ran at the previous tick.
UINT_PTR gStampTimer = 0;
uint64_t gStamp = 0;
bool gStampKnown = false;
std::vector<std::string> gSelection; // sorted element GUIDs
bool gPassLastTick = false;
int64_t gLastPassEndMs = 0;
// The stamp moved, other than by selection, since the last poll (DiffWanted).
bool gStampMovedSincePoll = false;
// The stamp counters at the last hint, for the deltas its log line reports.
uint32_t gHintSelectionOnly = 0;
uint32_t gHintDuringPass = 0;

// ⚠️ TWO DETECTORS, AND WHICH ONE A TICK ASKS IS THE POINT (#97). The element
// stamp walk answers every edit in milliseconds; the 3D generator (gBaseline)
// holds the main thread ~3 s and runs only as the backstop, once the project has
// been still (stampwalk::Backstop3DDue). The cadence follows the walk's cost.
stampwalk::Walker gWalker;
bool gWalkOk = false;         // its baseline was taken; without it the generator stays the detector
int64_t gLast3DMs = 0;        // when the 3D generator last ran
int64_t gLastStampMoveMs = 0; // when the stamp last moved, selection included
bool gMovedSince3D = false;   // a non-selection move since the 3D generator last ran
// What the walk (with its neighbours) already sent since the 3D generator last ran.
std::set<std::string> gWalkedSince3D;

// The selected elements' GUIDs, sorted. MAIN THREAD.
bool ReadSelection (std::vector<std::string>& guids)
{
    API_SelectionInfo info = {};
    GS::Array<API_Neig> neigs;
    const GSErrCode err = ACAPI_Selection_Get (&info, &neigs, false);
    if (info.marquee.coords != nullptr)
        BMKillHandle (reinterpret_cast<GSHandle*> (&info.marquee.coords));
    if (err != NoError && err != APIERR_NOSEL)
        return false;
    guids.clear ();
    for (const API_Neig& neig : neigs)
        guids.push_back (APIGuidToString (neig.guid).ToCStr ().Get ());
    std::sort (guids.begin (), guids.end ());
    guids.erase (std::unique (guids.begin (), guids.end ()), guids.end ());
    return true;
}

// Whether any of `guids` is gone from the project: a delete of the selection.
// Bounded, because a select-all of a large model must not become a header walk.
bool AnyVanished (const std::vector<std::string>& guids)
{
    constexpr size_t kChecked = 256;
    for (size_t i = 0; i < guids.size () && i < kChecked; ++i) {
        API_Elem_Head head = {};
        head.guid = APIGuidFromString (guids[i].c_str ());
        if (ACAPI_Element_GetHeader (&head) != NoError)
            return true;
    }
    return false;
}

bool ReadStamp (uint64_t& stamp)
{
    API_ProjectInfo project;
    if (ACAPI_ProjectOperation_Project (&project) != NoError)
        return false;
    stamp = uint64_t (project.modiStamp);
    return true;
}

// Take the current stamp and selection as the comparison point.
void AdoptStamp ()
{
    gStampKnown = ReadStamp (gStamp);
    if (!ReadSelection (gSelection))
        gSelection.clear ();
}

void NoteHint (const std::string& what);

// Start a fresh single pass. ⚠️ NOT StartLive: with observers off, the live loop
// runs one pass and exits anyway (ExtractionThread's PLAT-RE68 branch), so the
// honest call is the one that says "one pass" — this watch IS the liveness now.
// See `SetKeepAlive`. Main thread, like everything in this file.
bool gKeepAlive = false;
// A change was seen while the worker was busy and still needs extracting.
bool gPendingRefresh = false;
// Elements a busy worker could not take yet, updated one by one once it is free.
std::set<std::string> gPendingElements;
// When the watch last STARTED a full pass, and when it last polled the generator: a large
// change list from a poll that follows such a pass is what that pass already read.
uint64_t gLastFullStartMs = 0;
uint64_t gLastPollMs = 0;
// Elements the content sweep sent to be updated since the generator's last poll.
std::set<std::string> gSweptSincePoll;

bool StartPass ()
{
    if (HostInputActive ()) {
        gPendingRefresh = true;
        RequestPending ();
        return false;
    }
    if (ExtractionWorker::Get ().IsRunning ())
        return false;
    ExtractionWorker::Get ().Start (/*full*/ true);
    gLastFullStartMs = ::GetTickCount64 ();
    gPendingElements.clear (); // a full pass reads them all
    return true;
}

bool StartUpdate (const std::set<std::string>& guids)
{
    if (HostInputActive ()) {
        gPendingElements.insert (guids.begin (), guids.end ());
        RequestPending ();
        return false;
    }
    if (ExtractionWorker::Get ().IsRunning ())
        return false;
    ExtractionWorker::Get ().StartUpdate (guids);
    return true;
}

void PollWatch (bool early)
{
    // ⚠️ A PASS IN FLIGHT DEFERS THE RE-EXTRACTION, NOT THE
    // POLL. Skipping the whole tick was wrong in a way that took three runs to
    // see. The reasoning behind it was sound about GEOMETRY -- the pass already
    // running does observe the newer model, so nothing is lost on screen -- and
    // it was silent about the COUNTER. `geometryEdits` never moved for an edit
    // that arrived while the worker was busy.
    //
    // ⚠️ AND IT MOVES THE MODEL REVISION (`revision`: these edits, and what the 3D window
    // shows -- ModelContentWatch). It is what
    // `hostocclusion::SetModelRevision` publishes and what the camera recognizer
    // compares to decide that an index count moved because the MODEL moved. A
    // missed bump means the recognizer never learns the model changed, which is
    // an intermittent desync that depends on how fast the user edits -- and
    // "sometimes it desyncs, sometimes it does not" is exactly how it was
    // reported.
    //
    // Only `StartPass` joins the worker; `Poll` does not. So the poll runs, the
    // counter moves, and the refresh is remembered for the next tick.
    const bool busy = ExtractionWorker::Get ().IsRunning ();
    if (busy)
        ++gStats.skippedBusy;

    // Nothing to refresh once EVERY consumer has gone. Stops the timer rather
    // than polling ACAPI forever for a scene nobody is looking at.
    //
    // ⚠️ AND THE PORTABLE VIEWPORT IS NOT THE ONLY CONSUMER.
    // Testing only `DiligentViewport::IsRunning` made this tick suicide on its
    // first fire whenever the caller was the injected overlay, which has no such
    // viewport. See `SetKeepAlive`.
    if (!DiligentViewport::Get ().IsRunning () && !gKeepAlive) {
        Stop ();
        return;
    }

    if (gBaseline == nullptr)
        return;

    const int64_t tickMs = int64_t (::GetTickCount64 ());
    const bool backstop = !early && gStampTimer != 0 && gWalkOk &&
                          stampwalk::Backstop3DDue (gMovedSince3D, tickMs - gLastStampMoveMs, tickMs - gLast3DMs);
    if (!backstop &&
        !DiffWanted (early, gStampKnown && gStampTimer != 0, gStampMovedSincePoll, tickMs - gLastPollEndMs)) {
        ++gStats.quietSkips;
        ServePending ();
        return;
    }

    const uint64_t previousPollMs = gLastPollMs;
    gLastPollMs = ::GetTickCount64 ();
    const std::set<std::string> swept = std::move (gSweptSincePoll);
    gSweptSincePoll.clear ();
    // Without the stamp timer there is no idle to wait for, and without a walk
    // baseline nothing to compare: the 3D generator is the only detector, as before #97.
    const bool use3D = backstop || gStampTimer == 0 || !gWalkOk;
    modeldiff::Result diff = use3D ? gBaseline->Poll () : gWalker.Poll ();
    ++gStats.polls;
    gLastPollEndMs = int64_t (::GetTickCount64 ());
    if (use3D) {
        gLast3DMs = gLastPollEndMs;
        gMovedSince3D = false;
    }
    if (backstop) {
        // ⚠️ WHAT THE WALK ALREADY SENT IS DROPPED HERE, BEFORE ANYTHING IS
        // BUMPED. The generator reports every element edited since it last ran;
        // re-sending those would redo their updates, and a capture-stamp bump
        // with no pass behind it breaks the next incremental update's chain
        // (SnapshotAssembly::CanUpdate) into a full re-extraction.
        size_t already = 0;
        for (auto* list : { &diff.created, &diff.modified, &diff.deleted }) {
            const size_t before = list->size ();
            list->erase (std::remove_if (list->begin (), list->end (),
                                         [] (const std::string& guid) { return gWalkedSince3D.count (guid) != 0; }),
                         list->end ());
            already += before - list->size ();
        }
        gWalkedSince3D.clear ();
        ++gStats.backstopPolls;
        gStats.lastBackstopMs = diff.elapsedMs;
        ArchVizLog ("model watch: backstop 3D difference after the project was still, " +
                    std::to_string (diff.elapsedMs) + " ms -- " + std::to_string (already) +
                    " already updated by the stamp walk; missed by it: " + std::to_string (diff.created.size ()) +
                    " new, " + std::to_string (diff.modified.size ()) + " modified, " +
                    std::to_string (diff.deleted.size ()) + " deleted");
    }
    gBurstStartMs = 0;
    // ⚠️ RE-READ AFTER THE DIFF: generating the 3D model for it may move the
    // project's stamp, and that move must not bring the next poll forward.
    AdoptStamp ();
    gStampMovedSincePoll = false;
    const bool found = diff.ok && (!diff.created.empty () || !diff.modified.empty () || !diff.deleted.empty ());
    if (found && diff.created.size () + diff.modified.size () + diff.deleted.size () >
                     tapioca::sync::ElementChangeJournal::Capacity) {
        ChangeJournal ().Invalidate ();
    }
    else if (found) {
        std::set<std::string> changed (diff.created.begin (), diff.created.end ());
        changed.insert (diff.modified.begin (), diff.modified.end ());
        changed.insert (diff.deleted.begin (), diff.deleted.end ());
        // A disappearance from a 3D model can be visibility, not BIM deletion.
        // Publish invalidations; the subscriber resolves existence/fidelity later.
        ChangeJournal ().Record (changed, tapioca::sync::ElementChangeJournal::Unknown);
    }
    if (found)
        gEarlyMisses = 0;
    if (early) {
        ++gStats.earlyPolls;
        if (!found)
            ++gEarlyMisses;
        ArchVizLog (found ? "model watch: the poll brought forward found the edit, " + std::to_string (diff.elapsedMs) +
                                " ms"
                          : "model watch: the poll brought forward found no element change (" +
                                std::to_string (gEarlyMisses) + " in a row); the next one waits " +
                                std::to_string (EarlyPollSpacing (gStats.worstDiffMs, gEarlyMisses)) + " ms");
    }

    if (!diff.ok) {
        ChangeJournal ().Invalidate ();
        // ⚠️ LOGGED ONCE PER DISTINCT MESSAGE, not once per tick. A generator
        // that fails usually keeps failing, and a per-tick log would bury
        // archviz.log under the same line at the poll rate.
        if (gStats.lastError != diff.error) {
            gStats.lastError = diff.error;
            ArchVizLog ("model watch: the difference generator failed -- " + diff.error);
            hudconsole::Warning ("Model", "edits are not followed: " + diff.error);
        }
        return;
    }
    gStats.lastError.clear ();

    // The backstop's cost never sets the cadence: it is not what a tick asks.
    if (!backstop) {
        gStats.lastDiffMs = diff.elapsedMs;
        gStats.worstDiffMs = std::max (gStats.worstDiffMs, diff.elapsedMs);
    }

    // ---- adapt the cadence to what this project actually costs --------------
    // Driven by the WORST poll rather than the last one: the cost varies with
    // what changed, and a cadence set from a cheap tick would be undone by the
    // next expensive one and oscillate.
    const int64_t wanted = std::max<int64_t> (gFloorMs, gStats.worstDiffMs * kDutyDivisor);
    const uint32_t next = (uint32_t) std::min<int64_t> (wanted, kCeilingMs);
    if (next != gIntervalMs) {
        if (next >= kCeilingMs && !gCeilingLogged) {
            gCeilingLogged = true;
            ArchVizLog ("model watch: the difference generator costs " + std::to_string (gStats.worstDiffMs) +
                        " ms on this project, so the watch has backed off to its " + std::to_string (kCeilingMs) +
                        " ms ceiling. Edits will take that long to appear; use Refresh "
                        "for an immediate rebuild.");
        }
        Rearm (next);
    }

    // `firstCall` is the baseline being established, NOT an unchanged model --
    // re-extracting on it would rebuild the scene the viewer has only just built.
    if (diff.firstCall || !diff.AnythingChanged ()) {
        // The walk reports no environment: a hint it found no element for may
        // be the sun or the 3D window settings, which cost four floats to re-read.
        if (early && !use3D && !diff.firstCall) {
            EnvironmentUpload environment;
            if (ReadEnvironment (environment))
                SceneCmdQueue::Get ().PushEnvironment (environment);
        }
        // A refresh deferred by a busy worker is taken as soon as one is free,
        // without waiting for another edit to come along and ask again.
        ServePending ();
        return;
    }

    // ---- an environment-only change is NOT a reason to rebuild the model ----
    //
    // ⚠️ THIS IS THE DIFFERENCE BETWEEN ORBITING AND EDITING, AND ARCHICAD'S
    // GENERATOR DOES NOT MAKE IT FOR US. Its `isEnvironmentChanged` flag rises
    // whenever the 3D window's own projection or sun settings move -- which is
    // every time the user navigates. Treating that as a model change meant a
    // user who did nothing but orbit triggered a FULL re-extraction about twice
    // a second: 37 of them in 100 seconds on the run that found this, each one
    // destroying and recreating every element's vertex, index and side buffers
    // for geometry that was byte-for-byte identical.
    //
    // The environment is four floats and a direction. Reading it here and
    // pushing it is the whole correct response, and it costs no GPU resource at
    // all. ⚠️ MAIN THREAD, IN THE DEFERRED EVENT-LOOP JOB -- that is what makes
    // calling ACAPI from here legal after the host-input check (ExtractionEnvironment.hpp).
    if (diff.created.empty () && diff.modified.empty () && diff.deleted.empty () && diff.environmentChanged) {
        EnvironmentUpload environment;
        if (ReadEnvironment (environment))
            SceneCmdQueue::Get ().PushEnvironment (environment);
        // ⚠️ COUNTED, NOT LOGGED. It happens on every poll during navigation, and
        // a line each would bury the events that matter in the one log the whole
        // viewer shares. ModelWatchState reports the counter.
        ++gStats.environmentOnly;
        return;
    }

    // ⚠️ BUMPED BEFORE THE PASS IS STARTED, AND WHETHER OR NOT IT STARTS. The
    // counter says "Archicad reported an element change", which is true even
    // when an extraction is already running and this tick's refresh is skipped.
    // Tying it to StartPass would lose exactly the edits that arrive during a
    // busy moment -- which is most of them during a drag.
    ++gStats.geometryEdits;
    ++gStats.revision;
    MeshStore::Get ().BumpCaptureStamp ();

    // ⚠️ PUBLISHED HERE, NOT BY A COURIER ON ITS OWN CLOCK.
    // The occluder stamps `publishedRevision` at BeginBatch from the revision it
    // was last told, and it used to be told only by the overlay runtime's tick.
    // The pass that BeginBatch belongs to is started three lines below -- inside
    // this same tick -- so whenever the pass overtook the runtime tick, the batch
    // stamped the PREVIOUS revision and the chain read `model=6 published=5`
    // forever after, one behind and never catching up.
    //
    // ⚠️ AND THE GEOMETRY WAS ALWAYS CORRECT, WHICH IS WHY
    // IT SURVIVED SO LONG. Run 19:45 published `17/21 elements, 4798 triangles`
    // for exactly the edit the counter denied. Nothing was missing from the
    // screen; the only broken thing was the number the regression test reads to
    // decide whether anything is missing. A false FAIL costs as much as a false
    // PASS here, because the next stage of this project uses that test as its
    // oracle -- an oracle that cries wolf cannot referee a renderer migration.
    //
    // The runtime tick still publishes every tick. It is now a BACKSTOP for the
    // case where the watch is not running, not the only path.
    dxgi::hostocclusion::SetModelRevision (gStats.revision);
    dxgi::census::NoteModelRevision (gStats.revision);

    // A few elements are updated by GUID (`RouteChange`): the ones the model holds with
    // geometry are replaced, every other -- deleted, hidden -- removed.
    std::set<std::string> named (diff.created.begin (), diff.created.end ());
    named.insert (diff.modified.begin (), diff.modified.end ());
    named.insert (diff.deleted.begin (), diff.deleted.end ());
    // ⚠️ A LIST NAMING ONLY WHAT THE SWEEP ALREADY UPDATED IS NOT READ AGAIN: the sweep saw the
    // hide and the edit 10-12 s before this poll reported them (12:30-12:31).
    if (!named.empty () && std::includes (swept.begin (), swept.end (), named.begin (), named.end ())) {
        ++gStats.alreadySwept;
        ArchVizLog ("model watch: " + std::to_string (named.size ()) +
                    " changed elements, already updated from the content sweep");
        return;
    }
    const auto published = MeshStore::Get ().Current ();
    // ⚠️ THE WALK NAMES ONLY THE EDITED ELEMENT. What its edit trims or cuts --
    // the host of a moved window, the walls of a moved slab -- keeps its own
    // stamp, so the published elements touching the old and the new box go too.
    size_t neighbours = 0, neighboursDropped = 0;
    if (!use3D) {
        const auto shared = MeshStore::Get ().Shared ();
        if (shared != nullptr) {
            const auto boxes = stampwalk::MeshBoxes (*shared);
            std::vector<stampwalk::Box> changed;
            for (const auto& [guid, box] : boxes)
                if (named.count (guid) != 0)
                    changed.push_back (box);
            for (const std::string& guid : named) {
                stampwalk::Box now;
                if (stampwalk::ElementBox (guid, now))
                    changed.push_back (now);
            }
            const std::vector<std::string> extra = stampwalk::Neighbours (
                changed, boxes, named, stampwalk::kNeighbourToleranceM, stampwalk::kNeighbourCap, neighboursDropped);
            neighbours = extra.size ();
            gStats.neighbourUpdates += uint32_t (neighbours);
            named.insert (extra.begin (), extra.end ());
        }
        gWalkedSince3D.insert (named.begin (), named.end ());
    }
    const auto viewerPass = MeshStore::Get ().Shared ();
    const size_t elements = RouteModelSize (
        modelcontentwatch::Get ().elements,
        PublishedMeshCount (viewerPass != nullptr, viewerPass != nullptr ? viewerPass->meshes.size () : 0,
                            published != nullptr, published != nullptr ? published->meshes.size () : 0));
    const Route route = RouteChange (named.size (), elements, gLastFullStartMs, previousPollMs);
    if (route == Route::Update) {
        gPendingElements.insert (named.begin (), named.end ());
        // The storey cut is a union over the whole model: with slices shown, a full pass follows.
        if (ExtractionWorker::Get ().StorySlicesWanted ())
            gPendingRefresh = true;
        if (StartUpdate (gPendingElements)) {
            ++gStats.refreshes;
            ArchVizLog ("model watch: updating " + std::to_string (gPendingElements.size ()) + " elements -- " +
                        std::to_string (diff.created.size ()) + " new, " + std::to_string (diff.modified.size ()) +
                        " modified, " + std::to_string (diff.deleted.size ()) + " deleted, " +
                        std::to_string (neighbours) + " touching" +
                        (neighboursDropped > 0
                             ? " (" + std::to_string (neighboursDropped) + " more left to the backstop)"
                             : std::string ()) +
                        (use3D ? " [3D difference]"
                               : " [stamp walk, " + std::to_string (diff.elapsedMs) + " ms: list " +
                                     std::to_string (gWalker.ListMs ()) + ", headers " +
                                     std::to_string (gWalker.HeaderMs ()) + "]"));
            gPendingElements.clear ();
        }
        return;
    }
    if (route == Route::AlreadyRead) {
        ArchVizLog ("model watch: " + std::to_string (named.size ()) +
                    " changed elements, already read by the full pass started " +
                    std::to_string (::GetTickCount64 () - gLastFullStartMs) + " ms ago");
        return;
    }

    // ⚠️ AND IF THE PASS CANNOT START, REMEMBER IT. Waiting
    // for the NEXT change would leave this one unextracted indefinitely on a
    // model nobody touches again.
    gPendingRefresh = true;

    if (StartPass ()) {
        gPendingRefresh = false;
        ++gStats.refreshes;
        ArchVizLog ("model watch: re-extracting -- " + std::to_string (diff.created.size ()) + " new, " +
                    std::to_string (diff.modified.size ()) + " modified, " + std::to_string (diff.deleted.size ()) +
                    " deleted" + (diff.environmentChanged ? ", environment changed" : ""));
    }
}

void CALLBACK WatchTimerProc (HWND, UINT, UINT_PTR, DWORD)
{
    // ⚠️ AN EARLY ARM IS ONE SHOT. SetTimer repeats, so the regular period goes
    // back FIRST, before a deferred or blocked poll could leave the watch polling
    // at the early delay.
    const bool early = gEarlyPending;
    if (early) {
        gEarlyPending = false;
        Rearm (gRegularMs);
    }
    // ⚠️ SETTIMER REPEATS WITHOUT REARM, SO THE NEXT DUE TIME MOVES HERE. Set
    // only by Rearm, it went stale after the first period, every hint computed
    // "due now, not now" and left the timer alone: on 2026-10-31 each hint was
    // logged and every edit still waited for the 30 s tick.
    else
        gNextDueMs = int64_t (::GetTickCount64 ()) + gIntervalMs;

    // No ACAPI here: a nested host command can pump this timer mid-modification.
    RequestWatch (early);
}

void Rearm (uint32_t intervalMs, bool early)
{
    if (gTimer != 0)
        ::KillTimer (nullptr, gTimer);
    gTimer = ::SetTimer (nullptr, 0, intervalMs, WatchTimerProc);
    if (gTimer == 0) {
        ArchVizLog ("model watch: SetTimer failed; the viewer will not follow edits. "
                    "Use Refresh to rebuild it by hand.");
        hudconsole::Error ("Model", "edits will not be followed (no timer): refresh by hand");
        gStats.running = false;
        ChangeJournal ().SetActive (false);
        return;
    }
    gIntervalMs = intervalMs;
    gNextDueMs = int64_t (::GetTickCount64 ()) + intervalMs;
    gEarlyPending = early;
    if (!early) {
        gRegularMs = intervalMs;
        gStats.intervalMs = intervalMs;
    }
    gStats.running = true;
    ChangeJournal ().SetActive (true);
}

void PollStamp ()
{
    if (gTimer == 0 || gBaseline == nullptr)
        return;
    const bool pass = ExtractionWorker::Get ().IsRunning ();
    const int64_t now = int64_t (::GetTickCount64 ());
    if (gPassLastTick && !pass)
        gLastPassEndMs = now;
    const bool ownWork = pass || gPassLastTick || (gLastPassEndMs != 0 && now - gLastPassEndMs < kOwnWorkSettleMs);
    gPassLastTick = pass;
    uint64_t stamp = 0;
    if (!ReadStamp (stamp))
        return;
    const bool moved = gStampKnown && stamp != gStamp;
    if (!moved) {
        gStamp = stamp;
        gStampKnown = true;
        return;
    }
    ++gStats.stampChanges;
    gLastStampMoveMs = now;
    std::vector<std::string> selection;
    const bool selectionRead = ReadSelection (selection);
    const bool selectionChanged = selectionRead && selection != gSelection;
    const StampVerdict verdict =
        JudgeStamp (moved, ownWork, selectionChanged, selectionChanged && AnyVanished (gSelection));
    gStamp = stamp;
    if (selectionRead)
        gSelection = std::move (selection);
    switch (verdict) {
        case StampVerdict::DuringPass:
            ++gStats.stampDuringPass;
            gStampMovedSincePoll = gMovedSince3D = true;
            break;
        case StampVerdict::SelectionOnly:
            ++gStats.stampSelectionOnly;
            break;
        case StampVerdict::Hint: {
            ++gStats.stampHints;
            gStampMovedSincePoll = gMovedSince3D = true;
            // Deltas since the previous hint (OVERLAY-INVARIANTS section 7), so a
            // live log shows what the filter dropped between two edits.
            NoteHint ("project stamp moved (since the last hint: " +
                      std::to_string (gStats.stampSelectionOnly - gHintSelectionOnly) + " selection-only, " +
                      std::to_string (gStats.stampDuringPass - gHintDuringPass) + " during a pass)");
            gHintSelectionOnly = gStats.stampSelectionOnly;
            gHintDuringPass = gStats.stampDuringPass;
            break;
        }
        case StampVerdict::Unchanged:
            break;
    }
}

void CALLBACK StampTimerProc (HWND, UINT, UINT_PTR, DWORD)
{
    if (gTimer == 0 || gBaseline == nullptr)
        return;
    RequestStamp ();
}

// Bring the next poll forward for a hint (`what`, logged once per burst).
void NoteHint (const std::string& what)
{
    if (gTimer == 0 || gBaseline == nullptr)
        return;
    const int64_t now = int64_t (::GetTickCount64 ());
    const bool first = gBurstStartMs == 0;
    if (first)
        gBurstStartMs = now;
    const int64_t due = EarlyPollDue (now, gBurstStartMs, gLastPollEndMs, gNextDueMs,
                                      EarlyPollSpacing (gStats.worstDiffMs, gEarlyMisses));
    if (first)
        ArchVizLog ("model watch: " + what + " -- polling in " + std::to_string ((std::max<int64_t>) (0, due - now)) +
                    " ms, not " + std::to_string ((std::max<int64_t>) (0, gNextDueMs - now)) + " ms");
    if (due >= gNextDueMs)
        return;
    Rearm (uint32_t ((std::max<int64_t>) (1, due - now)), /*early*/ true);
}

void EstablishBaseline ()
{
    // Establish the baseline before the first regular tick, so opening the viewer
    // is not a blind spot. This runs deferred like every other host read.
    const modeldiff::Result first = gBaseline->Poll ();
    if (!first.ok) {
        gStats.lastError = first.error;
        ArchVizLog ("model watch: could not establish a baseline -- " + first.error);
        hudconsole::Warning ("Model", "edits may not be followed: " + first.error);
    }
    else {
        gStats.lastDiffMs = first.elapsedMs;
        gStats.worstDiffMs = first.elapsedMs;
        gLastPollEndMs = gLast3DMs = int64_t (::GetTickCount64 ()); // the baseline is a poll (DiffWanted)
        ArchVizLog ("model watch: armed, polling every " + std::to_string (gIntervalMs) + " ms (baseline took " +
                    std::to_string (first.elapsedMs) +
                    " ms). "
                    "No observers are attached and nothing is written to the project.");
    }
    // The per-edit detector's baseline. ⚠️ ITS COST, NOT THE 3D GENERATOR'S, SETS
    // THE CADENCE from here on, so the interval goes back to the floor.
    const modeldiff::Result walked = gWalker.Poll ();
    gWalkOk = walked.ok;
    if (walked.ok) {
        gStats.lastDiffMs = gStats.worstDiffMs = walked.elapsedMs;
        Rearm (
            (uint32_t) std::min<int64_t> (std::max<int64_t> (gFloorMs, walked.elapsedMs * kDutyDivisor), kCeilingMs));
        ArchVizLog ("model watch: the element stamp walk takes " + std::to_string (walked.elapsedMs) + " ms (list " +
                    std::to_string (gWalker.ListMs ()) + ", headers " + std::to_string (gWalker.HeaderMs ()) +
                    ") over " + std::to_string (gWalker.Count ()) + " elements; it detects edits, polling every " +
                    std::to_string (gIntervalMs) +
                    " ms while the project stamp moves, and the 3D difference runs once the project is still");
    }
    else
        ArchVizLog ("model watch: the element stamp walk failed (" + walked.error +
                    "); the 3D difference stays the detector");
    // The hint: the project's stamp, read every kStampPollMs (JudgeStamp).
    AdoptStamp ();
    if (gStampTimer != 0)
        ::KillTimer (nullptr, gStampTimer);
    gStampTimer = ::SetTimer (nullptr, 0, kStampPollMs, StampTimerProc);
    if (gStampTimer == 0)
        ArchVizLog ("model watch: the stamp timer could not be set; edits follow the regular cadence only.");
}

void DispatchDeferred (uint64_t generation)
{
    const PollWork work = s_dispatch.Take (generation);
    if (!work.Any ())
        return;

    // The baseline already includes a stamp adoption and an element walk. A timer
    // coalesced into it would only read the same unchanged state a second time.
    if (work.baseline) {
        EstablishBaseline ();
        if (generation != s_dispatch.Generation ())
            return;
    }
    if (!work.baseline && work.stamp) {
        if (HostInputActive ())
            RequestStamp ();
        else
            PollStamp ();
    }
    if (generation != s_dispatch.Generation ())
        return;
    if (!work.baseline && work.watch) {
        if (HostInputActive ())
            RequestWatch (work.early);
        else
            PollWatch (work.early);
    }
    if (generation != s_dispatch.Generation ())
        return;
    if (work.pending) {
        if (HostInputActive ())
            RequestPending ();
        else
            ServePending ();
    }
}

} // namespace

void SetHostInputActive (bool active)
{
    const bool changed = s_dispatch.HostInputActive () != active;
    const bool hadPending = s_dispatch.HasPending ();
    const bool post = s_dispatch.SetHostInputActive (active);
    if (changed && (gTimer != 0 || hadPending)) {
        ArchVizLog (active       ? "model watch: host input began; host reads and extraction starts are suspended"
                    : hadPending ? "model watch: host input ended; running one coalesced catch-up"
                                 : "model watch: host input ended; no poll is due");
    }
    if (post)
        QueueDeferred ();
}

bool HostInputActive ()
{
    return s_dispatch.HostInputActive ();
}

bool Start (uint32_t floorMs)
{
    // Invalidate a job left by a previous arm before replacing its baseline.
    s_dispatch.Cancel ();
    MeshStore::Get ().SetCaptureActive (true);
    gFloorMs = std::max<uint32_t> (floorMs, 100);

    // ⚠️ A FRESH BASELINE ON EVERY ARM. A baseline left over from a previous
    // session would make the first tick report every edit made while the viewer
    // was closed as if it had just happened -- a full re-extraction of a scene
    // that was correct when it was built.
    gBaseline = std::make_unique<modeldiff::Baseline> (modeldiff::Scope::Model);
    gStats = Stats {};
    gBurstStartMs = gLastPollEndMs = 0;
    gEarlyPending = false;
    gEarlyMisses = 0;
    gCeilingLogged = false;
    gPassLastTick = gStampMovedSincePoll = gMovedSince3D = false;
    gLastPassEndMs = gLastStampMoveMs = 0;
    gHintSelectionOnly = gHintDuringPass = 0;
    gWalker.Clear ();
    gWalkedSince3D.clear ();
    // The sun's log is deduplicated across reads, and its memory of what it last
    // wrote is session state like the baseline beside it. See the header.
    ForgetEnvironmentLog ();

    Rearm (gFloorMs);
    if (!gStats.running) {
        MeshStore::Get ().SetCaptureActive (false);
        return false;
    }

    // Even the initial reads wait for the current host callback to return. If
    // host input is active, the dispatcher holds this baseline until input ends.
    RequestBaseline ();
    modelcontentwatch::FollowViewer ();
    return true;
}

void SetKeepAlive (bool keepAlive)
{
    gKeepAlive = keepAlive;
}

bool KeptAlive ()
{
    return gKeepAlive;
}

void Stop ()
{
    // The event-loop command may already be queued; its generation now fails.
    s_dispatch.Cancel ();
    modelcontentwatch::StopFollowing ();
    MeshStore::Get ().SetCaptureActive (false);
    if (gTimer != 0) {
        ::KillTimer (nullptr, gTimer);
        gTimer = 0;
    }
    if (gStampTimer != 0) {
        ::KillTimer (nullptr, gStampTimer);
        gStampTimer = 0;
    }
    gStampKnown = false;
    gSelection.clear ();
    gPassLastTick = gStampMovedSincePoll = gMovedSince3D = false;
    gLastPassEndMs = gLastStampMoveMs = 0;
    gWalker.Clear ();
    gWalkOk = false;
    gWalkedSince3D.clear ();
    gBaseline.reset ();
    gIntervalMs = 0;
    gStats.running = false;
    ChangeJournal ().SetActive (false);
    gStats.intervalMs = 0;
}

bool RefreshNow ()
{
    MeshStore::Get ().BumpCaptureStamp ();
    if (!StartPass ())
        return false;
    ++gStats.refreshes;
    // ⚠️ RE-BASELINE TOO. Without this the next tick reports everything that
    // changed before the manual refresh as still outstanding, and immediately
    // re-extracts the model that was just rebuilt.
    if (gBaseline != nullptr) {
        gBaseline->Poll (/*reset*/ true);
        gWalkOk = gWalker.Poll (/*reset*/ true).ok;
        gLast3DMs = int64_t (::GetTickCount64 ());
        gMovedSince3D = false;
        gWalkedSince3D.clear ();
    }
    ArchVizLog ("model watch: manual refresh -- re-extracting the whole model.");
    return true;
}

void NoteProjectChanged (int32_t cause)
{
    ++gStats.projectChanges;
    NoteHint ("project database changed (cause " + std::to_string (cause) + ")");
}

void ServePending ()
{
    if (HostInputActive ()) {
        if (gPendingRefresh || !gPendingElements.empty ())
            RequestPending ();
        return;
    }
    if (ExtractionWorker::Get ().IsRunning ())
        return;
    if (gPendingRefresh) {
        if (StartPass ()) {
            gPendingRefresh = false;
            ++gStats.refreshes;
            ArchVizLog ("model watch: re-extracting a change that arrived while the "
                        "previous pass was still running");
        }
        return;
    }
    if (!gPendingElements.empty () && StartUpdate (gPendingElements)) {
        ++gStats.refreshes;
        ArchVizLog ("model watch: updating " + std::to_string (gPendingElements.size ()) +
                    " elements that changed while a pass was running");
        gPendingElements.clear ();
    }
}

void NoteContentChanged (bool extract)
{
    ChangeJournal ().Invalidate ();
    ++gStats.contentChanges;
    ++gStats.revision;
    MeshStore::Get ().BumpCaptureStamp ();
    dxgi::hostocclusion::SetModelRevision (gStats.revision);
    dxgi::census::NoteModelRevision (gStats.revision);
    if (!extract)
        return;
    if (StartPass ())
        ++gStats.refreshes;
    else
        gPendingRefresh = true;
}

void NoteSweepChange (const std::set<std::string>& changed, size_t elements, bool countChanged)
{
    ChangeJournal ().Record (changed, tapioca::sync::ElementChangeJournal::Unknown);
    ++gStats.sweepChanges;
    ++gStats.revision;
    MeshStore::Get ().BumpCaptureStamp ();
    dxgi::hostocclusion::SetModelRevision (gStats.revision);
    dxgi::census::NoteModelRevision (gStats.revision);
    gSweptSincePoll.insert (changed.begin (), changed.end ());
    const bool passRunning = ExtractionWorker::Get ().IsRunning ();
    if (RouteChange (changed.size (), elements, 0, 0) == Route::Update) {
        gPendingElements.insert (changed.begin (), changed.end ());
        // The storey cut is a union over the whole model: with slices shown, a full pass follows.
        if (ExtractionWorker::Get ().StorySlicesWanted ())
            gPendingRefresh = true;
        if (StartUpdate (gPendingElements)) {
            ++gStats.refreshes;
            ArchVizLog ("model watch: the content sweep saw " + std::to_string (changed.size ()) +
                        " elements change -- updating " + std::to_string (gPendingElements.size ()));
            gPendingElements.clear ();
        }
        else {
            ArchVizLog ("model watch: the content sweep saw " + std::to_string (changed.size ()) +
                        " elements change -- updating them once the pass in flight ends");
        }
        return;
    }
    if (passRunning && countChanged) {
        ArchVizLog ("model watch: the content sweep saw " + std::to_string (changed.size ()) +
                    " elements change -- the pass in flight starts again on the model");
        return;
    }
    gPendingRefresh = true;
    if (StartPass ()) {
        gPendingRefresh = false;
        ++gStats.refreshes;
        ArchVizLog ("model watch: the content sweep saw " + std::to_string (changed.size ()) +
                    " elements change -- re-extracting the model");
    }
}

Stats Get ()
{
    return gStats;
}

uint64_t CaptureStamp ()
{
    return MeshStore::Get ().CaptureStamp ();
}

} // namespace modelwatch
} // namespace archviz
} // namespace geomsrv
