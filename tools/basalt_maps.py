"""Pack Blender bake results with Blender's bundled NumPy. Run via blender -b -P."""
import struct
import sys
import zlib
from pathlib import Path

import bpy
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
STAGE = ROOT / "temp/basalt"


def png(name, pixels):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    h, w, channels = pixels.shape
    data = np.rint(np.clip(pixels, 0, 1) * 255).astype(np.uint8)
    # Sub filter. Keep RGB data in fully transparent regions of the paint mask.
    data[:, 1:] -= data[:, :-1]
    rows = b"".join(b"\x01" + row.tobytes() for row in data)
    header = struct.pack(">IIBBBBB", w, h, 8, 2 if channels == 3 else 6, 0, 0, 0)
    (STAGE / f"{name}.png").write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def field(rng, size, step):
    # Bilinear periodic value noise, also used for the repeating detail map.
    index = np.arange(size) // step
    fraction = (np.arange(size) % step).astype(np.float32) / step
    values = rng.random((size // step, size // step), dtype=np.float32) - .5
    rows = values[index] + (np.roll(values, -1, 0) - values)[index] * fraction[:, None]
    return rows[:, index] + (np.roll(rows, -1, 1) - rows)[:, index] * fraction


def normalize(v):
    return v / np.maximum(.001, np.linalg.norm(v, axis=2, keepdims=True))


def coating_map(channel):
    # MaterialCraft exports the linear, 16-bit normal and roughness textures.
    image = bpy.data.images.load(str(STAGE / "material" / f"{channel}.png"))
    image.colorspace_settings.name = "Non-Color"
    if tuple(image.size) != (512, 512):
        raise ValueError("Expected a 512 px square MaterialCraft coating")
    pixels = np.empty(512 * 512 * 4, np.float32)
    image.pixels.foreach_get(pixels)
    bpy.data.images.remove(image)
    return pixels.reshape(512, 512, 4)[::-1, :, :3]


def pack(grade, detail, roughness):
    name = f"basalt-m{grade}"
    baked = np.load(STAGE / f"{name}-EMIT.npy")
    size = len(baked)
    ao = np.clip(baked[:, :, 0], 0, 1)
    ids = np.rint(16 * baked[:, :, 1]).astype(int)
    assert ids.max() <= 11 and {1, 2, 3, 8, 9, 10, 11} <= set(np.unique(ids))
    normal = np.load(STAGE / f"{name}-NORMAL.npy") * 2 - 1
    edge = np.minimum(1, np.linalg.norm(normal[:, :, :2], axis=2) * 2)
    rng = np.random.default_rng(114 + grade)
    patch = field(rng, size, 32)
    grain = field(rng, size, 4)
    wear = np.clip((edge - .25 + grain * .6 + patch * .32) * ao, 0, 1) * (ids < 7) * (ids > 0)
    mask = np.stack([ids == 1, ids == 2, ids == 3, wear], axis=2)
    png(name + "-paint", mask)
    # Preserve the macro normal and flatten unreliable gradients on subpixel islands.
    normal[:, :, :2] *= .58
    normal[:, :, 2] = np.maximum(.65, normal[:, :, 2])
    detail_xy = np.tile(detail[:, :, :2], (size // 512, size // 512, 1))
    normal[:, :, :2] += detail_xy * ((ids > 0) & (ids < 8))[:, :, None] * 1.25
    png(name + "-normal", .5 + .5 * normalize(normal))
    # Tables follow ROLES in basalt_bake.py, with index 0 for the background.
    rough = np.array([.5, .48-.035*grade, .53-.025*grade, .35, .35, .26, .65, .73, .17, .13, .19, .15], np.float32)[ids]
    metal = np.array([0, .19, .25, .38, .78, .85, .46, .12, .08, .07, .06, .09], np.float32)[ids]
    rough += (.11*grain + .13*patch + .085*(1-ao) - .13*wear) * (ids > 0)
    rough += np.tile(roughness - .4, (size // 512, size // 512)) * ((ids >= 1) & (ids <= 3))
    metal += wear * (1-metal) * .8
    png(name + "-orm", np.stack([np.where(ids, .27 + .73*ao, 1), rough, metal], axis=2))
    brightness = np.where(ids, .923 + patch*.043 + grain*.046 + wear*.15 - .09*(1-ao), .92)
    # Linear opacity channel is free on opaque panels. Reuse it for real-time tint coverage.
    paint = (mask[:, :, 0] + .57*mask[:, :, 1] + .25*mask[:, :, 2]) * (1-wear)
    png(name + "-base", np.stack([brightness]*3 + [paint], axis=2))
    y, x = np.indices(ids.shape, dtype=np.float32)
    lens = np.where(ids >= 8, .86 + .10*np.cos(x*1.4) + .04*np.sin(y*.63), 0.)
    if size == 2048:
        lens = lens.reshape(1024, 2, 1024, 2).max(axis=(1, 3))
    png(name + "-emissive", np.stack([lens]*3, axis=2))


if __name__ == "__main__":
    micro = coating_map("normal")
    png("basalt-detail", micro)
    roughness = coating_map("roughness")[:, :, 0]
    grades = sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else ()
    for i in map(int, grades or range(4)):
        pack(i, micro * 2 - 1, roughness)
