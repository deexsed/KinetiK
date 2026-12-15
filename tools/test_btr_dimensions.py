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
            path = ASSETS / "hulls/medium" / f"medium-m{grade}.gltf"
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

    def test_chassis_stay_inside_hull_class(self):
        hulls = [ASSETS / "hulls/medium" / f"medium-m{grade}.gltf" for grade in range(4)]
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
