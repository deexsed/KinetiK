"""Generate untextured distance meshes from the editable hull, without dynamic rotors."""
import json
import sys
from pathlib import Path

import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
from basalt_bake import SOURCE, STAGE, merge


def generate(grade):
    bpy.ops.wm.open_mainfile(filepath=str(SOURCE / "basalt.blend"))
    scene = bpy.context.scene
    scene.frame_set(1)
    for i in range(4):
        bpy.data.collections[f"M{i}"].hide_viewport = i != grade
    bpy.context.view_layer.update()
    source = merge(bpy.data.collections[f"M{grade}"], f"basalt-m{grade}")
    # Collapse duplicate rotor slots into the static metal slots.
    for face in source.data.polygons:
        role = source.data.materials[face.material_index].name.split(".")[1]
        face.material_index = source.data.materials.find("Bake." + role)
    count = len(source.data.polygons)
    folder = STAGE / "lod"
    folder.mkdir(exist_ok=True)
    for level, target in enumerate((min(.58 * count, 14500), min(.31 * count, 5900), min(.16 * count, 1740)), 1):
        obj = source.copy()
        obj.name = f"basalt-m{grade}-lod{level}"
        scene.collection.objects.link(obj)
        obj.select_set(True)
        source.select_set(False)
        modifier = obj.modifiers.new("Silhouette", 'DECIMATE')
        modifier.ratio = target / count
        modifier.use_collapse_triangulate = True
        bpy.context.view_layer.objects.active = obj
        obj.data = obj.data.copy()
        bpy.ops.object.modifier_apply(modifier=modifier.name)
        for axis in range(3):
            lo, hi = (op(v.co[axis] for v in obj.data.vertices) for op in (min, max))
            a, b = (op(v.co[axis] for v in source.data.vertices) for op in (min, max))
            for v in obj.data.vertices:
                v.co[axis] = a + (v.co[axis] - lo) * (b-a) / (hi-lo)
        obj.data.validate(clean_customdata=False)
        obj.data.update()
        path = folder / (obj.name + ".gltf")
        bpy.ops.export_scene.gltf(filepath=str(path), export_format='GLTF_SEPARATE',
                                  use_selection=True, export_texcoords=False, export_apply=True, export_animations=False)
        doc = json.loads(path.read_text())
        for mat in doc["materials"]:
            role = mat["name"].split(".")[1]
            mat["name"] = role
            pbr = mat["pbrMetallicRoughness"]
            base = pbr["baseColorFactor"]
            # Match the near atlas tint coverage without a texture fetch.
            base[:3] = [c * .78 for c in base[:3]]
            base[3] = {"Primary": 1, "Secondary": .57, "Accent": .25}.get(role, 0)
            if role in ("LowBeam", "HighBeam", "Tail", "Reverse"):
                mat["emissiveFactor"] = {"LowBeam": [.8, .71, .59], "HighBeam": [.59, .7, .8],
                                         "Tail": [.8, .02, .007], "Reverse": [.79, 1, .93]}[role]
                base[:3] = [.12, .01, .008] if role == "Tail" else [.18, .2, .22]
        path.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
        bpy.data.objects.remove(obj, do_unlink=True)


for grade in range(4):
    generate(grade)
