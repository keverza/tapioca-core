"""Bounded Vilnius building and registered-parcel acquisition in LKS-94 metres.

Building Z values remain in the provider's elevation frame. Callers must align
them to the project separately; the scene service does not specify a datum.
"""

import json
import math
import struct
from urllib.parse import urlencode
from urllib.request import Request, urlopen

BUILDINGS = "https://opencity.idvilnius.lt/server/rest/services/Hosted/Pastatai_3D/SceneServer/layers/0"
PARCELS = (
    "https://gis.vplanas.lt/arcgis/rest/services/Interaktyvus_zemelapis2/Planavimas_ir_statyba_public/MapServer/70"
)
SCENES = (
    "Pastatai_3D",
    "Infrastrukturos_objektai_3D",
    "Projektiniai_pasiulymai_3D",
    "Techniniai_projektai_3D",
    "Vizija_3D",
    "3D_DP_regl_rengiami",
    "3D_DP_uzstat_rengiami",
    "3D_DP_regl_patvirtinti",
    "3D_DP_uzstat_patvirtinti",
    "Leidimai_statyti_rengiami_3D",
    "Leidimai_statyti_patvirtinti_3D",
    "BP_2015_pagal_maks_aukstu_sk_3D",
    "BP_2021_pagal_fonini_aukstinguma_3D",
    "BP_2021_pagal_maksimalu_aukstinguma_3D",
)


def lks94(lon, lat):
    """EPSG:3346 transverse Mercator on GRS80; return easting, northing."""
    phi = math.radians(lat)
    flattening = 1 / 298.257222101
    eccentricity = flattening * (2 - flattening)
    ep = eccentricity / (1 - eccentricity)
    sine, cosine = math.sin(phi), math.cos(phi)
    t = math.tan(phi) ** 2
    c = ep * cosine**2
    a = cosine * math.radians(lon - 24)
    n = 6378137 / math.sqrt(1 - eccentricity * sine**2)
    e = eccentricity
    m = 6378137 * (
        (1 - e / 4 - 3 * e**2 / 64 - 5 * e**3 / 256) * phi
        - (3 * e / 8 + 3 * e**2 / 32 + 45 * e**3 / 1024) * math.sin(2 * phi)
        + (15 * e**2 / 256 + 45 * e**3 / 1024) * math.sin(4 * phi)
        - 35 * e**3 / 3072 * math.sin(6 * phi)
    )
    x = n * (a + (1 - t + c) * a**3 / 6 + (5 - 18 * t + t * t + 72 * c - 58 * ep) * a**5 / 120)
    y = m + n * math.tan(phi) * (
        a * a / 2 + (5 - t + 9 * c + 4 * c * c) * a**4 / 24 + (61 - 58 * t + t * t + 600 * c - 330 * ep) * a**6 / 720
    )
    return 500000 + 0.9998 * x, 0.9998 * y


def _read(url, budget, binary=False):
    request = Request(url, headers={"User-Agent": "Tapioca/1.0"})
    limit = min(budget[0], 24 * 1024**2)
    with urlopen(request, timeout=25) as response:
        body = response.read(limit + 1)
    if len(body) > limit:
        raise ValueError("GIS download budget exceeded; reduce the radius")
    budget[0] -= len(body)
    if binary:
        return body
    data = json.loads(body)
    if "error" in data:
        raise ValueError(f"GIS service: {data['error']}")
    return data


def _ring_hit(points, centre, radius):
    """Return (edge touches disk, centre inside ring), also for projected triangles."""
    cx, cy = centre
    inside = False
    ax, ay = points[-1][:2]
    for point in points:
        bx, by = point[:2]
        dx, dy = bx - ax, by - ay
        length2 = dx * dx + dy * dy
        u = max(0, min(1, ((cx - ax) * dx + (cy - ay) * dy) / length2)) if length2 else 0
        if (ax + u * dx - cx) ** 2 + (ay + u * dy - cy) ** 2 <= radius**2:
            return True, False
        if (ay > cy) != (by > cy) and cx < ax + dx * (cy - ay) / dy:
            inside = not inside
        ax, ay = bx, by
    return False, inside


def _decode(data, origin, stride):
    count, features = struct.unpack_from("<II", data)
    ids = 8 + count * stride
    ranges = ids + features * 8
    if count % 3 or len(data) != ranges + features * 8:
        raise ValueError("Unsupported Vilnius building buffer layout")
    next_face = 0
    for i in range(features):
        (source_id,) = struct.unpack_from("<Q", data, ids + i * 8)
        first, last = struct.unpack_from("<II", data, ranges + i * 8)
        if first != next_face or not first <= last < count // 3:
            raise ValueError("Invalid Vilnius feature face range")
        next_face = last + 1
        positions = memoryview(data)[8 + first * 36 : 8 + next_face * 36]
        vertices = []
        for dx, dy, dz in struct.iter_unpack("<fff", positions):
            point = (*lks94(origin[0] + dx, origin[1] + dy), origin[2] + dz)
            if not all(map(math.isfinite, point)):
                raise ValueError("Non-finite building coordinate")
            vertices.append(point)
        yield source_id, vertices
    if next_face != count // 3:
        raise ValueError("Unassigned Vilnius building triangles")


def _buildings(service, centre, radius, budget):
    url = BUILDINGS.replace("Pastatai_3D", service)
    layer = _read(url + "?f=json", budget)
    schema = layer["store"]["defaultGeometrySchema"]
    if (
        layer["spatialReference"]["wkid"] != 4326
        or schema["ordering"]
        not in (["position", "normal", "uv0", "color"], ["position", "normal", "uv0", "color", "region"])
        or schema["featureAttributeOrder"] != ["id", "faceRange"]
    ):
        raise ValueError("Unsupported Vilnius building CRS or geometry schema")
    pages = {}
    pending = [0]
    visited = set()
    parts = {}
    hits = set()
    vertices_read = 0
    while pending:
        index = pending.pop()
        if index in visited:
            raise ValueError("Repeated Vilnius scene node")
        visited.add(index)
        page, slot = divmod(index, layer["nodePages"]["nodesPerPage"])
        if page not in pages:
            pages[page] = _read(f"{url}/nodepages/{page}?f=json", budget)["nodes"]
        node = pages[page][slot]
        box = node["obb"]
        origin = box["center"]
        # The half-diagonal bounds any orientation. Allow grid scale distortion.
        if math.dist(lks94(*origin[:2]), centre) > radius + 1.002 * math.hypot(*box["halfSize"]):
            continue
        if node.get("children"):
            pending.extend(node["children"])
            continue
        mesh = node["mesh"]["geometry"]
        vertices_read += mesh["vertexCount"]
        if vertices_read > 1200000:
            raise ValueError("Building vertex budget exceeded; reduce the radius")
        data = _read(f"{url}/nodes/{mesh['resource']}/geometries/0", budget, True)
        layout = layer["geometryDefinitions"][mesh["definition"]]["geometryBuffers"][0]
        stride = 44 if "uvRegion" in layout else 36
        for key, vertices in _decode(data, origin, stride):
            parts.setdefault(key, []).extend(vertices)
            if key not in hits and any(
                any(_ring_hit(vertices[j : j + 3], centre, radius)) for j in range(0, len(vertices), 3)
            ):
                hits.add(key)
    return {key: parts[key] for key in sorted(hits)}


def _parcels(centre, radius, budget):
    x, y = centre
    params = {
        "f": "json",
        "geometryType": "esriGeometryEnvelope",
        "inSR": 3346,
        "geometry": f"{x - radius},{y - radius},{x + radius},{y + radius}",
        "spatialRel": "esriSpatialRelIntersects",
        "returnIdsOnly": "true",
    }
    url = PARCELS + "/query?"
    result = _read(url + urlencode(params), budget)
    ids = result["objectIds"] or []
    field = result["objectIdFieldName"]
    if len(ids) > 5000:
        raise ValueError("Parcel budget exceeded; reduce the radius")
    parcels = {}
    for start in range(0, len(ids), 80):
        batch = ids[start : start + 80]
        query = {
            "f": "json",
            "outSR": 3346,
            "outFields": field,
            "returnGeometry": "true",
            "objectIds": ",".join(map(str, batch)),
        }
        result = _read(url + urlencode(query), budget)
        features = result["features"]
        if {f["attributes"][field] for f in features} != set(batch):
            raise ValueError("Incomplete parcel response; retry import")
        for feature in features:
            rings = feature["geometry"]["rings"]
            hits = [_ring_hit(r, centre, radius) for r in rings]
            if any(edge for edge, _ in hits) or sum(inside for _, inside in hits) % 2:
                parcels[feature["attributes"][field]] = rings
    return parcels


def acquire(easting, northing, radius=250, scenes=SCENES[:1], parcels=True):
    """Fetch complete parcel rings and leaf-LOD building triangles around an LKS site."""
    if not (1 <= radius <= 1000 and math.isfinite(easting) and math.isfinite(northing)):
        raise ValueError("Expected finite LKS-94 coordinates and a radius from 1 to 1000 metres")
    centre = easting, northing
    budget = [96 * 1024**2]
    if not set(scenes) <= set(SCENES):
        raise ValueError("Unknown Vilnius scene layer")
    geometry = {
        (name, key): points
        for name in dict.fromkeys(scenes)
        for key, points in _buildings(name, centre, radius, budget).items()
    }
    return geometry, _parcels(centre, radius, budget) if parcels else {}
