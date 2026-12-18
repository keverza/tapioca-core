"""Worker for the native Vision > Analysis > Sun study context section."""

import tapioca
from tapioca.vilnius_preview import preview
from tapioca.vilnius_terrain import terrain_grid


@tapioca.command(
    title="Vilnius context",
    category="Analysis",
    description="Fetch the Vilnius GIS selection from Vision.",
    runtime="external",
)
def run(
    ticket: tapioca.Int = 0,
    mask: tapioca.Int = 1,
    parcels: tapioca.Bool = True,
    height_offset: tapioca.Float = 0.0,
    bake: tapioca.Bool = False,
    layer: tapioca.Text = "",
    min_x: tapioca.Float = -250.0,
    min_y: tapioca.Float = -250.0,
    max_x: tapioca.Float = 250.0,
    max_y: tapioca.Float = 250.0,
    topography: tapioca.Bool = False,
    replan: tapioca.Bool = False,
    contour_interval: tapioca.Float = 1.0,
    contour_tolerance: tapioca.Float = 0.15,
    terrain_smoothing: tapioca.Float = 6.0,
):
    if not ticket:
        print("Open Vision > Analysis > Sun study > Vilnius 3D context.")
        return
    try:
        terrain_params = {
            "ticket": ticket,
            "interval": contour_interval,
            "tolerance": contour_tolerance,
            "smoothing": terrain_smoothing,
        }
        if bake:
            result = tapioca.call("Tapioca.BakeVilniusContext", {"ticket": ticket, "layer": layer}).data
            message = f"Created {result['created']} elements on {layer}, floor 0. Preview cleared."
            if result.get("triangleFallbacks"):
                message += f" {result['triangleFallbacks']} Morphs kept triangles where Archicad rejected merged faces."
        elif replan:
            tapioca.call("Tapioca.PrepareVilniusTerrain", terrain_params)
            return
        else:
            site = tapioca.call("Tapioca.GetVilniusProjectSite").data
            bounds = (min_x, min_y, max_x, max_y)
            data = preview(site, bounds, mask, parcels, height_offset, terrain=topography)
            if topography:
                grid = terrain_grid(site, bounds, height_offset)
                tapioca.call("Tapioca.PrepareVilniusTerrain", dict(terrain_params, grid=grid))
            tapioca.call("Tapioca.PublishVilniusContext", dict(data, ticket=ticket))
            return
    except Exception as exc:
        tapioca.call("Tapioca.ReportVilniusContext", {"ticket": ticket, "message": str(exc)})
        raise
    tapioca.call("Tapioca.ReportVilniusContext", {"ticket": ticket, "message": message})
