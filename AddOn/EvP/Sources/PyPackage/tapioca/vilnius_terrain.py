"""Sample the municipal 2022 bare-earth tile service in project coordinates."""

import ctypes as ct
import math
from functools import cache
from pathlib import Path

from .vilnius import _read, lks94
from .vilnius_preview import project_region

_SERVICE = "https://opencity.idvilnius.lt/server/rest/services/Hosted/DTM_2022_WGS/ImageServer"
_ORIGIN = math.pi * 6378137
_TILE = 256  # elevation tiles share the last row/column with the next tile


@cache
def _decoder():
    path = Path(__file__).with_name("_lerc") / "TapiocaLerc.dll"
    try:
        lib = ct.CDLL(str(path))
    except OSError as exc:
        raise ValueError(f"Vilnius terrain decoder is unavailable at {path}; reinstall the AC29 add-on") from exc
    lib.lerc_getBlobInfo.argtypes = [ct.c_char_p, ct.c_uint, ct.POINTER(ct.c_uint), ct.c_void_p, ct.c_int, ct.c_int]
    lib.lerc_getBlobInfo.restype = ct.c_uint
    lib.lerc_decode.argtypes = [
        ct.c_char_p,
        ct.c_uint,
        ct.c_int,
        ct.c_void_p,
        *([ct.c_int] * 4),
        ct.c_uint,
        ct.c_void_p,
    ]
    lib.lerc_decode.restype = ct.c_uint
    return lib


def _decode_tile(blob):
    decoder = _decoder()
    info = (ct.c_uint * 11)()
    if decoder.lerc_getBlobInfo(blob, len(blob), info, None, len(info), 0):
        raise ValueError("Missing or unreadable Vilnius 2022 terrain tile")
    _, datatype, depth, width, height, bands, *_ = info
    if (datatype, depth, width, height, bands) != (6, 1, _TILE + 1, _TILE + 1, 1):
        raise ValueError("Unsupported Vilnius elevation tile layout")
    samples = (ct.c_float * (width * height))()
    valid = (ct.c_ubyte * (width * height))()
    if decoder.lerc_decode(blob, len(blob), 1, valid, depth, width, height, bands, datatype, samples):
        raise ValueError("Cannot decode Vilnius 2022 terrain tile")
    return samples, valid


def _mercator(easting, northing):
    # Invert the same LKS projection used for the building meshes. A local
    # Jacobian in degrees/metre converges rapidly over this city-sized domain.
    lon, lat = 25.3, 54.7
    x0, y0 = lks94(lon, lat)
    x1, y1 = lks94(lon + 0.001, lat)
    x2, y2 = lks94(lon, lat + 0.001)
    a, b, c, d = x1 - x0, x2 - x0, y1 - y0, y2 - y0
    det = (a * d - b * c) * 1000
    for _ in range(6):
        x, y = lks94(lon, lat)
        dx, dy = easting - x, northing - y
        if math.hypot(dx, dy) < 0.0005:
            return 6378137 * math.radians(lon), 6378137 * math.asinh(math.tan(math.radians(lat)))
        lon += (d * dx - b * dy) / det
        lat += (a * dy - c * dx) / det
    raise ValueError("Could not project the download rectangle to the Vilnius terrain service")


def _height(tile, x, y):
    samples, valid = tile
    ix, iy = int(x), int(y)
    u, v = x - ix, y - iy
    weights = (1 - u, u), (1 - v, v)
    z = 0.0
    for row in (0, 1):
        for col in (0, 1):
            weight = weights[0][col] * weights[1][row]
            if weight == 0:
                continue
            i = (iy + row) * (_TILE + 1) + ix + col
            if not valid[i] or not math.isfinite(samples[i]):
                raise ValueError(
                    "Vilnius terrain does not cover the whole rectangle; adjust the region and fetch again"
                )
            z += weight * samples[i]
    return z


def terrain_grid(site, bounds, height_offset):
    """Return a bounded regular grid covering exactly the edited model rectangle."""
    region, to_lks = project_region(site, bounds)
    x0, y0, x1, y1 = bounds
    width, height = x1 - x0, y1 - y0
    side = max(width, height)
    spacing = max(2.0, side / 96)
    cols, rows = math.ceil(width / spacing) + 1, math.ceil(height / spacing) + 1
    level = 18 if side <= 250 else 17 if side <= 750 else 16
    span = 2 * _ORIGIN / (1 << level)
    tiles, budget = {}, [24 * 1024**2]
    points = []
    for row in range(rows):
        y = y0 + height * row / (rows - 1)
        for col in range(cols):
            x = x0 + width * col / (cols - 1)
            easting, northing = to_lks(x, y)
            mx, my = _mercator(easting, northing)
            u, v = (mx + _ORIGIN) / span, (_ORIGIN - my) / span
            key = int(v), int(u)
            if key not in tiles:
                if len(tiles) >= 96:
                    raise ValueError("Terrain tile budget exceeded; reduce the download rectangle")
                tiles[key] = _decode_tile(_read(f"{_SERVICE}/tile/{level}/{key[0]}/{key[1]}", budget, True))
            z = _height(tiles[key], (u - key[1]) * _TILE, (v - key[0]) * _TILE)
            points.extend((x, y, region.to_local((easting, northing, z + height_offset))[2]))
    return {"columns": cols, "rows": rows, "points": points}
