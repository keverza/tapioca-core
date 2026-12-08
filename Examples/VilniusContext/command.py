"""Worker for the native Vision > Analysis > Sun study context section."""

import tapioca
from tapioca.vilnius_preview import preview


@tapioca.command(
    title="Vilnius context",
    category="Analysis",
    description="Fetch the Vilnius GIS selection from Vision.",
    runtime="external",
)
def run(
    ticket: tapioca.Int = 0,
    radius: tapioca.Int = 250,
    mask: tapioca.Int = 1,
    parcels: tapioca.Bool = True,
    height_offset: tapioca.Float = 0.0,
    bake: tapioca.Bool = False,
    layer: tapioca.Text = "",
):
    if not ticket:
        print("Open Vision > Analysis > Sun study > Vilnius 3D context.")
        return
    try:
        if bake:
            result = tapioca.call("Tapioca.BakeVilniusContext", {"ticket": ticket, "layer": layer}).data
            message = f"Created {result['created']} elements on {layer}, floor 0. Preview cleared."
            if result.get("triangleFallbacks"):
                message += f" {result['triangleFallbacks']} Morphs kept triangles where Archicad rejected merged faces."
        else:
            site = tapioca.call("Tapioca.GetVilniusProjectSite").data
            data = preview(site, radius, mask, parcels, height_offset)
            tapioca.call("Tapioca.PublishVilniusContext", dict(data, ticket=ticket))
            return
    except Exception as exc:
        tapioca.call("Tapioca.ReportVilniusContext", {"ticket": ticket, "message": str(exc)})
        raise
    tapioca.call("Tapioca.ReportVilniusContext", {"ticket": ticket, "message": message})
