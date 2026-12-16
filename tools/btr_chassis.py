"""Build the five modular drives. Run with Blender 5.3 -b -P tools/btr_chassis.py.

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


def roller_hub(s, r, face, grade, heavy):
    # Dish, machined outer lip, recessed barrel and separate tapered spokes.
    n = 24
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
            if grade == 3:
                # One fork per spoke keeps the two roots from sharing a face.
                outline = [(-.10,.24),(.10,.24),(.33,.90),(.15,.90),
                           (0,.54),(-.15,.90),(-.33,.90)]
            else:
                lean = .12 if grade == 2 else 0
                root = min(.17, .22 * math.tan(math.pi/count))
                outline = [(-root,.24),(root,.24),(lean+.105,.90),(lean-.08,.90)]
            s.panel("Accent" if grade==3 else "Primary",face-.004,.026,
                    [(u*r,v*r) for u,v in outline],.004)
        s.pin("Alloy" if grade>=2 else "Steel",face+.005,0,.32*r,.044*r,.013,6)
        s.radial(i*tau/count,start)
    s.turn("Secondary",[(face-.015,.41*r),(face+.007,.41*r),(face+.011,.36*r)],n)
    s.turn("Steel" if grade != 3 else "Alloy",
           [(face+.01,.252*r),(face+.020,.252*r),(face+.026,.20*r)], 8 if heavy else 12)
    s.pin("Recess",face+.025,0,0,.125*r,.003,8)


# Axles per side, rolling radius, half-width, axle offset from the socket.
WHEELS = {"4x4": (2, .318, .130, .277), "6x6": (3, .294, .139, .234),
          "8x8": (4, .303, .178, .230)}


FAMILIES = (*WHEELS, *TRACKS)


def road_wheel(grade, radius, half_width):
    """Rounded road casing, directional grooves and a dish with radial cooling slots."""
    s = Shape()
    w = half_width
    rim = (.147, .17, .188, .209)[grade]
    shoulder = [(w-.029, rim-.012), (w-.012, rim-.002), (w, .227),
                (w-.003, .262), (w-.012, .286), (w-.029, radius-.014)]
    s.turn("Rubber", [(-x, r) for x, r in shoulder] + shoulder[::-1], 48, True)
    # Each tread spans the centreline. Two channels separate the shoulder ribs.
    for i in range(28):
        start = len(s.vertices)
        for strip in (-1, 0, 1):
            if strip:
                sections = [(strip*x, t, r) for x, t, r in (
                    (.064, .034, radius), (.093, .056, radius-.003),
                    (.111, .078, radius-.016), (.125, .089, .272))]
            else:
                sections = [(-.054, .027, radius), (0, 0, radius), (.054, .027, radius)]
            rings = []
            for x, bias, r in sections:
                section = [(-.031, r-.026), (.031, r-.026), (.027, r), (-.027, r)]
                rings.append([(x, h*sin((u+bias)/radius), h*cos((u+bias)/radius)) for u, h in section])
            s.strip(rings, "Tread")
        s.radial(tau*i/28, start)
    s.turn("Tread", [(w-.004,.214), (w+.003,.219), (w+.003,.226), (w-.002,.231)], 48, True)
    s.turn("Rubber", [(w-.006,.245), (w+.001,.248), (w+.001,.252), (w-.005,.255)], 48, True)

    # The tyre diameter stays fixed while the rim takes up more of the sidewall.
    scale = rim/.19
    s.turn("Iron", [(-.119,.74*rim), (-.095,.96*rim), (.071,.96*rim), (.077,.9*rim)], 40)
    s.turn("Recess", [(.073,.92*rim), (.082,.92*rim)], 40)
    s.turn("Iron" if grade == 0 else "Steel" if grade == 1 else "Accent",
           [(x,r*scale) for x,r in [(.079,.181), (.105,.19), (.133,.191), (.143,.184),
                                    (.143,.17), (.135,.163), (.092,.145), (.075,.146)]], 48, True)
    if grade == 0:
        # A small pressed disc and eight circular vents.
        s.turn("Primary", [(.084,.122), (.101,.112), (.127,.069)], 32)
        for i in range(8):
            start = len(s.vertices)
            s.pin("Recess", .09, 0, .096, .015, .037, 10)
            s.radial(i*tau/8, start)
        s.turn("Iron", [(.115,.068), (.139,.062), (.145,.05)], 16)
        s.pin("Steel", .144, 0, 0, .034, .015, 6)
    elif grade == 1:
        # Broad recessed spokes with an unbroken outer lip.
        for i in range(5):
            start = len(s.vertices)
            s.panel("Primary", .118, .046, [(-.028,.034), (.028,.034), (.044,.125),
                                            (.03,.149), (-.03,.149), (-.044,.125)], .009)
            s.pin("Secondary", .139, 0, .072, .011, .006, 8)
            s.radial(i*tau/5, start)
        s.turn("Secondary", [(.084,.062), (.148,.057), (.153,.044)], 10)
        s.pin("Steel", .151, 0, 0, .035, .014, 10)
    elif grade == 2:
        # Three forked ribs split at the hub, with a dark inset between the arms.
        for i in range(3):
            start = len(s.vertices)
            s.panel("Primary", .116, .052, [(-.046,.036), (.046,.036), (.106,.12),
                    (.07,.149), (0,.094), (-.07,.149), (-.106,.12)], .009)
            for d in (-1,1):
                s.panel("Accent", .143, .016, [(d*u,v) for u,v in [
                    (.01,.063), (.035,.061), (.091,.119), (.073,.137)]], .004)
            s.pin("Steel", .141, 0, .079, .012, .012, 6)
            s.radial(i*tau/3, start)
        s.turn("Iron", [(.085,.065), (.15,.065), (.16,.056)], 12)
        s.pin("Alloy", .159, 0, 0, .041, .013, 6)
        s.pin("Recess", .17, 0, 0, .025, .005, 8)
    else:
        # A dished fan with swept, overlapping-in-profile blades.
        for i in range(12):
            start = len(s.vertices)
            rings = []
            for r, depth, sweep, half in ((.071,.121,0,.22), (.106,.134,.06,.19),
                                          (.158,.129,.25,.17), (.186,.113,.37,.149)):
                outline = [(-half,-.023), (half,-.023), (half,-.008),
                           (.84*half,.001), (-.77*half,.012), (-half,.005)]
                rings.append([(depth+dx,r*sin(sweep+t),r*cos(sweep+t)) for t,dx in outline])
            s.strip(rings, "Accent")
            s.radial(i*tau/12, start)
        s.turn("Secondary", [(.086,.097), (.135,.097), (.15,.081)], 24)
        s.turn("Steel", [(.139,.087), (.154,.081), (.154,.072), (.145,.068)], 32, True)
        s.turn("Alloy", [(.141,.058), (.162,.058), (.169,.049)], 6)
        s.pin("Recess", .168, 0, 0, .033, .004, 12)
        s.pin("Steel", .171, 0, 0, .02, .003, 8)
    return s


def wheel_hub(s, grade, axles, rim, w):
    """Six-window disc or recessed planetary hub."""
    face = w * .88
    s.turn("Iron", [(-face, rim*.91), (-face+.012, rim), (face-.022, rim), (face-.016, rim*.91)])
    s.turn("Recess", [(face-.017, rim*.93), (face-.013, rim*.93)])
    s.turn("Accent" if grade > 1 else "Primary",
           [(face-.026, rim), (face+.006, rim), (face+.011, rim*.951),
            (face+.011, rim*.881), (face-.016, rim*.835)], 36, True)

    if axles == 3:
        s.turn("Primary", [(face-.02,.131), (face+.003,.123), (face+.007,.092)], 12)
        for i in range(6):
            start = len(s.vertices)
            s.panel("Recess", face+.006, .008, [(-.034,.087), (.034,.087),
                                               (.026,.115), (-.026,.115)])
            if grade:
                s.panel("Accent" if grade >= 2 else "Secondary", face+.014, .019,
                        [(-.018,.045), (.018,.045), (.009,.132), (-.009,.132)], .004)
            s.pin("Alloy", face+.019, 0, .066, .009, .01, 6)
            s.radial((i+.5)*tau/6, start)
        s.turn("Secondary", [(face,.072), (face+.023,.072), (face+.03,.062)], 6)
        s.pin("Steel" if grade < 3 else "Accent", face+.028, 0, 0, .044, .013, 6)
        s.pin("Recess", face+.04, 0, 0, .024, .004, 6)
        return

    s.turn("Secondary", [(face-.015,.111), (face+.018,.105), (face+.025,.083)], 12)
    s.turn("Iron" if grade < 2 else "Primary",
           [(face+.017,.080), (face+.034,.080), (face+.04,.070)], 10)
    s.pin("Alloy", face+.039, 0, 0, .048, .011, 10)
    s.pin("Recess", face+.049, 0, 0, .028, .003, 10)
    for i in range(10):
        start = len(s.vertices)
        s.pin("Steel", face+.006, 0, .125, .009, .013, 6)
        if grade >= 1:
            s.pin("Recess", face+.016, 0, .092, .012, .014, 8)
        if grade == 3 and i % 2 == 0:
            s.panel("Accent", face+.027, .016,
                    [(-.014,.065), (.014,.065), (.022,.110), (-.022,.110)], .003)
        s.radial(i*tau/10, start)


def tyre(grade, family):
    axles, radius, w, _ = WHEELS[family]
    if axles == 2:
        return road_wheel(grade, radius, w)
    s = Shape()
    rim = {3: .154, 4: .134}[axles]
    depth = {3: .025, 4: .046}[axles]
    core = radius - depth
    profile = [(w*.77, rim*.96), (w*.94, rim+.012), (w, (rim+core)*.5),
               (w*.94, core-.018), (w*.75, core)]
    s.turn("Rubber", [(-x,h) for x,h in profile] + profile[::-1], 48, True)
    s.turn("Tread", [(w*.97,rim+.02), (w+.002,rim+.026),
                     (w+.002,rim+.035), (w*.98,rim+.039)], 40, True)

    count = {3: 22, 4: 16}[axles]
    half = {3: .028, 4: .038}[axles]
    sweep = {3: .043, 4: .085}[axles]
    for i in range(count):
        for side in (-1,1):
            start = len(s.vertices)
            # Build the blocks in polar coordinates, keeping a constant rolling
            # radius across the crown. Longer shoulders wrap down the mud tyre.
            stations = [(.018,0,radius), (.71,.55,radius), (.91,.86,core+.003),
                        (1.015,1,core-(.041 if axles == 4 else .013))]
            rings = []
            for u, t, h in stations:
                bottom = min(core-.015, h-.014) if u < .94 else h-.019
                outline = [(-half,bottom), (half,bottom), (half,h-.005),
                           (.78*half,h), (-.78*half,h), (-half,h-.005)]
                rings.append([(side*u*w, r*sin((v+t*sweep)/radius),
                               r*cos((v+t*sweep)/radius)) for v,r in outline])
            s.strip(rings, "Tread")
            if axles == 4:
                s.panel("Tread", side*w*.971, .029, [(-.033,.20), (-.001,.173),
                                                     (.026,.181), (.041,.233), (-.015,.249)], .004)
            offset = .46 if side < 0 else 0
            s.radial(tau*(i+offset)/count + .78*half/radius, start)
    wheel_hub(s, grade, axles, rim, w)
    return s


def strut(s, mat, x, a, b, radius, n=10):
    """Round tube between two points on the side elevation."""
    y, z = a
    dy, dz = b[0]-y, b[1]-z
    length = math.hypot(dy,dz)
    rings = []
    for t in (0,1):
        rings.append([(x+radius*cos(tau*i/n), y+dy*t-radius*dz*sin(tau*i/n)/length,
                       z+dz*t+radius*dy*sin(tau*i/n)/length) for i in range(n)])
    s.strip(rings, mat)


def road_spring(s, x, a, b, grade):
    """A coil wound around the damper, with seats at both ends."""
    dy, dz = b[0]-a[0], b[1]-a[1]
    length = math.hypot(dy, dz)

    def point(t):
        return a[0]+dy*t, a[1]+dz*t

    strut(s, "Steel", x, point(.25), b, .027, 12)
    strut(s, "Secondary", x, a, point(.68), .046, 12)
    for t in (.126, .794):
        strut(s, "Iron", x, point(t), point(t+.08), .082, 16)
        strut(s, "Accent", x, point(t+.026), point(t+.05), .084, 16)
    turns = (5, 6, 7, 7)[grade]
    wire = (.009, .012, .014, .016)[grade]
    rings = []
    for i in range(turns*12+1):
        t = i/(turns*12)
        y, z = point(.215+.57*t)
        angle = t*turns*tau
        ring = []
        for j in range(6):
            r = .063+wire*cos(j*tau/6)
            h = wire*sin(j*tau/6)
            ring.append((x+r*cos(angle), y+(h*dy-r*sin(angle)*dz)/length,
                         z+(h*dz+r*sin(angle)*dy)/length))
        rings.append(ring)
    s.strip(rings, ("Iron", "Steel", "Alloy", "Alloy")[grade])


def road_frame(s, grade, centers):
    """Retain the two eye mounts and change the load-bearing silhouette at each grade."""
    s.block("Iron", .007, 0, 0, .071, 1.045, .196, .031)
    s.block("Secondary", .128, 0, .202, .216, 1.672, .204, .042)
    # Inboard pivots move apart as the centre housing grows. Outboard pivots
    # move down, giving the top grades a wider, lower stance inside the same box.
    inner = ((.104,.158), (.126,.119), (.173,.19), (.191,.141))[grade]
    outer = ((.731,.014), (.686,-.121), (.715,-.064), (.687,-.099))[grade]
    for y, z in centers:
        d = 1 if y > 0 else -1

        def plate(mat, x, width, outline, bevel=.007):
            s.panel(mat, x, width, [(d*u,v) for u,v in outline], bevel)

        a, b = (d*outer[0],outer[1]), (d*inner[0],inner[1])
        plate("Iron", .036, .047, [(.62,.21), (1.014,.134), (1.286,.041),
              (1.288,-.066), (1.159,-.104), (.684,-.021)])
        s.pin("Iron", .023, y, z, .08, .257, 16)
        # A compact upright under each shoulder carries the outer eye.
        u, h = outer
        plate("Secondary", .214, .18, [(.54,.231), (.814,.208), (.862,.068),
              (u+.072,h-.01), (u+.028,h-.067), (u-.064,h-.043), (u-.105,h+.076)], .012)
        strut(s, "Iron", .221, a, b, .041)
        road_spring(s, .34, a, b, grade)
        for pos in (a,b):
            s.pin("Iron", .212, *pos, .073, .201, 16)
            s.pin("Accent" if grade else "Steel", .404, *pos, .058, .023, 16)
            s.pin("Secondary", .423, *pos, .041, .018, 8)
            s.pin("Steel", .437, *pos, .024, .019, 6)

        if grade == 0:
            # Thin folded rail, exposed strut and a short wheel-side bracket.
            plate("Primary", .252, .224, [(.022,.299), (.799,.299), (.978,.258),
                  (.921,.204), (.716,.196), (.126,.226), (.026,.195)], .014)
            plate("Iron", .355, .07, [(.633,.222), (.837,.234), (.799,.01),
                  (.752,-.05), (.669,-.012)], .01)
        elif grade == 1:
            # Two tall triangular forks. The opening underneath spans both springs.
            plate("Primary", .297, .245, [(.015,.301), (.84,.301), (1.019,.266),
                  (.891,.181), (.829,.06), (.766,-.127), (.68,-.195), (.592,-.125),
                  (.662,.071), (.573,.163), (.235,.178), (.105,.072), (.014,.096)], .016)
            plate("Steel", .418, .03, [(.683,.226), (.884,.25), (.779,.099),
                  (.70,-.044), (.653,-.017), (.723,.126)], .006)
            plate("Secondary", .416, .022, [(.19,.247), (.616,.265), (.562,.221),
                  (.243,.207)], .004)
        elif grade == 2:
            # Split lower levers meet a narrow raised central bearing.
            plate("Primary", .293, .252, [(.042,.288), (.579,.294), (.843,.299),
                  (.993,.26), (.877,.118), (.811,-.089), (.742,-.142),
                  (.65,-.043), (.77,.154), (.68,.196), (.411,.166), (.15,.106)], .014)
            plate("Primary", .378, .092, [(.069,.084), (.226,.032), (.59,-.119),
                  (.756,-.123), (.662,-.221), (.486,-.189), (.172,-.054)], .011)
            plate("Accent", .421, .029, [(.175,.005), (.533,-.147), (.701,-.159),
                  (.642,-.194), (.509,-.175), (.238,-.062)], .005)
            plate("Secondary", .419, .027, [(.314,.246), (.84,.273), (.76,.217),
                  (.466,.188), (.321,.201)], .005)
            plate("Steel", .424, .026, [(.746,.164), (.909,.229), (.82,.087),
                  (.764,-.018), (.721,.015)], .006)
        else:
            # The final cast bridge wraps around both eyes and leaves two deep
            # windows for the springs. The rim of each window catches the light.
            plate("Primary", .299, .25, [(.021,.299), (.824,.299), (1.018,.266),
                  (.907,.151), (.853,.029), (.828,-.129), (.739,-.207),
                  (.616,-.174), (.627,-.075), (.744,.063), (.693,.133),
                  (.54,.133), (.303,.084), (.204,.037), (.024,.019)], .016)
            plate("Secondary", .421, .022, [(.218,.251), (.739,.273), (.899,.24),
                  (.69,.179), (.39,.145), (.256,.151)], .004)
            plate("Accent", .428, .034, [(.18,.285), (.831,.287), (.972,.256),
                  (.818,.225), (.568,.234), (.282,.197)], .007)
            plate("Accent", .426, .032, [(.914,.228), (.843,.108), (.804,-.092),
                  (.734,-.142), (.71,-.042), (.778,.134)], .007)
            plate("Iron", .335, .145, [(.026,.033), (.107,.045), (.389,-.092),
                  (.646,-.172), (.725,-.141), (.667,-.229), (.381,-.248),
                  (.125,-.174), (.015,-.106)], .012)
            plate("Primary", .402, .066, [(.105,.019), (.378,-.119), (.59,-.181),
                  (.716,-.16), (.654,-.225), (.468,-.232), (.191,-.16),
                  (.058,-.083)], .012)

    if grade == 0:
        s.block("Iron", .269, 0, .165, .226, .217, .223, .036)
        s.block("Accent", .363, 0, .259, .054, .263, .062, .014)
    elif grade == 1:
        s.panel("Primary", .345, .147, [(-.285,.29), (.285,.29), (.217,.18),
                (.069,.029), (-.069,.029), (-.217,.18)], .015)
        s.block("Accent", .417, 0, .222, .038, .226, .082, .019)
    elif grade == 2:
        s.panel("Secondary", .335, .19, [(-.274,.281), (.274,.281), (.195,.029),
                (.088,-.085), (-.088,-.085), (-.195,.029)], .014)
        s.turn("Primary", [(.408,.145), (.43,.141), (.445,.119)], 10, z=.068)
        s.turn("Steel", [(.442,.096), (.452,.093), (.452,.078), (.44,.076)], 20, True, z=.068)
        s.pin("Iron", .444, 0, .068, .075, .005, 12)
        s.pin("Alloy", .448, 0, .068, .043, .007, 6)
    else:
        # Continuous undertray, machined edge and a recessed centre.
        s.panel("Primary", .285, .253, [(-.721,-.193), (-.43,-.165), (-.115,-.067),
                (.115,-.067), (.43,-.165), (.721,-.193), (.581,-.247), (.202,-.275),
                (-.202,-.275), (-.581,-.247)], .014)
        s.panel("Accent", .423, .048, [(-.734,-.171), (-.495,-.201), (-.133,-.151),
                (.133,-.151), (.495,-.201), (.734,-.171), (.552,-.245), (.206,-.262),
                (-.206,-.262), (-.552,-.245)], .009)
        s.panel("Secondary", .368, .13, [(-.292,.276), (.292,.276), (.195,.071),
                (.204,-.08), (.096,-.2), (-.096,-.2), (-.204,-.08), (-.195,.071)], .013)
        s.panel("Primary", .432, .038, [(-.168,.277), (.168,.277), (.107,.097),
                (.171,-.051), (.089,-.191), (-.089,-.191), (-.171,-.051),
                (-.107,.097)], .008)
        for h, width in ((.218,.18), (.173,.146), (.128,.115)):
            s.block("Recess", .45, 0, h, .009, width, .022, .006)
        s.turn("Steel", [(.442,.1), (.452,.092), (.455,.076),
                         (.455,.065), (.443,.059)], 12, True, z=-.042)
        s.pin("Alloy", .447, 0, -.042, .056, .009, 6)


def trail_frame(s, grade, centers):
    # Triangulated links and exposed twin dampers on either side of the centre wheel.
    s.block("Secondary",.137,0,.279,.251,3.08,.05,.016)
    for i,(y,z) in enumerate(centers):
        span = .37 if i == 1 else .323
        pts = [(y+u,v) for u,v in [(-span,.209),(-.184,.296),(.184,.296),
               (span,.209),(span-.052,.169),(.129,.269),(-.129,.269),(-span+.052,.169)]]
        s.panel("Primary" if i == 1 or grade else "Iron",.286,.274,pts,.014)
        if grade:
            s.panel("Accent",.423,.015,[(y+u,v) for u,v in [
                (-.261,.232),(-.15,.285),(.158,.285),(.258,.232),(.141,.259),(-.141,.259)]])
    for d in (-1,1):
        def p(y,z):
            return (y*d,z)
        s.panel("Secondary",.237,.159,[p(.346,.214),p(.885,.214),p(.721,-.044),p(.563,-.071)],.012)
        strut(s,"Iron",.371,p(.345,.218),p(.611,-.114),.036)
        strut(s,"Steel",.371,p(.611,-.114),p(.907,.219),.036)
        strut(s,"Steel",.382,p(.55,.126),p(.639,-.077),.024)
        strut(s,"Alloy",.382,p(.514,.208),p(.597,.019),.052)
        for j in range(5):
            u = j*.032
            strut(s,"Secondary",.382,p(.52+u*.44,.19-u),p(.525+u*.44,.178-u),.058)
        s.pin("Iron",.345,d*.615,-.09,.065,.07,10)
        s.pin("Accent",.41,d*.615,-.09,.038,.03,6)
        if grade >= 2:
            s.panel("Primary",.414,.037,[p(.32,.228),p(.455,.262),p(.564,-.03),
                                         p(.616,-.159),p(.471,-.11)],.007)
    if grade >= 1:
        s.panel("Secondary",.419,.026,[(-.352,.218),(-.193,.269),(.189,.269),(.352,.218),
                                       (.263,.123),(.138,.212),(-.138,.212),(-.263,.123)],.004)
    if grade == 3:
        s.panel("Accent",.433,.014,[(-.371,.21),(-.202,.263),(.204,.263),(.371,.21),
                                    (.284,.028),(.206,.106),(.137,.211),(-.137,.211),(-.206,.106),(-.284,.028)])


def mud_frame(s, grade, centers):
    # Short paired bridges leave the shoulder blocks exposed below the rail.
    for d in (-1,1):
        mid = (centers[0][0]+centers[1][0])*.5*d
        s.block("Secondary",.214,mid,.296,.39,1.55,.022,.008)
        s.panel("Primary",.431,.05,[(mid+u,v) for u,v in [
            (-.777,.237),(-.628,.304),(.634,.304),(.777,.227),
            (.728,.179),(.532,.256),(-.539,.256),(-.725,.18)]],.007)
        for u in (-.645,.645):
            s.pin("Steel",.45,mid+u,.257,.016,.008,6)
        s.panel("Iron",.237,.31,[(mid+u,v) for u,v in [
            (-.171,.285),(.171,.285),(.075,.102),(.053,-.063),(-.053,-.063),(-.075,.102)]],.013)
        if grade:
            s.panel("Primary",.411,.055,[(mid+u,v) for u,v in [
                (-.191,.27),(.191,.27),(.076,.055),(.042,.006),(-.044,.006),(-.076,.055)]],.01)
            s.pin("Secondary",.436,mid,.117,.057,.013,8)
            s.pin("Accent",.446,mid,.117,.026,.012,6)
        if grade >= 2:
            for side in (-1,1):
                s.panel("Accent",.451,.011,[(mid+u*side,v) for u,v in [
                    (.101,.273),(.61,.273),(.732,.228),(.618,.202),(.215,.22)]],.004)
        if grade == 3:
            for side in (-1,1):
                for j in range(3):
                    u = .232+.114*j
                    s.panel("Secondary",.456,.004,[(mid+side*(u+a),v) for a,v in [
                        (0,.231),(.063,.228),(.107,.262),(.041,.262)]])
    s.block("Secondary",.231,0,.175,.315,.18,.245,.032)
    s.block("Iron",.388,0,.135,.091,.14,.186,.033)
    s.pin("Accent",.422,0,.105,.045,.036,10)



def roller(radius, width, grade, heavy, end):
    s = Shape()
    w = width*.365
    rim = radius*(.8 if end else .77)
    for d in (-1,1):
        s.turn("Iron" if end else "Rubber",[(d*x,r) for x,r in [
            (.019,rim*.95),(.019,radius-.009),(.028,radius),(w-.009,radius),
            (w,radius-.009),(w,rim)]],32,True)
    roller_hub(s,rim,w+.003,grade,heavy)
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
        s.block("Iron",d*(width/2-.028),0,-.006,.052,pitch*.98,.049,.010)
        s.pin("Steel",d*(width/2-.019),-pitch*.39,0,.016,d*.021,8)
        if heavy:
            s.block("Steel",d*(width*.41),-pitch*.17,-.03,.052,.028,.012)
    return s


def carrier(grade, family, centers):
    s = Shape()
    if family == "4x4":
        road_frame(s, grade, centers)
        return s
    heavy = family == "crawler"
    s.block("Iron",.007,0,0,.071,1.045,.196,.031)
    s.block("Secondary",.058,0,.014,.064,2.57,.161,.043)
    for y,z in centers:
        s.pin("Iron",.045,y,z,.082,.193,12)
        s.panel("Steel",.067,.034,[(y-.12,.076),(y-.045,.099),(y+.05,z),(y-.032,z-.052)],.006)
    if family in WHEELS:
        frames = {"6x6": trail_frame, "8x8": mud_frame}
        frames[family](s, grade, centers)
        return s

    h = .30 if heavy else .269
    length = 1.52 if heavy else 1.445
    outer = .456 if heavy else .423
    low = h-.034
    s.block("Secondary",.201,0,h-.021,.395,2*length,.042,.014)
    for d in (-1,1):
        s.block("Iron",.218,d*(length-.134),h-.003,.33,.234,.015,.004)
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
            s.panel("Accent",outer-.008,.012,[(end-.26,h-.014),(end-.057,h-.014),
                    (end-.116,h-.052),(end-.32,h-.052)])
        for u in (start+.061,end-.078):
            s.pin("Steel",outer-.008,u,h-.037,.011,.008,6)
        if grade>=2:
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
    if mesh is not None:
        mesh.shade_smooth()
        mesh.set_sharp_from_angle(angle=math.radians(52))
        weighted = obj.modifiers.new("Panel normals", 'WEIGHTED_NORMAL')
        weighted.mode = 'FACE_AREA_WITH_ANGLE'
        weighted.keep_sharp = True
        weighted.weight = 35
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
        n, radius, _, offset = WHEELS[family]
        centers = [(1.228333*(1-2*i/(n-1)), radius-.34) for i in range(n)]
        for i, (y,z) in enumerate(centers):
            add(f"Wheel{i}", tyre(grade, family), (side*offset, y, z))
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
                              export_apply=True,export_cameras=False,export_lights=False,export_yup=True,export_attributes=False)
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
