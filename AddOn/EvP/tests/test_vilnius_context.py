import math
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Sources" / "PyPackage"))
from tapioca import vilnius_preview
from tapioca.vilnius import SCENES, _decode, _ring_hit, lks94
from tapioca.vilnius_preview import project_frame
from tapioca.vilnius_topology import morph_faces, repaired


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


def test_repair_reverses_face_and_removes_duplicate_but_preserves_open_shell():
    a, b, c, d = (0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 1)
    shell = [a, b, c, a, b, d, b, c, d, c, a, d]
    vertices, faces, valid = repaired(shell + shell[:3])
    assert valid and len(vertices) == 4 and len(faces) == 4
    _, open_faces, solid = repaired(shell[:-3])
    assert not solid and len(open_faces) == 3
    _, multi_faces, solid = repaired(shell + [(x + 2, y, z) for x, y, z in shell])
    assert solid and len(multi_faces) == 8


def test_coplanar_patch_dissolves_diagonals_to_one_quad_and_keeps_roof_crease():
    a, b, c, d = (0, 0, 0), (2, 0, 0), (2, 2, 0), (0, 2, 0)
    mid, ridge = (1, 1, 0), (3, 1, 1)
    vertices, faces, _ = repaired([a, b, mid, b, c, mid, c, d, mid, d, a, mid, c, b, ridge])
    merged = morph_faces(vertices, faces)
    assert [[vertices[i] for i in face] for face in merged] == [[a, b, c, d], [c, b, ridge]]


def test_quad_pairing_preserves_a_courtyard():
    outer = [(0, 0, 0), (4, 0, 0), (4, 4, 0), (0, 4, 0)]
    inner = [(1, 1, 0), (3, 1, 0), (3, 3, 0), (1, 3, 0)]
    triangles = []
    expected = set()
    for i in range(4):
        j = (i + 1) % 4
        a, b, c, d = outer[i], outer[j], inner[j], inner[i]
        triangles.extend((a, b, c, a, c, d))
        expected.add(frozenset((a, b, c, d)))
    vertices, faces, _ = repaired(triangles)
    merged = morph_faces(vertices, faces)
    assert len(merged) == 4 and all(len(face) == 4 for face in merged)
    assert {frozenset(vertices[i] for i in face) for face in merged} == expected


def test_preview_prepares_open_objects_from_optional_layers_for_bake(monkeypatch):
    site = {"crs": "EPSG:3346", "survey": [1, 0, 0, 582000, 0, 1, 0, 6062000, 0, 0, 1, 104]}
    a, b, c, d = (582000, 6062000, 104), (582002, 6062000, 104), (582002, 6062002, 104), (582000, 6062002, 104)
    monkeypatch.setattr(vilnius_preview, "acquire", lambda *_: ({(SCENES[1], 123): [a, b, c, a, c, d]}, {}))
    result = vilnius_preview.preview(site, 250, 2, False, 0)
    assert result["eligible"] == [1]
    assert result["meshes"][0]["indices"] == [0, 1, 2, 0, 2, 3]
    assert result["bakeFaces"] == [{"sizes": [4], "indices": [0, 1, 2, 3]}]
    assert "1 non-solid" in result["summary"]
