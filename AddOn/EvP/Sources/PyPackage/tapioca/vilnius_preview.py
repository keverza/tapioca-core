"""Align Vilnius geometry and preflight each building independently for placement."""

import math

from .vilnius import SCENES, acquire, lks94
from .vilnius_topology import morph_faces, repaired


def project_frame(site):
    """Map east/north displacements to project XY; never default to a Vilnius site."""
    m = site["survey"]
    crs = site["crs"].lower().replace("-", "").replace(" ", "")
    if "3346" in crs or "lks94" in crs:
        x, y, z = m[3], m[7], m[11]
        det = m[0] * m[5] - m[1] * m[4]
        if abs(det) < 1e-10 or max(abs(m[i]) for i in (2, 6, 8, 9)) > 1e-8 or abs(m[10] - 1) > 1e-8:
            raise ValueError("Unsupported tilted or singular project survey frame")
        xx, xy, yx, yy = m[5] / det, -m[1] / det, -m[4] / det, m[0] / det
    else:
        lon, lat = site["lon"], site["lat"]
        if not (25.00 <= lon <= 25.51 and 54.55 <= lat <= 54.85):
            raise ValueError("Set the Archicad project location in Vilnius or configure an LKS-94 survey point")
        x, y = lks94(lon, lat)
        nx, ny = lks94(lon, lat + 0.00001)
        angle = site["north"] - math.atan2(ny - y, nx - x)
        xx = yy = math.cos(angle)
        yx, xy = math.sin(angle), -math.sin(angle)
        z = site["altitude"]
    if not (550000 < x < 610000 and 6040000 < y < 6090000):
        raise ValueError("Archicad project origin is outside Vilnius coverage")

    def local(point):
        dx, dy = point[0] - x, point[1] - y
        return (xx * dx + xy * dy, yx * dx + yy * dy, point[2] - z)

    return (x, y), local


def preview(site, radius, mask, parcels, height_offset):
    centre, local = project_frame(site)
    layers = [name for i, name in enumerate(SCENES) if mask & (1 << i)]
    if not layers and not parcels:
        raise ValueError("Select at least one GIS layer")
    geometry, polygons = acquire(*centre, radius, layers, parcels)
    meshes, lines, mesh_keys, ring_keys, bake_faces = [], [], [], [], []
    open_objects = 0
    colours = ["B8B8AD", "A8A099", "D6AE71", "A3B5C9", "BAB0CF"]
    for (layer, key), coordinates in geometry.items():
        positions = [local((x, y, z + height_offset)) for x, y, z in coordinates]
        vertices, faces, solid = repaired(positions)
        if not faces:
            continue
        kind = SCENES.index(layer)
        open_objects += not solid
        contours = morph_faces(vertices, faces)
        if len(contours) == len(faces):
            contours = []  # Native placement can use the preview triangles as-is.
        bake_faces.append({"sizes": [len(f) for f in contours], "indices": [v for f in contours for v in f]})
        mesh_keys.append(f"{layer}/{key}")
        meshes.append(
            {
                "points": [v for p in vertices for v in p],
                "indices": [v for f in faces for v in f],
                "style": {"shading": "lit"},
                "color": colours[kind] if kind < len(colours) else "BAA6A1",
            }
        )
    for key, rings in polygons.items():
        for i, ring in enumerate(rings):
            if ring[0] == ring[-1]:
                ring = ring[:-1]
            points = [(*local((p[0], p[1], 0))[:2], site["floorZ"]) for p in ring]
            lines.append(
                {"points": [v for p in points for v in p], "closed": True, "color": "EDB24F", "occlusion": "hide"}
            )
            ring_keys.append(f"parcel/{key}/{i}")
    summary = (
        f"{len(meshes)} objects, {len(polygons)} parcels at {radius} m. "
        f"{len(meshes)} objects ready to bake as Morphs ({open_objects} non-solid). "
        "Check height alignment before baking."
    )
    return {
        "layer": "Vilnius context",
        "solid": True,
        "meshes": meshes,
        "polylines": lines,
        "meshKeys": mesh_keys,
        "ringKeys": ring_keys,
        "eligible": [1] * len(meshes),
        "bakeFaces": bake_faces,
        "summary": summary,
    }
