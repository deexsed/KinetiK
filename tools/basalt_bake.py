"""Blender 5.3 background export. Run from the repository root, see assets/btr/hulls."""
import json
import math
import sys
from pathlib import Path

import bpy
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "assets/btr/hulls/basalt"
STAGE = ROOT / "temp/basalt"
STAGE.mkdir(parents=True, exist_ok=True)
ROLES = ("Primary", "Secondary", "Accent", "Steel", "Satin alloy", "Underbody",
         "Recess", "LowBeam", "HighBeam", "Tail", "Reverse")


def merge(collection, name):
    graph = bpy.context.evaluated_depsgraph_get()
    verts, faces, normals, slots, materials = [], [], [], [], {}
    for obj in collection.all_objects:
        if obj.type != 'MESH':
            continue
        part = obj.evaluated_get(graph)
        mesh = part.data
        material = mesh.materials[0]
        key = material.name
        if obj.parent:
            key += "." + obj.parent.name.split(".", 1)[1]
        if key not in materials:
            materials[key] = material.copy()
            materials[key].name = "Bake." + key
        # Bevel can leave coincident ends at the clamped width. Weld only
        # inside this part, preserving hard normals and every assembly gap.
        from mathutils.kdtree import KDTree
        tree = KDTree(len(mesh.vertices))
        for vertex in mesh.vertices:
            tree.insert(vertex.co, vertex.index)
        tree.balance()
        indices = []
        for vertex in mesh.vertices:
            first = min(i for _, i, _ in tree.find_range(vertex.co, .000001))
            if first == vertex.index:
                indices.append(len(verts))
                verts.append(part.matrix_world @ vertex.co)
            else:
                indices.append(indices[first])
        rotation = part.matrix_world.to_3x3().inverted().transposed()
        for tri in mesh.loop_triangles:
            face = [indices[i] for i in tri.vertices]
            if len(set(face)) < 3:
                continue
            faces.append(face)
            normals.extend((rotation @ mesh.corner_normals[i].vector).normalized() for i in tri.loops)
            slots.append(list(materials).index(key))
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    for material in materials.values():
        mesh.materials.append(material)
    for face, slot in zip(mesh.polygons, slots, strict=True):
        face.material_index = slot
        face.use_smooth = True
    mesh.normals_split_custom_set(normals)
    mesh.update()
    result = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(result)
    bpy.ops.object.select_all(action='DESELECT')
    result.select_set(True)
    bpy.context.view_layer.objects.active = result
    return result


def unwrap(grade):
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    # The one-piece M1 fairing folds back on itself at the family split angle.
    bpy.ops.uv.smart_project(angle_limit=math.radians(48 if grade == 1 else 65), island_margin=0.0016,
                             margin_method='FRACTION', correct_aspect=False)
    bpy.ops.object.mode_set(mode='OBJECT')


def capture(obj, size, mode):
    # One pass for local AO and material IDs, one for tangent-space microbevels.
    image = bpy.data.images.new(mode, size, size, float_buffer=True)
    image.colorspace_settings.name = 'Non-Color'
    for material in obj.data.materials:
        tree = material.node_tree
        nodes = tree.nodes
        nodes.clear()
        target = nodes.new("ShaderNodeTexImage")
        target.image = image
        out = nodes.new("ShaderNodeOutputMaterial")
        if mode == "EMIT":
            ao = nodes.new("ShaderNodeAmbientOcclusion")
            ao.inputs["Distance"].default_value = 0.185
            ao.samples = 8
            color = nodes.new("ShaderNodeCombineXYZ")
            color.inputs[1].default_value = (1 + ROLES.index(material.name.split('.')[1])) / 16
            color.inputs[2].default_value = 1
            tree.links.new(ao.outputs["AO"], color.inputs[0])
            surface = nodes.new("ShaderNodeEmission")
            tree.links.new(color.outputs[0], surface.inputs[0])
        else:
            bevel = nodes.new("ShaderNodeBevel")
            bevel.inputs["Radius"].default_value = 0.004
            bevel.samples = 8
            surface = nodes.new("ShaderNodeBsdfDiffuse")
            tree.links.new(bevel.outputs[0], surface.inputs["Normal"])
        tree.links.new(surface.outputs[0], out.inputs["Surface"])
        nodes.active = target
    bpy.ops.object.bake(type=mode, margin=size // 512, margin_type='EXTEND',
                        use_clear=True, normal_space='TANGENT')
    data = np.empty(size * size * 4, np.float32)
    image.pixels.foreach_get(data)
    np.save(STAGE / f"{obj.name}-{mode}.npy", data.reshape(size, size, 4)[::-1, :, :3])


def export(obj, grade):
    path = STAGE / (obj.name + ".gltf")
    bpy.ops.export_scene.gltf(filepath=str(path), export_format='GLTF_SEPARATE',
                              use_selection=True, export_texcoords=True, export_tangents=True,
                              export_yup=True, export_apply=True, export_animations=False)
    doc = json.loads(path.read_text())
    sockets = bpy.data.collections["Sockets"]
    for key in ("Chassis.L", "Chassis.R", "Top"):
        x, y, z = sockets.objects[key].location
        doc["nodes"].append(dict(name=key, translation=[round(v, 5) for v in (x, z, -y)]))
    doc["scenes"][0]["nodes"] = list(range(4))
    doc["images"] = [{"uri": f"{obj.name}-{role}.png"} for role in ("base", "normal", "orm", "emissive")]
    doc["textures"] = [{"source": i} for i in range(4)]
    for mat in doc["materials"]:
        mat["name"] = mat["name"].removeprefix("Bake.")
        role = mat["name"].split(".")[0]
        pbr = mat["pbrMetallicRoughness"]
        pbr.update(baseColorTexture={"index": 0}, metallicRoughnessTexture={"index": 2},
                   metallicFactor=1, roughnessFactor=1)
        mat.update(normalTexture={"index": 1}, occlusionTexture={"index": 2})
        if role in ("LowBeam", "HighBeam", "Tail", "Reverse"):
            mat["emissiveTexture"] = {"index": 3}
            mat["emissiveFactor"] = {"LowBeam": [1, .89, .74], "HighBeam": [.74, .88, 1],
                                     "Tail": [1, .025, .009], "Reverse": [.79, 1, .93]}[role]
            pbr["baseColorFactor"] = [.14, .015, .01, 1] if role == "Tail" else [.23, .25, .28, 1]
        if ".Fan." in mat["name"]:
            pivot = bpy.data.objects[f"M{grade}.Fan.{mat['name'][-1]}"].location
            mat["extras"] = {"pivot": [round(v, 5) for v in (pivot.x, pivot.z, -pivot.y)]}
    path.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")


def bake(grade):
    bpy.ops.wm.open_mainfile(filepath=str(SOURCE / "basalt.blend"))
    scene = bpy.context.scene
    scene.frame_set(1)
    scene.render.engine = 'CYCLES'
    scene.cycles.samples = 4
    scene.render.threads_mode = 'FIXED'
    scene.render.threads = 12
    for i in range(4):
        group = bpy.data.collections[f"M{i}"]
        group.hide_viewport = group.hide_render = i != grade
    group = bpy.data.collections[f"M{grade}"]
    bpy.context.view_layer.update()
    obj = merge(group, f"basalt-m{grade}")
    group.hide_viewport = group.hide_render = True
    unwrap(grade)
    export(obj, grade)
    for mode in ("EMIT", "NORMAL"):
        capture(obj, 2048 if grade >= 2 else 1024, mode)


if __name__ == "__main__":
    for arg in sys.argv[sys.argv.index("--") + 1:]:
        bake(int(arg))
