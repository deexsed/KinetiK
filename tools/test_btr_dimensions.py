"""Regression checks for BTR's static, single-mesh glTF exports (metres)."""

import json
import math
import struct
import unittest
from functools import cache
from pathlib import Path

from btr_paints import ASSETS, GRADED


def vertices(path: Path, doc: dict):
    if doc["nodes"][0].keys() - {"name", "mesh"} or doc["nodes"][0]["mesh"] != 0:
        raise ValueError(f"Expected an untransformed root mesh: {path}")
    blob = path.with_suffix(".bin").read_bytes()
    for primitive in doc["meshes"][0]["primitives"]:
        positions = doc["accessors"][primitive["attributes"]["POSITION"]]
        view = doc["bufferViews"][positions["bufferView"]]
        if (positions["type"] != "VEC3" or positions["componentType"] != 5126
                or view["buffer"] != 0 or "sparse" in positions):
            raise ValueError(f"Expected dense float positions: {path}")
        start = view.get("byteOffset", 0) + positions.get("byteOffset", 0)
        stride = view.get("byteStride", 12)
        for index in range(positions["count"]):
            point = struct.unpack_from("<3f", blob, start + index * stride)
            if not all(map(math.isfinite, point)):
                raise ValueError(f"Non-finite vertex: {path}")
            yield primitive["material"], point


@cache
def model(path: Path):
    doc = json.loads(path.read_text(encoding="utf-8"))
    points = [point for _, point in vertices(path, doc)]
    bounds = tuple((min(axis), max(axis)) for axis in zip(*points))
    slots = {node["name"]: node["translation"] for node in doc["nodes"][1:]}
    return bounds, slots


def surface_depths(path, doc, rays, axis, sign):
    """Sample along signed X, Y or Z using rays in the YZ, ZX or XY plane."""
    blob = path.with_suffix(".bin").read_bytes()

    def read(index):
        a = doc["accessors"][index]
        v = doc["bufferViews"][a["bufferView"]]
        start = v.get("byteOffset", 0) + a.get("byteOffset", 0)
        fmt = struct.Struct({5126: "<3f", 5125: "<I", 5123: "<H"}[a["componentType"]])
        stride = v.get("byteStride", fmt.size)
        return [fmt.unpack_from(blob, start + i * stride) for i in range(a["count"])]

    low, high = min(y for x, y in rays), max(y for x, y in rays)
    depths = {ray: {} for ray in rays}
    for primitive in doc["meshes"][0]["primitives"]:
        points = read(primitive["attributes"]["POSITION"])
        if axis != 2:
            points = [v[axis+1:] + v[:axis+1] for v in points]
        material = doc["materials"][primitive["material"]]["name"]
        indices = iter(read(primitive["indices"]))
        for (i,), (j,), (k,) in zip(indices, indices, indices, strict=True):
            (a, b, c), (d, e, f), (g, h, l) = points[i], points[j], points[k]
            if max(b, e, h) < low or min(b, e, h) > high:
                continue
            det = (d-a)*(h-b) - (g-a)*(e-b)
            if abs(det) < 1e-10:
                continue
            for x, y in rays:
                u = ((x-a)*(h-b) - (y-b)*(g-a)) / det
                v = ((d-a)*(y-b) - (e-b)*(x-a)) / det
                if min(u, v, 1-u-v) >= -1e-6:
                    depth = sign * (c + u*(f-c) + v*(l-c))
                    layers = depths[x, y]
                    layers[material] = max(layers.get(material, -math.inf), depth)
    return depths


class BtrDimensions(unittest.TestCase):
    def assert_bounds(self, actual, expected):
        for axis, limits in zip(actual, expected, strict=True):
            for value, target in zip(axis, limits, strict=True):
                self.assertAlmostEqual(value, target, delta=0.0001)

    def test_grades_keep_pivot_slots_and_extents(self):
        for category, families in GRADED.items():
            sides = ("-left", "-right") if category == "chassis" else ("",)
            for family in families:
                folder = ASSETS / category / family
                for side in sides:
                    base = "shocker" if family == "shocker" else f"{family}-m0{side}"
                    reference, slots = model(folder / f"{base}.gltf")
                    if category == "weapons":
                        self.assertAlmostEqual(reference[1][0], 0.0, delta=0.0001)
                    for grade in range(1, 4):
                        with self.subTest(family=family, side=side, grade=grade):
                            current, markers = model(folder / f"{family}-m{grade}{side}.gltf")
                            self.assertEqual(markers, slots)
                            self.assert_bounds(current, reference)

    def test_lamp_housing_clears_underside(self):
        # The lamp recess and the lower lip used to share the deck plane at Y=0.32.
        for grade in range(4):
            path = ASSETS / "hulls/basalt" / f"basalt-m{grade}.gltf"
            doc = json.loads(path.read_text(encoding="utf-8"))
            corners = {-1: {}, 1: {}}
            for index, (x, y, z) in vertices(path, doc):
                if abs(x) < 0.62 or z > -1.41:
                    continue
                material = doc["materials"][index]["name"]
                corner = corners[1 if x > 0 else -1]
                corner[material] = min(corner.get(material, math.inf), y)
            for side, corner in corners.items():
                with self.subTest(grade=grade, side=side):
                    self.assertGreater(corner["Recess"], 0.32 + 0.001)
                    self.assertLess(corner["Primary"], 0.32 - 0.001)

    def test_basalt_nose_and_lods(self):
        folder = ASSETS / "hulls/basalt"
        for grade in range(4):
            stem = f"basalt-m{grade}"
            source = folder / f"{stem}.gltf"
            original, _ = model(source)
            previous = math.inf
            for level in range(4):
                path = folder / "lod" / f"{stem}-lod{level}.gltf" if level else source
                doc = json.loads(path.read_text(encoding="utf-8"))
                with self.subTest(grade=grade, lod=level):
                    bounds, _ = model(path)
                    self.assert_bounds(bounds, original)
                    primitives = doc["meshes"][0]["primitives"]
                    triangles = sum(doc["accessors"][p["indices"]]["count"] for p in primitives) // 3
                    self.assertLess(triangles, previous)
                    previous = triangles
                    if not level:
                        self.assertEqual([im["uri"] for im in doc["images"]],
                                         [f"{stem}-{key}.png" for key in ("base", "normal", "orm", "emissive")])
                        for p in primitives:
                            self.assertIn("TANGENT", p["attributes"])
                            mat = doc["materials"][p["material"]]
                            self.assertEqual(mat["occlusionTexture"], mat["pbrMetallicRoughness"]["metallicRoughnessTexture"])
                        sides = {m["name"][-1] for m in doc["materials"] if ".Fan." in m["name"]}
                        self.assertEqual(sides, [set(), set(), {"C"}, {"L", "R"}][grade])
                    self.check_nose(path, doc)

    def check_nose(self, path, doc):
        # Orthographic rays through the reported slit. A single non-planar
        # hexagon used to let the silver shoe show through the front panel.
        rays = [(i / 100, .468 - abs(i) * .0006) for i in range(-28, 29, 2)]
        for (x, _), layers in surface_depths(path, doc, rays, 2, -1).items():
            self.assertTrue(layers, (path, x))
            depth, role = max((v, k) for k, v in layers.items())
            self.assertEqual(role, "Primary", (path, x, depth))
            self.assertAlmostEqual(depth, 1.675 - .112 * abs(x) / .605, delta=.012)

    def test_drive_surface_clearance(self):
        # Probe the original overlapping patches on the frame, damper, hub and bolts.
        cases = (
            ("4x4", 2, 0, (.02858, -.15969), "Secondary", "Primary"),
            ("6x6", 0, 1, (-.532, .38047), "Alloy", "Steel"),
            ("8x8", 2, 0, (-.11838, -1.22833), "Recess", "Secondary"),
            ("sprint", 3, 0, (.23962, -.68526), "Steel", "Accent"),
            ("crawler", 3, 0, (.27062, -1.36526), "Steel", "Accent"),
        )
        for family, grade, axis, ray, front, back in cases:
            for side, sign in (("right", 1), ("left", -1)):
                path = ASSETS / "chassis" / family / f"{family}-m{grade}-{side}.gltf"
                with self.subTest(model=path.stem):
                    doc = json.loads(path.read_text(encoding="utf-8"))
                    sample = ray if axis == 0 else (ray[0], sign * ray[1])
                    layers = surface_depths(path, doc, [sample], axis, sign if axis == 0 else 1)[sample]
                    self.assertGreater(layers[front] - layers[back], .001, layers)

    def test_drive_bindings(self):
        # The network scene replaces Return with repeated copies of Link.
        for family, count, links in (("sprint", 5, 60), ("crawler", 7, 66), ("4x4", 2, 0),
                                     ("6x6", 3, 0), ("8x8", 4, 0)):
            for grade in range(4):
                for side in ("left", "right"):
                    path = ASSETS / "chassis" / family / f"{family}-m{grade}-{side}.gltf"
                    with self.subTest(model=path.stem):
                        doc = json.loads(path.read_text(encoding="utf-8"))
                        mesh, = doc["meshes"]
                        parts = mesh["extras"]["driveParts"]
                        prefix = "Roller" if links else "Wheel"
                        names = [f"{prefix}{i}" for i in range(count)]
                        self.assertEqual([p["name"] for p in parts],
                                         names + (["Link", "Return"] if links else []) + ["Frame"])
                        cursor = 0
                        sizes = {}
                        for part in parts:
                            self.assertEqual(part["first"], cursor)
                            self.assertEqual(len(part["pivot"]), 3)
                            self.assertTrue(all(math.isfinite(x) for x in part["pivot"]))
                            end = cursor + part["count"]
                            size = sum(doc["accessors"][p["indices"]]["count"]
                                       for p in mesh["primitives"][cursor:end])
                            self.assertGreater(size, 0)
                            sizes[part["name"]] = size
                            cursor = end
                        self.assertEqual(cursor, len(mesh["primitives"]))
                        pivots = [p["pivot"] for p in parts[:count]]
                        self.assertEqual(pivots, sorted(pivots, key=lambda p: p[2]))
                        self.assertAlmostEqual(pivots[0][2], -pivots[-1][2], places=5)
                        if links:
                            self.assertLessEqual(sizes["Link"], 1536)
                            self.assertEqual(sizes["Return"], (links-1)*sizes["Link"])
                            self.assertAlmostEqual(parts[count]["pivot"][1], -.304, places=5)
                            self.assertAlmostEqual(pivots[0][2], -1.19 if family == "sprint" else -1.25, places=5)
                        else:
                            for i, (x, y, z) in enumerate(pivots):
                                self.assertEqual(x < 0, side == "left")
                                self.assertAlmostEqual(z * 3 / 3.35, 2.2 * (i / (count-1) - .5), places=5)
                                self.assertAlmostEqual(y, pivots[0][1], places=6)
                            roles = {m["name"] for m in doc["materials"]}
                            self.assertTrue({"Primary", "Secondary", "Accent"} <= roles)
                            meta = json.loads(Path(str(path) + ".asset.meta").read_text(encoding="utf-8"))
                            self.assertEqual(meta["schemaVersion"], 1)
                            self.assertTrue(meta["id"])
                        self.assertFalse(any(m.get("doubleSided") for m in doc["materials"]))

    def test_chassis_stay_inside_hull_class(self):
        hulls = [ASSETS / "hulls/basalt" / f"basalt-m{grade}.gltf" for grade in range(4)]
        self.assertCountEqual((ASSETS / "hulls").glob("*/*.gltf"), hulls)
        for path in hulls:
            with self.subTest(hull=path.stem):
                self.check_chassis(*model(path))

    def check_chassis(self, bounds, slots):
        self.assertEqual(slots, {
            "Top": [0, 0.91, 0],
            "Chassis.L": [-0.64, 0, 0],
            "Chassis.R": [0.64, 0, 0],
        })
        self.assert_bounds(bounds, ((-1.1, 1.1), (-0.182, 0.91), (-1.675, 1.675)))
        for drive in GRADED["chassis"]:
            for level in range(4):
                with self.subTest(drive=drive, level=level):
                    combined = bounds
                    for side in ("left", "right"):
                        offset = slots[f"Chassis.{side[0].upper()}"]
                        path = ASSETS / "chassis" / drive / f"{drive}-m{level}-{side}.gltf"
                        part, _ = model(path)
                        self.assertAlmostEqual(part[1][0] + offset[1], -0.34, delta=0.0001)
                        combined = tuple(
                            (min(lo, a + d), max(hi, b + d))
                            for (lo, hi), (a, b), d in zip(combined, part, offset, strict=True)
                        )
                    self.assert_bounds(combined, ((-1.1, 1.1),
                                                  (-0.34, 0.91), (-1.675, 1.675)))


if __name__ == "__main__":
    unittest.main()
