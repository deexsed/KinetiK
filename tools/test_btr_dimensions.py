"""Regression checks for BTR's static, single-mesh glTF exports (metres)."""

import json
import math
import struct
import unittest
from functools import cache
from pathlib import Path

from btr_paints import ASSETS, GRADED


@cache
def model(path: Path):
    doc = json.loads(path.read_text(encoding="utf-8"))
    if doc["nodes"][0].keys() - {"name", "mesh"} or doc["nodes"][0]["mesh"] != 0:
        raise ValueError(f"Expected an untransformed root mesh: {path}")
    blob = path.with_suffix(".bin").read_bytes()
    points = []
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
            points.append(point)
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

    def test_chassis_stay_inside_hull_class(self):
        for family, width, height in (("light", 1.95, 1.10), ("medium", 2.20, 1.25),
                                      ("heavy", 2.48, 1.45)):
            for grade in range(4):
                hull = f"{family}-m{grade}"
                bounds, slots = model(ASSETS / "hulls" / family / f"{hull}.gltf")
                self.assertEqual(slots["Top"], [0, round(height - 0.34, 4), 0])
                for drive in GRADED["chassis"]:
                    for level in range(4):
                        with self.subTest(hull=hull, drive=drive, level=level):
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
                            self.assert_bounds(combined, ((-width / 2, width / 2),
                                                          (-0.34, height - 0.34), (-1.675, 1.675)))


if __name__ == "__main__":
    unittest.main()
