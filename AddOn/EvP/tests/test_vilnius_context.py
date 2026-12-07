import math
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Sources" / "PyPackage"))
from tapioca.vilnius import _decode, _ring_hit, lks94
from tapioca.vilnius_preview import project_frame, repaired


@pytest.mark.parametrize(
    "lon,lat,easting,northing",
    [
        (25.281, 54.687, 582594.588040, 6061927.954456),
        (25.371, 54.654, 588468.837214, 6058365.160938),
        (25.190, 54.730, 576646.367202, 6066610.081950),
    ],
)
def test_lks94_arcgis_geometry_service_controls(lon, lat, easting, northing):
    assert math.dist(lks94(lon, lat), (easting, northing)) < 0.001


def test_rotated_survey_is_inverted_before_converting_to_model_metres():
    site = {"crs": "EPSG:3346", "survey": [0, -1, 0, 582000, 1, 0, 0, 6062000, 0, 0, 1, 104]}
    centre, local = project_frame(site)
    assert centre == (582000, 6062000)
    assert local((582010, 6062005, 107)) == (5, -10, 3)


@pytest.mark.parametrize("stride", [36, 44])
def test_i3s_leaf_feature_ranges_and_texture_region(stride):
    buffer = bytearray(8 + 6 * stride + 32)
    struct.pack_into("<II", buffer, 0, 6, 2)
    struct.pack_into("<QQIIII", buffer, 8 + 6 * stride, 123, 456, 0, 0, 1, 1)
    parts = dict(_decode(buffer, (25.2, 54.7, 100), stride))
    assert list(parts) == [123, 456]
    assert parts[456] == [(*lks94(25.2, 54.7), 100)] * 3
    with pytest.raises(ValueError):
        list(_decode(buffer[:-1], (25.2, 54.7, 100), stride))


def test_radius_includes_crossing_edge_and_enclosing_parcel():
    ring = [(-5, -5), (5, -5), (5, 5), (-5, 5)]
    assert _ring_hit(ring, (0, 0), 1) == (False, True)
    assert _ring_hit(ring, (0, 5.5), 1)[0]
    assert _ring_hit(ring, (6, 6), 1) == (False, False)


def test_repair_reverses_face_and_removes_duplicate_but_rejects_open_shell():
    a, b, c, d = (0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 1)
    shell = [a, b, c, a, b, d, b, c, d, c, a, d]
    vertices, faces, valid = repaired(shell + shell[:3])
    assert valid and len(vertices) == 4 and len(faces) == 4
    assert not repaired(shell[:-3])[2]
