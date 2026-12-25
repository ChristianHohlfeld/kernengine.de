#!/usr/bin/env python3
"""The pictures of the guided calibration (kern/docs/kalibrieren.md), drawn from Pollen's own model of the Micro Duck.

  python3 tools/referenz/kalibrierbilder.py <microduck_rl checkout> [--sheet all.png]

For every joint: the duck with every joint at zero, seen from where that joint's zero is seen best. The part to be set
is orange, what comes after it is pale (it may still hang anyhow), two green lines mark what has to be parallel, or in
one line. Written into kern/web/studio/calib_pictures.mjs, so the page has them without asking anyone.
Needs mujoco, numpy, pillow; draws with EGL.
"""
import base64, io, os, sys
os.environ.setdefault("MUJOCO_GL", "egl")
import mujoco
import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "kern", "web", "studio", "calib_pictures.mjs")
MODEL = "src/mjlab_microduck/robot/microduck/robot_allcollisions.xml"
SIZE, OVER = 420, 3
PAPER, GREY, PALE, HOT = (238, 241, 245), (0.66, 0.70, 0.75, 1), (0.86, 0.89, 0.92, 1), (0.98, 0.52, 0.13, 1)
GREEN, ORANGE, INK = (0, 150, 80), (214, 88, 0), (70, 80, 92)

LEFT, RIGHT, FRONT, BELOW = (-90, 0), (90, 0), (180, 0), (180, 89.9)
def leg(side):
    """The five joints of one leg: name, view, centre, height of the view (m), the green lines (mm, in the trunk's axes)."""
    s = 1 if side == "left" else -1
    v = LEFT if s > 0 else RIGHT
    y = 80 * s
    return [
        (f"{side}_hip_yaw", BELOW, (0, 0, 60), .15, [((-28, 0, 60), (40, 0, 60)), ((-28, 17.5 * s, 60), (40, 17.5 * s, 60))]),
        (f"{side}_hip_roll", FRONT, (0, 22 * s, 95), .13, [((60, -34, 121), (60, 78, 121)) if s > 0 else ((60, 34, 121), (60, -78, 121)), ((60, 4 * s, 92.5), (60, 74 * s, 92.5))]),
        (f"{side}_hip_pitch", v, (-6, 0, 112), .13, [((-52, y, 121.5), (44, y, 121.5)), ((-52, y, 114.5), (44, y, 114.5))]),
        (f"{side}_knee", v, (-8, 0, 78), .15, [((-52, y, 117.5), (44, y, 117.5)), ((-20.5, y, 22), (-20.5, y, 117.5))]),
        (f"{side}_ankle", v, (-18, 0, 60), .15, [((-60, y, 117.5), (34, y, 117.5)), ((-60, y, 12), (34, y, 12))]),
    ]
HEAD = [
    ("neck_pitch", LEFT, (10, 0, 170), .15, [((-52, 80, 124), (60, 80, 124)), ((38.5, 80, 124), (38.5, 80, 222))]),
    ("head_pitch", LEFT, (22, 0, 200), .19, [((-55, 80, 124), (92, 80, 124)), ((-55, 80, 218.5), (92, 80, 218.5))]),
    ("head_yaw", (180, -89.9), (22, 0, 240), .17, [((-55, 0, 300), (105, 0, 300))]),
    ("head_roll", FRONT, (0, 0, 205), .19, [((90, -62, 124), (90, 62, 124)), ((90, -62, 218.5), (90, 62, 218.5))]),
    ("mouth", LEFT, (30, 0, 240), .13, [((44, 80, 228), (96, 80, 228))]),
]


class Studio:
    def __init__(self, root):
        spec = mujoco.MjSpec.from_file(os.path.join(root, MODEL))
        spec.visual.global_.offwidth = spec.visual.global_.offheight = SIZE * OVER
        spec.visual.headlight.ambient = [.45, .45, .45]
        spec.visual.headlight.diffuse = [.55, .55, .55]
        spec.visual.headlight.specular = [0, 0, 0]
        spec.visual.global_.fovy = 4            # (from far away: parallel edges stay parallel in the picture)
        spec.visual.map.zfar = 50
        for light in list(spec.lights): spec.delete(light)
        self.m = spec.compile()
        self.m.geom_matid[:] = -1
        self.d = mujoco.MjData(self.m)
        self.r = mujoco.Renderer(self.m, SIZE * OVER, SIZE * OVER)
        self.o = mujoco.MjvOption()
        self.o.geomgroup[:] = 0
        self.o.geomgroup[2] = 1

    def below(self, body):
        """The bodies that hang on `body`, itself not among them."""
        out = set()
        for b in range(body + 1, self.m.nbody):
            if self.m.body_parentid[b] in out | {body}: out.add(b)
        return out

    def draw(self, view, centre, height, hot=None, joints=None, tilt=None, lines=(), floor=None, arc=None):
        m, d = self.m, self.d
        mujoco.mj_resetData(m, d)
        for name, deg in (joints or {}).items(): d.qpos[m.joint(name).qposadr[0]] = np.radians(deg)
        if tilt:
            axis, deg = tilt
            mujoco.mju_axisAngle2Quat(d.qpos[3:7], np.array(axis, float), np.radians(deg))
        mujoco.mj_forward(m, d)
        body = None if hot is None else m.jnt_bodyid[m.joint(hot).id] if hot != "mouth" else None
        pale = self.below(body) if body is not None else set()
        hots = {body}
        if hot in ("head_pitch", "head_yaw"): hots, pale = hots | pale, set()   # (the head is what is turned and seen)
        for g in range(m.ngeom):
            b = m.geom_bodyid[g]
            m.geom_rgba[g] = HOT if b in hots else PALE if b in pale else GREY
            if hot == "mouth":
                m.geom_rgba[g] = HOT if m.geom_dataid[g] >= 0 and m.mesh(m.geom_dataid[g]).name in ("jaw", "jaw_soft") else GREY
        cam = mujoco.MjvCamera()
        cam.lookat = np.array(centre) / 1000
        cam.azimuth, cam.elevation = view
        cam.distance = height / 2 / np.tan(np.radians(2))
        self.r.disable_depth_rendering()
        self.r.update_scene(d, cam, self.o)
        rgb = self.r.render().copy()
        self.r.enable_depth_rendering()
        self.r.update_scene(d, cam, self.o)
        far = self.r.render() > cam.distance * 1.5
        rgb[far] = PAPER
        im = Image.fromarray(rgb)
        pen = ImageDraw.Draw(im)
        az, el = np.radians(view[0]), np.radians(view[1])
        ahead = np.array([np.cos(el) * np.cos(az), np.cos(el) * np.sin(az), np.sin(el)])
        right = np.array([np.sin(az), -np.cos(az), 0])
        up = np.cross(right, ahead)
        px = SIZE * OVER / (height * 1000)
        def at(p):
            q = np.array(p, float) - np.array(centre)
            return (SIZE * OVER / 2 + q @ right * px, SIZE * OVER / 2 - q @ up * px)
        w = 3 * OVER
        if floor is not None:
            a, b = at((0, 0, floor)), SIZE * OVER
            pen.rectangle([0, a[1], b, b], fill=(208, 214, 221))
            pen.line([(0, a[1]), (b, a[1])], fill=INK, width=OVER * 2)
        for a, b in lines:
            pen.line([at(a), at(b)], fill=(255, 255, 255), width=w + 2 * OVER)
            pen.line([at(a), at(b)], fill=GREEN, width=w)
        if arc:
            self.arrows(pen, at, *arc)
        return im.resize((SIZE, SIZE), Image.LANCZOS)

    def arrows(self, pen, at, centre, axis, start, span, both=True):
        """The way it turns: an arc about `axis` through `centre`, beginning at the offset `start`."""
        axis, start = np.array(axis, float), np.array(start, float)
        def turn(deg):
            a = np.radians(deg)
            return np.array(centre) + start * np.cos(a) + np.cross(axis, start) * np.sin(a) + axis * (axis @ start) * (1 - np.cos(a))
        pts = [at(turn(x)) for x in np.linspace(*span, 40)]
        w = 4 * OVER
        pen.line(pts, fill=ORANGE, width=w, joint="curve")
        for tip, before in [(pts[-1], pts[-5])] + ([(pts[0], pts[4])] if both else []):
            t, b = np.array(tip), np.array(before)
            n = (t - b) / np.linalg.norm(t - b)
            s = np.array([-n[1], n[0]])
            pen.polygon([tuple(t + n * 10 * OVER), tuple(t + s * 7 * OVER), tuple(t - s * 7 * OVER)], fill=ORANGE)


def main():
    root = sys.argv[1]
    st = Studio(root)
    pics = {}
    for name, view, centre, height, lines in leg("left") + leg("right") + HEAD:
        arc = None
        if name != "mouth":
            j = st.m.joint(name).id
            mujoco.mj_resetData(st.m, st.d); mujoco.mj_forward(st.m, st.d)
            c, ax = st.d.xanchor[j] * 1000, st.d.xaxis[j].copy()
            # (beside the part it turns, in the picture's plane)
            reach = {"hip_yaw": (52, 0, 0), "hip_roll": (0, 0, -36), "hip_pitch": (36, 0, -30), "knee": (0, 0, -34), "ankle": (44, 0, -12),
                     "neck_pitch": (0, 0, 62), "head_pitch": (72, 0, 8), "head_yaw": (76, 0, 0), "head_roll": (0, 0, 46)}
            key = next(k for k in reach if name.endswith(k))
            arc = (c, ax, reach[key], (-16, 16))
        pics[name] = st.draw(view, centre, height, hot=name, lines=lines, arc=arc)
    hang = {"left_hip_pitch": 12, "left_knee": -18, "left_ankle": 25, "right_hip_pitch": 4, "right_knee": 8, "right_ankle": -25}
    pics["lift"] = st.draw(LEFT, (15, 0, 135), .34, joints=hang, floor=-12)
    pics["table"] = st.draw(LEFT, (15, 0, 140), .34, floor=13.3, lines=[((-60, 80, 13.3), (12, 80, 13.3))])
    # (the duck's own left and right; it is seen from the side for forward and back, from the front for the others)
    for key, view, axis, deg in (("fwd", LEFT, (0, 1, 0), 22), ("back", LEFT, (0, 1, 0), -22), ("left", FRONT, (1, 0, 0), -22), ("right", FRONT, (1, 0, 0), 22)):
        side = view == LEFT
        pics[key] = st.draw(view, (0, 0, 135), .36, tilt=(axis, deg),
                            arc=((0, 0, 60), axis, (0, 0, 235), (0, deg), False))
    text = ["// Written by tools/referenz/kalibrierbilder.py from Pollen's model of the Micro Duck - do not edit.",
            "// The pictures of the guided calibration (kern/docs/kalibrieren.md): how each joint stands at its zero.",
            "export const CALIB_PICTURES = {"]
    for name, im in pics.items():
        f = io.BytesIO()
        im.save(f, "WEBP", quality=72, method=6)
        text.append(f'  {name}: "data:image/webp;base64,{base64.b64encode(f.getvalue()).decode()}",')
    text.append("};")
    with open(OUT, "w") as f: f.write("\n".join(text) + "\n")
    print(len(pics), "pictures,", sum(map(len, text)) // 1024, "KB")
    if "--sheet" in sys.argv:
        names = list(pics)
        cols = 6
        sheet = Image.new("RGB", (cols * SIZE, (len(names) + cols - 1) // cols * (SIZE + 24)), "white")
        for i, n in enumerate(names):
            sheet.paste(pics[n], (i % cols * SIZE, i // cols * (SIZE + 24)))
            ImageDraw.Draw(sheet).text((i % cols * SIZE + 8, i // cols * (SIZE + 24) + SIZE + 4), n, fill="black")
        sheet.resize((sheet.width * 3 // 4, sheet.height * 3 // 4)).save(sys.argv[sys.argv.index("--sheet") + 1])


main()
