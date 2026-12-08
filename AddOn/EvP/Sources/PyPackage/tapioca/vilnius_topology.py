"""Prepare editable Morph contours from welded municipal triangle meshes."""

import math
from collections import defaultdict, deque

_PLANE_TOLERANCE = 0.0005  # metres, below the weld grid
_MIN_NORMAL_DOT = math.cos(math.radians(0.25))
_MAX_CONTOUR_EDGES = 128  # bound the simple-polygon check


def _edges(face):
    return zip(face, face[1:] + face[:1], strict=True)


def _subtract(a, b):
    return tuple(x - y for x, y in zip(a, b, strict=True))


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def _incidence(faces):
    edges = defaultdict(list)
    for i, face in enumerate(faces):
        for a, b in _edges(face):
            edges[min(a, b), max(a, b)].append((i, a < b))
    return edges


def repaired(points):
    """Weld and orient each component; retain open surfaces without inventing caps."""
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
            if math.hypot(*_cross(_subtract(b, a), _subtract(c, a))) > 1e-10:
                seen.add(signature)
                faces.append(face)
    if not faces:
        return vertices, [], False

    neighbours = defaultdict(list)
    broken = set()
    for uses in _incidence(faces).values():
        if len(uses) != 2:
            broken.update(i for i, _ in uses)
            continue
        (a, forward), (b, other) = uses
        neighbours[a].append((b, forward == other))
        neighbours[b].append((a, forward == other))
    flips = {}
    all_solid = True
    for seed in range(len(faces)):
        if seed in flips:
            continue
        flips[seed] = False
        component = [seed]
        closed = True
        for i in component:
            closed &= i not in broken
            for j, same in neighbours[i]:
                needed = flips[i] ^ same
                if j not in flips:
                    flips[j] = needed
                    component.append(j)
                elif flips[j] != needed:
                    closed = False
        for i in component:
            if flips[i]:
                faces[i].reverse()
        if closed:
            # Use a component-local origin for the signed volume.
            origin = vertices[faces[seed][0]]
            points = ((_subtract(vertices[j], origin) for j in faces[i]) for i in component)
            volume = math.fsum(math.sumprod(a, _cross(b, c)) for a, b, c in points)
            if volume < 0:
                for i in component:
                    faces[i].reverse()
            closed = abs(volume) > 1e-8
        all_solid &= closed
    return vertices, faces, all_solid


def _normal(vertices, face):
    a, b, c = (vertices[i] for i in face)
    normal = _cross(_subtract(b, a), _subtract(c, a))
    length = math.hypot(*normal)
    return tuple(v / length for v in normal)


def _in_plane(vertices, face, normal, origin):
    return all(abs(math.sumprod(normal, _subtract(vertices[v], origin))) <= _PLANE_TOLERANCE for v in face)


def _turn(a, b, c):
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])


def _intersects(a, b, c, d):
    if any(max(a[i], b[i]) < min(c[i], d[i]) or max(c[i], d[i]) < min(a[i], b[i]) for i in range(2)):
        return False
    return _turn(a, b, c) * _turn(a, b, d) <= 0 and _turn(c, d, a) * _turn(c, d, b) <= 0


def _contour(vertices, faces, group, normal, *, quad=False):
    # Cancel shared directed edges. Keep intermediate boundary vertices so
    # adjacent non-coplanar faces still share exactly the same edges.
    boundary = set()
    for i in group:
        for a, b in _edges(faces[i]):
            if (b, a) in boundary:
                boundary.remove((b, a))
            elif (a, b) in boundary:
                return None
            else:
                boundary.add((a, b))
    if not 3 <= len(boundary) <= _MAX_CONTOUR_EDGES or (quad and len(boundary) != 4):
        return None
    successors = dict(boundary)
    if len(successors) != len(boundary):
        return None
    first = min(successors)
    ring, current = [first], successors.pop(first)
    while current in successors:
        ring.append(current)
        current = successors.pop(current)
    if current != first or successors:
        return None  # multiple loops, including holes; use local quad merges
    drop = max(range(3), key=lambda i: abs(normal[i]))
    x, y = (drop + 1) % 3, (drop + 2) % 3
    points = [(vertices[i][x], vertices[i][y]) for i in ring]
    segments = list(_edges(points))
    for i, (a, b) in enumerate(segments):
        for j in range(i + 2, len(segments)):
            if not (i == 0 and j == len(segments) - 1) and _intersects(a, b, *segments[j]):
                return None
    if len(ring) == 4 and any(
        _turn(points[i - 1], points[i], points[(i + 1) % 4]) * normal[drop] <= 0 for i in range(4)
    ):
        return None
    return ring


def morph_faces(vertices, faces):
    """Dissolve planar triangulation seams; pair triangles into quads around holes."""
    if len(faces) < 2:
        return faces
    normals = [_normal(vertices, face) for face in faces]
    neighbours = defaultdict(list)
    for uses in _incidence(faces).values():
        if len(uses) == 2:
            (a, forward), (b, other) = uses
            if forward != other and math.sumprod(normals[a], normals[b]) >= _MIN_NORMAL_DOT:
                neighbours[a].append(b)
                neighbours[b].append(a)
    assigned, result = set(), []
    for seed, face in enumerate(faces):
        if seed in assigned:
            continue
        origin, normal = vertices[face[0]], normals[seed]
        group, pending = {seed}, deque([seed])
        while pending:
            for j in neighbours[pending.popleft()]:
                if j in assigned or j in group or math.sumprod(normal, normals[j]) < _MIN_NORMAL_DOT:
                    continue
                if _in_plane(vertices, faces[j], normal, origin):
                    group.add(j)
                    pending.append(j)
        if len(group) > 1:
            ring = _contour(vertices, faces, group, normal)
            if ring:
                result.append(ring)
                assigned.update(group)
                continue
        for i in sorted(group):
            if i in assigned:
                continue
            for j in neighbours[i]:
                if (
                    j not in group
                    or j in assigned
                    or not _in_plane(vertices, faces[j], normals[i], vertices[faces[i][0]])
                ):
                    continue
                ring = _contour(vertices, faces, (i, j), normals[i], quad=True)
                if ring:
                    result.append(ring)
                    assigned.add(j)
                    break
            else:
                result.append(faces[i])
            assigned.add(i)
    return result
