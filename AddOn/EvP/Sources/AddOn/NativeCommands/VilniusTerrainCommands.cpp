// OVERLAY-INVARIANTS.md: build owning terrain and scene data off the main/render threads.
#include "NativeCommands/VilniusTerrainCommands.hpp"
#include "ArchViz/VilniusContext.hpp"
#include "Edit/EditTerrainBakeSurface.hpp"
#include "Edit/EditTerrainGridSmoothing.hpp"
#include "NativeCommands/CommandUtils.hpp"
#include <algorithm>
#include <cmath>

namespace geomsrv {
namespace city = tapioca::vilnius;
namespace {
std::shared_ptr<const city::TerrainGrid> ReadGrid (const GS::ObjectState& input)
{
    auto grid = std::make_shared<city::TerrainGrid> ();
    GS::Int32 columns = 0, rows = 0;
    input.Get ("columns", columns);
    input.Get ("rows", rows);
    if (columns < 2 || rows < 2 || columns > 100 || rows > 100 || !ReadReals (input, "points", grid->points) ||
        grid->points.size () != size_t (columns) * rows * 3)
        return nullptr;
    grid->columns = columns;
    grid->rows = rows;
    return grid;
}

std::shared_ptr<const city::Terrain> Plan (const std::shared_ptr<const city::TerrainGrid>& grid,
                                           const edit::BakeOptions& options, double smoothing, std::string& error)
{
    const auto points = edit::SmoothTerrainGrid (grid->points, grid->columns, grid->rows, smoothing);
    double lowest = INFINITY, highest = -INFINITY;
    for (size_t i = 0; i < points.size (); i += 3) {
        lowest = std::min (lowest, points[i + 2]);
        highest = std::max (highest, points[i + 2]);
    }
    if ((highest - lowest) / options.interval > 300) {
        error = "Too many terrain contours. Increase the contour interval or reduce the rectangle.";
        return nullptr;
    }
    const auto cols = grid->columns;
    std::vector<uint32_t> indices;
    indices.reserve (size_t (cols - 1) * (grid->rows - 1) * 6);
    for (uint32_t row = 0; row + 1 < grid->rows; ++row)
        for (uint32_t col = 0; col + 1 < cols; ++col) {
            const auto v = row * cols + col;
            indices.insert (indices.end (), { v, v + 1, v + cols + 1, v, v + cols + 1, v + cols });
        }
    auto applied = options;
    edit::BakePlan plan;
    edit::BakeSurface surface;
    for (int attempt = 0;; ++attempt) {
        plan = edit::PlanTerrainBake (points, indices, applied);
        if (!plan.ok) {
            error = plan.error;
            return nullptr;
        }
        if (plan.holes != 0 || plan.points > 24000 || plan.outline.size () > 6000) {
            error = "Terrain contour budget exceeded or the outline is incomplete. Simplify the contours or reduce the "
                    "rectangle.";
            return nullptr;
        }
        if (edit::BakePlanSurface (plan, surface, error))
            break;
        if (applied.tolerance == 0.0 || error.find ("TriangulationConstraint:") == std::string::npos)
            return nullptr;
        // A simplified segment may cut a neighbouring contour on steep ground.
        // Keep more detail until the same constraints can be previewed and baked.
        applied.tolerance = attempt >= 3 || applied.tolerance < 0.02 ? 0.0 : applied.tolerance * 0.5;
    }
    auto terrain = std::make_shared<city::Terrain> ();
    terrain->mesh = edit::TerrainBakePayload (plan, 0.0);
    const auto problems = edit::CheckBakePayload (terrain->mesh);
    if (!problems.empty ()) {
        error = problems.front ();
        return nullptr;
    }
    terrain->grid = grid;
    terrain->sourceKey = "dtm2022/" + std::to_string (points[0]) + "/" + std::to_string (points[1]) + "/" +
                         std::to_string (points[points.size () - 3]) + "/" +
                         std::to_string (points[points.size () - 2]);
    auto& layer = terrain->layer;
    layer.solid = true;
    auto& mesh = layer.meshes.emplace_back ();
    mesh.points = std::move (surface.points);
    mesh.indices = std::move (surface.triangles);
    mesh.rgba = 0x9CAA84FFu;
    mesh.style.shading = archviz::overlaylayers::Shading::Lit;
    const auto add = [&] (const std::vector<edit::Vec3>& vertices, bool closed, uint32_t rgba) {
        auto& line = layer.polylines.emplace_back ();
        for (const auto& p : vertices)
            line.points.insert (line.points.end (), { p.x, p.y, p.z });
        line.closed = closed;
        line.rgba = rgba;
        line.widthPixels = 1.5f;
        line.behind = archviz::overlaylayers::Behind::Hide;
    };
    add (plan.outline, true, 0x537248FFu);
    for (const auto& line : plan.lines)
        add (line.points, line.closed, 0x52654AFFu);
    terrain->summary = " Vilnius 2022 DTM: " + std::to_string (plan.lines.size ()) + " contour lines, " +
                       std::to_string (plan.points) + " of " + std::to_string (plan.traced) + " contour points.";
    if (applied.tolerance < options.tolerance)
        terrain->summary += " Kept extra detail to prevent crossing contours.";
    return terrain;
}
} // namespace

bool PrepareVilniusScene (city::Preview& value)
{
    std::vector<std::shared_ptr<const archviz::overlaylayers::Layer>> layers;
    layers.push_back (std::make_shared<const archviz::overlaylayers::Layer> (value.layer));
    if (value.terrain)
        layers.emplace_back (value.terrain, &value.terrain->layer);
    value.scene = archviz::overlayscene::PrepareScene (layers, nullptr);
    return value.scene.problems.truncated == 0;
}

NativeCommandResult PrepareVilniusTerrain::ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const
{
    int ticket = 0;
    params.Get ("ticket", ticket);
    edit::BakeOptions options;
    double smoothing = city::kDefaultTerrainSmoothing;
    options.preserveOutline = true;
    if (!ReadFiniteNumber (params, "interval", options.interval) ||
        !ReadFiniteNumber (params, "tolerance", options.tolerance) ||
        (params.Contains ("smoothing") && !ReadFiniteNumber (params, "smoothing", smoothing)) || smoothing < 0 ||
        smoothing > city::kMaxTerrainSmoothing)
        return NativeCommandResult::Failure ("Invalid terrain contour settings.");
    GS::ObjectState input;
    const bool downloaded = params.Get ("grid", input);
    std::shared_ptr<const city::Preview> previous;
    {
        std::lock_guard lock (city::mutex);
        if (ticket != city::ticket)
            return NativeCommandResult::Failure ("Terrain request superseded.");
        previous = city::preview.load ();
    }
    const auto grid = downloaded ? ReadGrid (input) : previous && previous->terrain ? previous->terrain->grid : nullptr;
    if (!grid)
        return NativeCommandResult::Failure ("No complete terrain grid. Fetch topography for the rectangle first.");
    std::string error;
    auto terrain = Plan (grid, options, smoothing, error);
    if (!terrain)
        return NativeCommandResult::Failure (GS::UniString (error.c_str (), CC_UTF8));
    std::shared_ptr<city::Preview> updated;
    if (!downloaded) {
        updated = std::make_shared<city::Preview> (*previous);
        updated->ticket = ticket;
        updated->terrain = terrain;
        if (!PrepareVilniusScene (*updated))
            return NativeCommandResult::Failure ("Terrain preview exceeds the renderer budget.");
    }
    std::lock_guard lock (city::mutex);
    if (ticket != city::ticket || (!downloaded && city::preview.load () != previous))
        return NativeCommandResult::Failure ("Terrain request superseded.");
    if (updated) {
        city::status = updated->contextSummary + terrain->summary;
        city::preview.store (std::move (updated));
    }
    else {
        city::pendingTerrain = std::move (terrain);
        city::pendingTerrainTicket = ticket;
    }
    return GS::ObjectState {};
}
NativeCommandRegistrations GetVilniusTerrainCommandRegistrations ()
{
    static const NativeCommandRegistration commands[] = {
        { "PrepareVilniusTerrain", &MakeRegisteredNativeCommand<PrepareVilniusTerrain>, false,
          R"json({"type":"object","properties":{"ticket":{"type":"integer","minimum":1},"interval":{"type":"number","minimum":0.25,"maximum":100},"tolerance":{"type":"number","minimum":0,"maximum":10},"smoothing":{"type":"number","minimum":0,"maximum":24},"grid":{"type":"object","properties":{"columns":{"type":"integer","minimum":2,"maximum":100},"rows":{"type":"integer","minimum":2,"maximum":100},"points":{"type":"array","maxItems":30000,"items":{"type":"number"}}},"required":["columns","rows","points"],"additionalProperties":false}},"required":["ticket","interval","tolerance"],"additionalProperties":false})json",
          R"json({"type":"object","properties":{},"additionalProperties":false})json" }
    };
    return MakeRegistrationView (commands);
}
} // namespace geomsrv
