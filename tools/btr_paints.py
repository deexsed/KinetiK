"""Bake BTR panel palettes into standalone glTF variants for Studio."""

import json
import re
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "assets/btr"
OUTPUT = ROOT / "temp/btr-paints/studio"
ROLES = {"Primary", "Secondary", "Accent"}
GRADED = {
    "hulls": ("basalt",),
    "weapons": ("shocker", "pulse"),
    "chassis": ("4x4", "6x6", "8x8", "sprint", "crawler"),
}


def linear_rgb(color: str) -> list[float]:
    if not re.fullmatch(r"#[0-9A-Fa-f]{6}", color):
        raise ValueError(f"Invalid sRGB color: {color}")
    channels = (byte / 255 for byte in bytes.fromhex(color[1:]))
    return [v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in channels]


def bake(source: Path, palettes: dict, output: Path) -> None:
    model = json.loads(source.read_text(encoding="utf-8"))
    buffer, = model["buffers"]
    binary = source.with_suffix(".bin")
    if buffer["uri"] != binary.name or binary.stat().st_size != buffer["byteLength"]:
        raise ValueError(f"Expected a single local buffer: {source}")
    for image in model.get("images", []):
        name = image["uri"]
        if name not in {f"{source.stem}-{role}.png" for role in ("base", "normal", "orm", "emissive")}:
            raise ValueError(f"Unexpected panel texture: {name}")
        path = source.with_name(name)
        if path.resolve().parent != source.parent.resolve() or path.stat().st_size > 16 * 1024**2:
            raise ValueError(f"Invalid panel texture: {path}")
        (output / name).write_bytes(path.read_bytes())

    panels = {}
    for material in model["materials"]:
        role = material["name"]
        if role in ROLES:
            panels[role] = material["pbrMetallicRoughness"]
    if panels.keys() != ROLES:
        raise ValueError(f"Unexpected panel layout: {source}")

    (output / binary.name).write_bytes(binary.read_bytes())
    for key, palette in palettes.items():
        for role, pbr in panels.items():
            pbr["baseColorFactor"] = [*linear_rgb(palette[role]), 1.0]
        path = output / f"{source.stem}-{key}.gltf"
        path.write_text(json.dumps(model, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    palettes = json.loads((ASSETS / "paints/palettes.json").read_text(encoding="utf-8"))
    for key, palette in palettes.items():
        if not re.fullmatch(r"[a-z][a-z0-9-]{0,31}", key) or set(palette) != ROLES:
            raise ValueError(f"Invalid palette: {key}")
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=OUTPUT.parent) as stage:
        for category, families in GRADED.items():
            for family in families:
                for grade in range(4):
                    sides = ("-left", "-right") if category == "chassis" else ("",)
                    for suffix in sides:
                        # Keep the original Studio asset ID and path for Shocker M0.
                        stem = "shocker" if family == "shocker" and grade == 0 else f"{family}-m{grade}"
                        source = ASSETS / category / family / f"{stem}{suffix}.gltf"
                        bake(source, palettes, Path(stage))
        OUTPUT.mkdir(exist_ok=True)
        for path in Path(stage).iterdir():
            path.replace(OUTPUT / path.name)
    print(OUTPUT)


if __name__ == "__main__":
    main()
