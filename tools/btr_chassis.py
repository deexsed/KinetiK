"""Build the four modular drives. Run with Blender 5.3 -b -P tools/btr_chassis.py.

+Y faces forward. Dimensions and pivots are in metres from the socket.
The Blender source has separate wheels and linked shoes. Static glTF also
stores the exact primitive partition for the Forge fleet fixture.
"""
import json
import math
import sys
from math import cos, sin, pi, tau
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "temp/drives/models"
FINISH = {
    "Primary": ((.245, .262, .283), .42, .36),
    "Secondary": ((.087, .102, .118), .58, .39),
    "Accent": ((.44, .47, .49), .65, .30),
    "Rubber": ((.022, .026, .031), .0, .78),
    "Tread": ((.045, .050, .056), .06, .65),
    "Iron": ((.112, .124, .133), .79, .44),
    "Steel": ((.34, .366, .38), .81, .30),
    "Recess": ((.011, .014, .019), .32, .48),
    "Alloy": ((.264, .189, .112), .76, .39),
}
# Width, end wheel spacing / 2, pin radius, number of shoes, number of rollers.
TRACKS = {"sprint": (.366, 1.19, 2*1.19*7/(23*pi), 60, 5), "crawler": (.412, 1.25, 2*1.25*8/(25*pi), 66, 7)}
FAMILIES = ("4x4", "8x8", *TRACKS)


def finishes():
    for name, (color, metal, rough) in FINISH.items():
        m = bpy.data.materials.new(name)
        m.diffuse_color = (*color, 1)
        m.metallic, m.roughness = metal, rough
        m.use_backface_culling = True
        m.use_nodes = True
        node = m.node_tree.nodes.get("Principled BSDF")
        for key, value in (("Base Color", m.diffuse_color), ("Metallic", metal), ("Roughness", rough)):
            node.inputs[key].default_value = value


def face_uv(mesh,grid,first):
    layer = mesh.uv_layers.active or mesh.uv_layers.new(name='Finish')
    uv = np.empty((len(mesh.loops),2),dtype=np.float32)
    coords = np.empty((len(mesh.vertices),3),dtype=np.float32)
    mesh.vertices.foreach_get("co",coords.ravel())
    # Project each flat manufacturing face in its dominant plane.
    for f in mesh.polygons:
        p = np.delete(coords[f.vertices[:],:],np.argmax(np.abs(f.normal)),axis=1)
        p -= p.min(axis=0)
        size = max(p.max(),1e-7)
        uv[f.loop_start:f.loop_start+f.loop_total] = (p*(.9/size)+(.05+first%grid,.05+first//grid))/grid
        first += 1
    layer.data.foreach_set("uv",uv.ravel())
    return first


class Shape:
    """Extrusions and turned profiles in a positive-X (right side) local frame."""
    def __init__(self):
        self.vertices, self.faces, self.materials = [], [], []

    def strip(self, rings, mat, closed=False, caps=True):
        first = len(self.vertices)
        size = len(rings[0])
        for ring in rings:
            self.vertices.extend(ring)
        faces = []
        for i in range(len(rings) - 1 + closed):
            a = first + size * i
            b = first + size * ((i+1) % len(rings))
            for j in range(size):
                k = (j+1) % size
                faces.append((a+j, a+k, b+k, b+j))
        if caps and not closed:
            faces.extend([tuple(range(first+size-1, first-1, -1)), tuple(range(b, b+size))])
        self.faces.extend(faces)
        self.materials.extend([list(FINISH).index(mat)] * len(faces))

    def turn(self, mat, profile, n=32, hole=False, y=0, z=0):
        self.strip([[(x, y+r*cos(tau*i/n), z+r*sin(tau*i/n)) for i in range(n)]
                    for x, r in profile], mat, hole)

    def pin(self, mat, x, y, z, r, depth, n=8):
        self.turn(mat, [(x, r), (x+depth, r)], n, False, y, z)

    def panel(self, mat, x, width, points, bevel=0):
        mid = np.mean(points, axis=0)
        low, high = x-width/2, x+width/2
        sections = [(low, 1), (high, 1)]
        if bevel:
            sections = [(low, .94), (low+bevel, 1), (high-bevel, 1), (high, .94)]
        self.strip([[(a, *(mid + (p-mid)*k)) for p in points] for a,k in sections], mat)

    def block(self, mat, x, y, z, w, l, h, cut=0):
        a, b, c = l/2, h/2, cut
        pts = [(-a,-b),(a,-b),(a,b),(-a,b)] if not c else [
            (-a,-b+c),(-a+c,-b),(a-c,-b),(a,-b+c),(a,b-c),(a-c,b),(-a+c,b),(-a,b-c)]
        self.panel(mat, x, w, [(y+u,z+v) for u,v in pts], min(w*.18,c*.45))

    def radial(self, angle, start):
        rot = Matrix.Rotation(angle, 3, 'X')
        self.vertices[start:] = [rot @ Vector(p) for p in self.vertices[start:]]

    def mesh(self, name, side):
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata([(side*x,y,z) for x,y,z in self.vertices], [], self.faces)
        for key in FINISH:
            mesh.materials.append(bpy.data.materials[key])
        mesh.polygons.foreach_set("material_index", np.asarray(self.materials, dtype=np.int32))
        bm = bmesh.new()
        bm.from_mesh(mesh)
        bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
        bm.to_mesh(mesh)
        bm.free()
        mesh.update()
        face_uv(mesh, math.ceil(math.sqrt(len(mesh.polygons))), 0)
        return mesh


def hub(s, r, face, grade, heavy, tyre):
    # Dish, machined outer lip, recessed barrel and separate tapered spokes.
    n = 32 if tyre else 24
    s.turn("Iron", [(-face,.90*r),(-face+.018,r),(face-.033,r),(face-.026,.9*r)], n)
    s.turn("Recess", [(face-.027,.89*r),(face-.018,.89*r)], n)
    s.turn("Steel" if grade >= 2 else "Secondary",
           [(face-.032,r),(face-.004,r),(face+.006,.955*r),(face+.006,.88*r),(face-.024,.83*r)],n,True)
    count = (6, 5, 6, 5)[grade] if not heavy else (8, 6, 8, 6)[grade]
    if grade == 0:
        s.turn("Primary", [(face-.020,.79*r),(face-.008,.73*r),(face,.53*r)], n)
    for i in range(count):
        start = len(s.vertices)
        if grade == 0:
            s.pin("Recess",face-.012,0,.64*r,.098*r,.013,8)
        else:
            for direction in ((1,-1) if grade == 3 else (1,)):
                a = .11 if grade == 3 else .17
                lean = .23 if grade == 3 else .12 if grade == 2 else 0
                points = [(direction*u*r,v*r) for u,v in [
                    (-a,.24),(a,.24),(lean+.105,.90),(lean-.08,.90)]]
                s.panel("Accent" if grade==3 else "Primary",face-.004,.026,points,.004)
        s.pin("Alloy" if grade>=2 else "Steel",face+.005,0,.32*r,.044*r,.013,6)
        s.radial(i*tau/count,start)
    s.turn("Secondary",[(face-.017,.41*r),(face+.007,.41*r),(face+.011,.36*r)],n)
    s.turn("Steel" if grade != 3 else "Alloy",
           [(face+.01,.252*r),(face+.020,.252*r),(face+.026,.20*r)], 8 if heavy else 12)
    s.pin("Recess",face+.025,0,0,.125*r,.003,8)


def tyre(grade, eight):
    s = Shape()
    r, w = (.289,.144) if eight else (.30,.160)
    rim = .59*r
    profile = [(w*.77,rim*.96),(w*.965,.668*r),(w,.77*r),(w*.89,.886*r),(w*.68,r-.027)]
    s.turn("Rubber",[(-x,h) for x,h in profile]+profile[::-1],48,True)
    s.turn("Tread",[(w*.978,.692*r),(w+.002,.706*r),(w+.002,.722*r),(w*.987,.727*r)],48,True)
    # Interlocked tread blocks. The crown reaches the ground at angle zero.
    count = 24 if eight else 28
    for i in range(count):
        start = len(s.vertices)
        for d in (-1,1):
            rows = []
            for x,advance,h in ((.012,-.007,r),(.56,.006,r),(.86,.019,r-.011),(.965,.019,r-.039)):
                u = advance + (.011 if d<0 else -.011)
                rows.append([(d*w*x,u+y,min(h+z,math.sqrt(r*r-(u+y)**2))) for y,z in [
                    (-.023,-.033),(.022,-.033),(.022,-.006),(.017,0),(-.018,0),(-.023,-.006)]])
            s.strip(rows,"Tread")
        s.radial(tau*i/count,start)
    hub(s,rim,w*.91,grade,eight,True)
    return s


def roller(radius, width, grade, heavy, end):
    s = Shape()
    w = width*.365
    rim = radius*(.8 if end else .77)
    for d in (-1,1):
        s.turn("Iron" if end else "Rubber",[(d*x,r) for x,r in [
            (.019,rim*.95),(.019,radius-.009),(.028,radius),(w-.009,radius),
            (w,radius-.009),(w,rim)]],32,True)
    hub(s,rim,w+.003,grade,heavy,False)
    if end:
        for i in range(14):
            a = len(s.vertices)
            s.block("Steel",w+.003,0,radius*.90,.014,.029,.018)
            s.radial(i*tau/14,a)
    return s


def shoe(width, pitch, heavy):
    s = Shape()
    # Bottom template. Hinge centre is the origin, the outer surface is 36 mm below.
    s.block("Iron",0,0,0,width-.027,pitch*.846,.039,.006)
    s.block("Tread",0,-pitch*.045,-.024,width*.66,pitch*.54,.022,.004)
    s.block("Steel",0,pitch*.31,-.026,width-.042,.014,.02)
    s.block("Iron",0,0,.031,.024,.038,.039)
    for d in (-1,1):
        s.block("Iron",d*(width/2-.028),0,-.006,.052,pitch*.98,.049,.012)
        s.pin("Steel",d*(width/2-.019),-pitch*.39,0,.016,d*.021,8)
        if heavy:
            s.block("Steel",d*(width*.41),-pitch*.17,-.03,.052,.028,.012)
    return s


def carrier(grade, family, centers):
    s = Shape()
    track = family in TRACKS
    heavy = family in ("crawler", "8x8")
    s.block("Iron",.007,0,0,.071,1.045,.196,.031)
    s.block("Secondary",.058,0,.014,.064,2.57,.161,.043)
    for y,z in centers:
        s.pin("Iron",.05,y,z,.082,.188,12)
        s.panel("Steel",.067,.034,[(y-.12,.076),(y-.045,.099),(y+.05,z),(y-.032,z-.052)],.006)
    if not track and not heavy:
        s.block("Secondary",.222,0,-.022,.35,1.47,.23,.059)
        s.block("Primary",.389,0,-.008,.043,1.284,.174,.034)
        s.block("Iron",.276,0,-.155,.337,1.376,.042,.012)
        for d in (-1,1):
            s.block("Accent",.414,d*.53,.004,.026,.076,.118,.012)
        for i in range(-3,4):
            s.panel("Recess",.413,.012,[(i*.112-.041,-.048),(i*.112+.014,-.048),
                                        (i*.112+.051,.046),(i*.112-.004,.046)])
    # Tapered end caps and constant envelope across all grades.
    h = (.30 if heavy else .269) if track else (.290 if heavy else .301)
    length = (1.52 if heavy else 1.445) if track else 1.59
    outer = (.456 if heavy else .423) if track else .453
    low = h-.034
    s.block("Secondary",.201,0,h-.021,.395,2*length,.042,.014)
    for d in (-1,1):
        s.block("Iron",.218,d*(length-.134),h-.003,.33,.234,.015,.004)
    if not track:
        # The inboard spring seat is fixed to the rail. Outer lips sit beyond the rim.
        for y,z in centers:
            for d in (-1,1):
                s.panel("Iron",.137,.104,[(y+d*u,h-v) for u,v in [
                    (.258,.02),(.329,.02),(.394,.238),(.347,.271)]],.007)
            if grade:
                arc = [(y+rad*sin(i*pi/12),z+rad*cos(i*pi/12))
                       for rad,steps in ((.343,range(-5,6)),(.313 if grade==1 else .287,range(5,-6,-1)))
                       for i in steps]
                s.panel("Primary" if grade<3 else "Secondary",.428,.029,arc,.004)
                if grade >= 2:
                    rim = [(y+rad*sin(i*pi/12),z+rad*cos(i*pi/12))
                           for rad,steps in ((.322,range(-5,6)),(.297,range(5,-6,-1))) for i in steps]
                    s.panel("Steel" if grade==2 else "Accent",.446,.012,rim)
                    for i in (-4,-2,2,4):
                        s.pin("Iron",.45,y+.307*sin(i*pi/12),z+.307*cos(i*pi/12),.012,.003,8)
        if not heavy and grade:
            for d in (-1,1):
                s.panel("Secondary",.422,.049,[(d*u,v) for u,v in [
                    (.361,.135),(.785,.139),(.875,.031),(.71,-.194),(.513,-.176)]],.009)
                s.panel("Primary",.447,.009,[(d*u,v) for u,v in [
                    (.419,.111),(.766,.114),(.829,.024),(.69,-.158),(.561,-.147)]])
                if grade>=2:
                    for k in range(3):
                        s.panel("Recess",.452,.002,[(d*(.566+.051*k+u),v) for u,v in [
                            (-.025,.063),(.007,.063),(.069,-.095),(.037,-.095)]])
            if grade==3:
                s.block("Accent",.424,0,-.123,.052,.927,.049,.018)
                s.block("Secondary",.422,0,.084,.048,.824,.043,.012)
    for d in (-1,1):
        s.panel("Accent",outer-.025,.029,[(d*(length-u),v) for u,v in [
            (.008,h-.008),(.216,h-.008),(.18,low-.026),(.04,low-.031)]],.006)
    if grade == 0:
        s.block("Primary",outer-.032,0,h-.031,.064,1.13,.052,.011)
        return s
    # Skirts are outboard of the rotating hardware. A narrow reveal separates
    # adjacent panels even at the corners of the swept leading edges.
    spans = ([-1.38,-.55,.55,1.38] if grade==1 else
             [-1.46,-.77,0,.77,1.46] if heavy else [-1.37,-.78,.78,1.37])
    for i,(a,b) in enumerate(zip(spans,spans[1:])):
        drop = (.113,.19,.252)[grade-1] + (.071 if heavy else 0)
        if not track:
            drop = min(drop,.093 if heavy else .078)
        if grade == 1 and i==1:
            drop *= .57
        if grade == 3 and not heavy and i==1:
            drop *= .65
        start,end = a+.012,b-.012
        floor = h-drop
        outline = [(start,h-.028),(start+.062,h-.006),(end-.031,h-.006),
                   (end,h-.036),(end-.117,floor+.016),(end-.17,floor),(start+.056,floor)]
        s.panel("Primary",outer-.024,.034,outline,.007)
        if grade >= 2:
            s.panel("Secondary",outer-.008,.011,[(start+.094,floor+.01),(end-.18,floor+.01),
                    (end-.129,floor+.035),(start+.071,floor+.038)])
        if grade==3:
            s.panel("Accent",outer-.006,.012,[(end-.26,h-.014),(end-.057,h-.014),
                    (end-.116,h-.052),(end-.32,h-.052)])
        for u in (start+.061,end-.078):
            s.pin("Steel",outer-.008,u,h-.037,.011,.008,6)
        if track and grade>=2:
            # Inset graphite inserts framed by forged faces and a bright lower rail.
            s.panel("Secondary",outer-.007,.006,[(start+.061,h-.055),(end-.095,h-.055),
                    (end-.196,floor+.048),(start+.104,floor+.048)],.001)
            if grade==3:
                for j in range(3 if heavy else 2):
                    m = start+.101+j*.074
                    s.panel("Iron",outer-.003,.006,[(m,h-.069),(m+.043,h-.069),
                            (m+.109,floor+.067),(m+.066,floor+.067)])
                s.panel("Steel",outer-.003,.005,[(start+.134,floor+.016),(end-.178,floor+.016),
                        (end-.145,floor+.035),(start+.114,floor+.035)])
    if not track and grade >= 2:
        for y,z in centers:
            for d in (-1,1):
                # Corner stays frame the wheels without crossing the tyre crown.
                s.panel("Primary",outer-.027,.026,[(y+d*u,h-v) for u,v in [
                    (.14,.041),(.31,.041),(.356,.179),(.316,.196),(.235,.11)]],.006)
    return s


def contour(span, r, distance):
    # Lower run goes towards the rear (+Z in glTF), then around the rear wheel.
    half = 2*span+pi*r
    sign = 1 if distance < half else -1
    d = distance % half
    angle = max(0, (d-2*span)/r)
    y = span-d if d<2*span else -span-r*sin(angle)
    return sign*y,-sign*r*cos(angle),-angle-(pi if sign<0 else 0)


def add_part(collection, parent, name, mesh, pivot, angle=0):
    obj = bpy.data.objects.new(name,mesh)
    collection.objects.link(obj)
    obj.parent = parent
    obj.location = pivot
    obj.rotation_euler.x = angle
    return obj


def module(collection, family, grade, side):
    label = 'L' if side<0 else 'R'
    plug = add_part(collection,None,"Plug."+label,None,(side*.64,0,0))
    plug.empty_display_size = .1
    groups = []

    def add(name, shape, pivot):
        mesh = shape.mesh(name,side)
        obj = add_part(collection,plug,name,mesh,pivot)
        groups.append((name,[obj]))

    if family in TRACKS:
        width,span,r,count,n = TRACKS[family]
        x = side*(width/2+.026)
        center = -.304+r
        centers = []
        for i in range(n):
            end = i in (0,n-1)
            radius = r-.021 if end else (.177 if family=="crawler" else .204)
            y,z = span-2*span*i/(n-1),-.283+radius
            centers.append((y,z))
            add(f"Roller{i}",roller(radius,width,grade,family=="crawler",end),(x,y,z))
        pitch = (4*span+tau*r)/count
        link = shoe(width,pitch,family=="crawler").mesh("Shoe",side)
        links = []
        for i in range(count):
            y,z,angle = contour(span,r,pitch*i)
            links.append(add_part(collection,plug,f"Link{i:02}",link,(x,y,center+z),angle))
        groups += [("Link",links[:1]),("Return",links[1:])]
    else:
        eight = family=="8x8"
        n = 4 if eight else 2
        centers = [(1.228333*(1-2*i/(n-1)),-.051 if eight else -.04) for i in range(n)]
        for i,(y,z) in enumerate(centers):
            add(f"Wheel{i}",tyre(grade,eight),(side*.246,y,z))
    add("Frame",carrier(grade,family,centers),(0,0,0))
    return groups


def export(groups, stem):
    # Bake the authored transforms into one static mesh per group. A face atlas
    # leaves independent UV islands for finish masks, also on repeated links.
    bpy.ops.object.select_all(action='DESELECT')
    staged = []
    total = sum(len(o.data.polygons) for _,objects in groups for o in objects)
    grid = math.ceil(math.sqrt(total))
    first = 0
    for key,objects in groups:
        mesh = bpy.data.meshes.new(key)
        bm = bmesh.new()
        for obj in objects:
            local = obj.data.copy()
            local.transform(obj.matrix_local)
            bm.from_mesh(local)
            bpy.data.meshes.remove(local)
        bm.to_mesh(mesh)
        bm.free()
        for name in FINISH:
            mesh.materials.append(bpy.data.materials[name])
        mesh.update()
        first = face_uv(mesh,grid,first)
        node = add_part(bpy.context.scene.collection,None,"Export_"+key,mesh,(0,0,0))
        node.select_set(True)
        x,y,z = objects[0].location
        staged.append((node,key,[round(x,7),round(z,7),round(-y,7)]))
    path = stem.with_suffix('.gltf')
    bpy.ops.export_scene.gltf(filepath=str(path),use_selection=True,export_format='GLTF_SEPARATE',
                              export_cameras=False,export_lights=False,export_yup=True,export_attributes=False)
    doc = json.loads(path.read_text(encoding="utf8"))
    primitives, parts = [], []
    for node,key,pivot in staged:
        index = next(n["mesh"] for n in doc["nodes"] if n["name"]==node.name)
        group = doc["meshes"][index]["primitives"]
        parts.append(dict(name=key,pivot=pivot,first=len(primitives),count=len(group)))
        primitives.extend(group)
        mesh = node.data
        bpy.data.objects.remove(node,do_unlink=True)
        bpy.data.meshes.remove(mesh)
    doc["meshes"] = [dict(name=stem.name,primitives=primitives,extras=dict(driveParts=parts))]
    doc["nodes"] = [dict(name=stem.name,mesh=0)]
    doc["scenes"] = [dict(nodes=[0])]
    path.write_text(json.dumps(doc,separators=(',',':'))+'\n',encoding='utf8')


def animate(family, groups):
    """A six-second inspection loop. The same signed travel drives rollers and shoes."""
    frames = np.arange(1,182)
    t = (frames-1)*tau/180
    travel = 2.05*(1-np.cos(t))
    steering = np.sin(t) * .48869219
    # Return to the authored rest pose without a discontinuity at the loop seam.
    def curve(obj, path, axis, values):
        obj.keyframe_insert(data_path=path,index=axis,frame=1)
        data = obj.animation_data
        strip = data.action.layers[0].strips[0]
        channel = strip.channelbag(data.action_slot).fcurves.find(path,index=axis)
        points = channel.keyframe_points
        points.add(len(frames)-1)
        points.foreach_set("co",np.column_stack((frames,values)).astype(np.float32).ravel())
        for point in points:
            point.interpolation = 'LINEAR'
        channel.update()

    for name,objects in groups:
        obj = objects[0]
        if name.startswith(('Roller','Wheel')):
            radius = max(math.hypot(v.co.y,v.co.z) for v in obj.data.vertices)
            curve(obj,'rotation_euler',0,-travel/radius)
            if name == 'Wheel0' or (name=='Wheel1' and family=='8x8'):
                curve(obj,'rotation_euler',2,-steering*(1 if name=='Wheel0' else .632))
    if family in TRACKS:
        _,span,r,count,_ = TRACKS[family]
        length = 4*span + tau*r
        links = [o for key,objects in groups if key in ('Link','Return') for o in objects]
        for i,obj in enumerate(links):
            y,z,angles = np.array([contour(span,r,d % length) for d in travel+i*length/count]).T
            curve(obj,'location',1,y)
            curve(obj,'location',2,z-.304+r)
            curve(obj,'rotation_euler',0,np.unwrap(angles))


def build(family):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.preferences.filepaths.save_version = 0
    finishes()
    scene = bpy.context.scene
    scene.render.fps = 30
    scene.frame_end = 180
    folder = OUTPUT/family
    folder.mkdir(parents=True,exist_ok=True)
    for grade in range(4):
        group = bpy.data.collections.new(f"{family} M{grade}")
        bpy.context.scene.collection.children.link(group)
        for side,tag in ((-1,"left"),(1,"right")):
            parts = module(group,family,grade,side)
            bpy.context.view_layer.update()
            export(parts,folder/f"{family}-m{grade}-{tag}")
            animate(family,parts)
        group.hide_viewport = group.hide_render = grade!=3
    scene.frame_set(1)
    for area in bpy.context.screen.areas:
        if area.type == 'VIEW_3D':
            space = area.spaces.active
            space.region_3d.view_distance = 4.8
            space.region_3d.view_rotation = Vector((-5,6,2.2)).to_track_quat('Z','Y')
            space.shading.color_type = 'MATERIAL'
            space.overlay.show_overlays = False
    bpy.ops.wm.save_as_mainfile(filepath=str(folder/(family+'.blend')),compress=True)


if __name__ == '__main__':
    for family in FAMILIES:
        if '--' not in sys.argv or family in sys.argv[sys.argv.index('--')+1:]:
            build(family)
