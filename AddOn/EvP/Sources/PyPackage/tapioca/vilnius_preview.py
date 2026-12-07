"""Align Vilnius geometry and preflight each building independently for placement."""

import math
from collections import defaultdict

from .vilnius import SCENES, acquire, lks94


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


def repaired(points):
    """Weld millimetre-grid duplicates, drop collapsed faces and orient a closed shell."""
    vertices, faces, index, seen = [], [], {}, set()
    for i in range(0, len(points), 3):
        face = []
        for point in points[i : i + 3]:
            key = tuple(round(v * 1000) for v in point)
            if key not in index:
                index[key] = len(vertices)
                vertices.append(point)
            face.append(index[key])
        signature = tuple(sorted(face))
        if len(set(face)) == 3 and signature not in seen:
            a, b, c = (vertices[j] for j in face)
            u, v = [tuple(q - p for q, p in zip(end, a, strict=True)) for end in (b, c)]
            normal = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            if math.hypot(*normal) > 1e-10:
                seen.add(signature)
                faces.append(face)
    if not faces:
        return vertices, [], False
    incidence = defaultdict(list)
    for i, face in enumerate(faces):
        for a, b in zip(face, face[1:] + face[:1], strict=True):
            incidence[min(a, b), max(a, b)].append((i, a < b))
    if any(len(pair) != 2 for pair in incidence.values()):
        return vertices, faces, False
    neighbours = defaultdict(list)
    for (a, forward), (b, other) in incidence.values():
        neighbours[a].append((b, forward == other))
        neighbours[b].append((a, forward == other))
    flips, pending = {0: False}, [0]
    while pending:
        i = pending.pop()
        for j, same in neighbours[i]:
            needed = flips[i] ^ same
            if j not in flips:
                flips[j] = needed
                pending.append(j)
            elif flips[j] != needed:
                return vertices, faces, False
    if len(flips) != len(faces):
        return vertices, faces, False
    volumes = []
    for i, face in enumerate(faces):
        if flips[i]:
            face.reverse()
        a, b, c = (vertices[k] for k in face)
        volumes.append(
            a[0] * (b[1] * c[2] - b[2] * c[1]) + a[1] * (b[2] * c[0] - b[0] * c[2]) + a[2] * (b[0] * c[1] - b[1] * c[0])
        )
    volume = math.fsum(volumes)
    if volume < 0:
        for face in faces:
            face.reverse()
    return vertices, faces, abs(volume) > 1e-8


def preview(site, radius, mask, parcels, height_offset):
    centre, local = project_frame(site)
    layers = [name for i, name in enumerate(SCENES) if mask & (1 << i)]
    if not layers and not parcels:
        raise ValueError("Select at least one GIS layer")
    geometry, polygons = acquire(*centre, radius, layers, parcels)
    meshes, lines, mesh_keys, ring_keys, eligible = [], [], [], [], []
    colours = ["B8B8AD", "A8A099", "D6AE71", "A3B5C9", "BAB0CF"]
    for (layer, key), coordinates in geometry.items():
        positions = [local((x, y, z + height_offset)) for x, y, z in coordinates]
        vertices, faces, solid = repaired(positions)
        if not faces:
            continue
        kind = SCENES.index(layer)
        eligible.append(int(solid and kind in (0, 2, 3, 4)))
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
        f"{sum(eligible)} buildings ready to bake; other objects are preview only. "
        "Check height alignment before baking."
    )
    return {
        "layer": "Vilnius context",
        "solid": True,
        "meshes": meshes,
        "polylines": lines,
        "meshKeys": mesh_keys,
        "ringKeys": ring_keys,
        "eligible": eligible,
        "summary": summary,
    }
