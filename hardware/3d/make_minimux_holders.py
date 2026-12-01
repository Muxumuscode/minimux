"""MiniMux holders v3 (2026-11-27): the clip-stand with its strap gate, and the robot.

Design agreed with the owner: the design notes (v3).

The pod is the M5Stack StopWatch case (TriviaPOD): round, 51.95 mm across,
15.5 mm thick. Device frame used here: X right, Y up with the USB-C port at
the BOTTOM edge (the owner), Z out of the screen, the pod's back at Z = 0. From
M5Stack's official StopWatch.stl in this frame: the two big buttons at the
top-right (45 deg) and top-left (135 deg) stick out to radius 27.7 mm (3.9
to 11.1 mm off the back); a small one at the bottom-left (-135 deg, radius
26.6, 6.2 to 11.0 mm); the speaker grille on the back, X -5..5, Y 9..20.

Two separate holders; the pod snaps out of one and into the other:
- clip-stand: a cup holding the bottom half of the pod (a rim over the bezel
  keeps it from falling forward, the walls go 10 degrees past halfway so it
  snaps in), the curved speaker horn, a strap tunnel (41 x 6.5 mm, for
  straps and belts up to ~40 mm wide) behind the horn, and a gate that
  slides up into grooves and clicks (a springy tongue presses thin straps
  snug). Off the bag it stands on two small curved feet under the pod and
  two heels at the back, with an open gap under the USB-C port for a plug.
- robot: a cute rounded body whose round head holds the pod directly (same
  cup, rim and snap) with its own curved horn; an L-shaped USB-C plug sits
  hidden in its neck and the cable runs inside the body to the back.

The horn (the owner: "A", then "curved to fit the rounded body"): a duct from the
speaker grille up behind the pod, then over the top along the pod's circle
(an arc between the two top buttons, like a brow), flaring at a mouth that
opens forward just above the screen.

Run: python make_minimux_holders.py [--pod path\\to\\StopWatch.stl]
"""
import argparse
import math
import os

import numpy as np
from manifold3d import CrossSection, Manifold, Mesh

SEG = 128

# ---------------------------------------------------------------- the pod and the cup
POD_R = 51.95 / 2
POD_T = 15.5
GAP_R, GAP_T = 0.35, 0.4
WALL, BACK, RIM = 2.4, 3.0, 1.6
RIM_IN = 24.0          # the screen (1.75 inch, radius ~22.2) stays clear
PAST = 10.0            # degrees the walls go past halfway
R_IN = POD_R + GAP_R
R_OUT = R_IN + WALL
DEPTH = POD_T + GAP_T
FRONT = DEPTH + RIM    # front face of the rim
Z_BP = -BACK           # back face of the back plate
PORT_HALF = 8.5        # open slot under the USB-C port (plugs up to ~16 mm wide)

# ---------------------------------------------------------------- the horn
DUCT_D, DUCT_WALL = 5.5, 1.8
Z_DUCT0 = Z_BP - DUCT_D          # back of the duct behind the pod
Z_SPINE = Z_DUCT0 - DUCT_WALL    # back of the horn layer
GRILLE = (-9.0, 9.0, 9.5, 21.5)  # the speaker opening in the back plate (X0, X1, Y0, Y1)
ARC_R0, ARC_R1 = R_OUT + 0.5, R_OUT + 7.0   # duct over the top: radius range
ARC_A0, ARC_A1 = 65.0, 115.0                # between the top buttons (45 and 135 deg)
HOOD_R1 = ARC_R1 + DUCT_WALL + 1.2          # outside of the hood
FLARE = 4.0                                  # mouth flare depth at the front

# ---------------------------------------------------------------- the strap tunnel and gate
TUN_W, TUN_D = 41.0, 6.5
SIDE, GATE_T = 3.5, 3.0
Z_TUN = Z_SPINE - TUN_D    # gate's inner face
Z_GATE = Z_TUN - GATE_T    # gate's outer face
# the fold-out leg (v4) lies flat behind the gate, between the side walls
LEG_T, LEG_GAP = 3.0, 0.5
Z_LEG1 = Z_GATE - LEG_GAP  # leg's front face (closed)
Z_LEG0 = Z_LEG1 - LEG_T    # leg's back face
Z_SIDE = Z_LEG0            # side walls flush with the folded leg
BB_X = TUN_W / 2 + SIDE
BB_TOP = 36.0
BB_BOT = -R_OUT + 1.0
GROOVE, CLR = 1.6, 0.3
R_BACK = HOOD_R1           # the back housing's rounded top follows this circle
GATE_STOP = 29.0           # top of the grooves (the gate stops here)
PIVOT_Y = GATE_STOP - 8.0  # the leg's pins
PIVOT_Z = (Z_LEG0 + Z_LEG1) / 2
PEG_R = 1.4
LEG_LEN = 48.0
LEG_HALF = TUN_W / 2 - 0.5
TAB_H = 6.0                # stop tab above the pins (hits the gate when open)

# ---------------------------------------------------------------- the clip-stand's front feet
FOOT_R = R_OUT + 12.5      # how far below the pod the feet reach (port gap ~14 mm)
FEET = ((-126.0, -103.0), (-77.0, -54.0))   # clear of the small button at -135 and the port at -90


def box(x0, x1, y0, y1, z0, z1):
    return Manifold.cube((x1 - x0, y1 - y0, z1 - z0)).translate((x0, y0, z0))


def sector(r_out, r_in, a0, a1, n=SEG):
    """2D annular sector from angle a0 to a1 (degrees, 0 = right, 90 = up)."""
    angs = np.radians(np.linspace(a0, a1, max(8, int(n * (a1 - a0) / 360))))
    outer = [(r_out * math.cos(a), r_out * math.sin(a)) for a in angs]
    inner = [(r_in * math.cos(a), r_in * math.sin(a)) for a in angs[::-1]] if r_in > 0 else [(0.0, 0.0)]
    return CrossSection([outer + inner])


def zx(cs, z0, z1):
    """Extrude a 2D section along Z from z0 to z1."""
    return cs.extrude(z1 - z0).translate((0, 0, z0))


def cup():
    """Back plate, the wall around the bottom half, and the rim over the bezel."""
    a0, a1 = 180 - PAST, 360 + PAST
    back = zx(CrossSection.circle(R_OUT, SEG), Z_BP, 0)
    wall = zx(sector(R_OUT, R_IN, a0, a1), 0, DEPTH)
    rim = zx(sector(R_OUT, RIM_IN, a0, a1), DEPTH, FRONT)
    return back + wall + rim


def cup_cuts(body):
    """Openings every cup needs, then the pocket and the screen window kept clear."""
    body = body - box(-PORT_HALF, PORT_HALF, -R_OUT - 20, -R_IN + 3.0, 0.3, DEPTH - 0.3)        # USB-C port
    body = body - zx(sector(R_OUT + 4, 0, -135 - 16, -135 + 16), 5.4, 11.8)                       # small button
    body = body - box(GRILLE[0], GRILLE[1], GRILLE[2], GRILLE[3], Z_BP - 1, 0.5)                  # speaker
    body = body - Manifold.cylinder(DEPTH, R_IN, circular_segments=SEG)
    body = body - Manifold.cylinder(RIM + 2, RIM_IN, circular_segments=SEG).translate((0, 0, DEPTH - 0.01))
    return body


def horn_solid():
    """The horn's outside: a curved hood over the top of the pod (the part behind
    the pod is inside whatever back the holder has)."""
    return zx(sector(HOOD_R1, R_IN, ARC_A0 - 7, ARC_A1 + 7), Z_SPINE, FRONT)


def horn_duct():
    """The air path: up behind the pod from the grille, then along the arc to the front."""
    up = Manifold.hull(box(-7, 7, GRILLE[2], GRILLE[2] + 0.1, Z_DUCT0, Z_BP + 0.01)
                       + box(-12, 12, ARC_R1 - 1, ARC_R1 - 0.9, Z_DUCT0, Z_BP + 0.01))
    arc = zx(sector(ARC_R1, ARC_R0, ARC_A0, ARC_A1), Z_DUCT0, FRONT + 0.5)
    mouth = zx(sector(ARC_R1 + 1.8, ARC_R0, ARC_A0 - 3, ARC_A1 + 3), FRONT - FLARE, FRONT + 0.5)
    return up + arc + mouth


def round_top(m, r=R_BACK):
    """Trim everything above Y = 0 to a circle (the back follows the pod's round shape)."""
    keep = Manifold.cylinder(200, r, circular_segments=SEG).translate((0, 0, -100)) + box(-200, 200, -200, 0, -100, 100)
    return m ^ keep


def clip_stand():
    body = cup()
    # the horn layer behind the pod (solid, the duct is cut out below) and the hood over the top
    layer = box(-BB_X, BB_X, BB_BOT, BB_TOP, Z_SPINE, Z_BP + 0.01)
    body = body + round_top(layer) + horn_solid()
    # strap housing: side walls (as deep as the folded leg) and a bridge at the top behind the gate
    housing = box(-BB_X, BB_X, GATE_STOP, BB_TOP, Z_SIDE, Z_TUN)
    for s in (-1, 1):
        x0, x1 = sorted((s * TUN_W / 2, s * BB_X))
        housing = housing + box(x0, x1, BB_BOT, BB_TOP, Z_SIDE, Z_SPINE + 0.01)
    body = body + round_top(housing)
    # the two small front feet, continuing the round cup below the pod
    for a0, a1 in FEET:
        body = body + zx(sector(FOOT_R, R_OUT - 0.5, a0, a1), Z_BP, FRONT)
    # cuts: gate grooves and click dimples, the tunnel, the horn, the cup openings
    for s in (-1, 1):
        x0, x1 = sorted((s * (TUN_W / 2 - 0.01), s * (TUN_W / 2 + GROOVE)))
        body = body - box(x0, x1, BB_BOT - 1, GATE_STOP, Z_GATE - CLR, Z_TUN + CLR)
        body = body - Manifold.sphere(0.9, 24).translate((s * (TUN_W / 2 + GROOVE), GATE_STOP - 6, (Z_GATE + Z_TUN) / 2))
    body = body - box(-TUN_W / 2, TUN_W / 2, BB_BOT - 30, BB_TOP + 10, Z_TUN, Z_SPINE)
    body = body - horn_duct()
    # sockets for the leg's pins: a round seat, entered from the back through a narrower
    # slot (2.4 mm for a 2.8 mm pin), so the pin snaps in and stays
    for s in (-1, 1):
        x0, x1 = sorted((s * (TUN_W / 2 - 0.01), s * (TUN_W / 2 + 1.7)))
        seat = Manifold.cylinder(abs(x1 - x0), PEG_R + 0.2, circular_segments=32).rotate((0, 90, 0)).translate((x0, PIVOT_Y, PIVOT_Z))
        body = body - seat - box(x0, x1, PIVOT_Y - 1.2, PIVOT_Y + 1.2, Z_SIDE - 1, PIVOT_Z)
    return cup_cuts(body)


def gate():
    x = TUN_W / 2 + GROOVE - CLR
    g = box(-x, x, BB_BOT, GATE_STOP - CLR, Z_GATE, Z_TUN)
    for s in (-1, 1):
        g = g + Manifold.sphere(0.6, 24).translate((s * x, GATE_STOP - 6, (Z_GATE + Z_TUN) / 2))
    tw, root, free = 10.0, GATE_STOP - 8, BB_BOT + 6
    slot = box(-tw - 1.5, tw + 1.5, free - 1.5, root, Z_GATE - 1, Z_TUN + 1) - box(-tw, tw, free, root + 1, Z_GATE - 2, Z_TUN + 2)
    g = g - slot - box(-tw, tw, free, root, Z_GATE - 1, Z_GATE + 1.0)
    ridge = Manifold.cylinder(2 * tw, 2.6, circular_segments=40).rotate((0, 90, 0)).translate((-tw, free + 3.5, Z_TUN))
    g = g + (ridge ^ box(-tw, tw, free, free + 8, Z_TUN - 0.01, Z_TUN + 3.2))
    return g


def leg():
    """The fold-out leg, closed (lying flat behind the gate). Pins at the top snap
    into the side walls; above them, a stop tab on the back half of the leg hits
    the gate when the leg has swung out (leg_open_angle)."""
    plate = box(-LEG_HALF, LEG_HALF, PIVOT_Y - LEG_LEN, PIVOT_Y, Z_LEG0, Z_LEG1)
    knuckle = Manifold.cylinder(2 * LEG_HALF, LEG_T / 2, circular_segments=40).rotate((0, 90, 0)).translate((-LEG_HALF, PIVOT_Y, PIVOT_Z))
    pins = Manifold()
    for s in (-1, 1):
        x0, x1 = sorted((s * LEG_HALF, s * (TUN_W / 2 + 1.5)))
        pins = pins + Manifold.cylinder(abs(x1 - x0), PEG_R, circular_segments=32).rotate((0, 90, 0)).translate((x0, PIVOT_Y, PIVOT_Z))
    tab = box(-6, 6, PIVOT_Y, PIVOT_Y + TAB_H, Z_LEG0, Z_LEG0 + 1.0)
    # rounded foot (the bottom edge that stands on the table)
    foot = Manifold.cylinder(2 * LEG_HALF, LEG_T / 2, circular_segments=40).rotate((0, 90, 0)).translate((-LEG_HALF, PIVOT_Y - LEG_LEN, PIVOT_Z))
    return plate + knuckle + pins + tab + foot


def leg_open_angle():
    """The angle at which the tab's front-top corner reaches the gate's back face."""
    dy, dz = TAB_H, (Z_LEG0 + 1.0) - PIVOT_Z
    target = Z_GATE - PIVOT_Z
    for a in np.arange(0, 60, 0.05):
        t = math.radians(a)
        if dy * math.sin(t) + dz * math.cos(t) >= target:
            return a
    return 60.0


def leg_open():
    a = leg_open_angle()
    return leg().translate((0, -PIVOT_Y, -PIVOT_Z)).rotate((a, 0, 0)).translate((0, PIVOT_Y, PIVOT_Z))


# ---------------------------------------------------------------- the robot (v4: blocky)
LEAN = 8.0                       # the head leans back a little
LEGS_H, TORSO_H = 12.0, 36.0
TORSO = (25.0, 17.0)             # torso half-width (X) and half-depth (Y)
NECK = 11.0                      # neck half-size


def head_cuts():
    """Every opening of the robot's head, in the device frame."""
    c = horn_duct()
    c = c + box(-PORT_HALF, PORT_HALF, -R_OUT - 16, -R_IN + 3.0, Z_SPINE + 2, DEPTH - 0.3)   # hidden plug
    c = c + box(-PORT_HALF, PORT_HALF, -R_OUT - 20, -R_IN + 3.0, 0.3, DEPTH - 0.3)           # port
    for ang in (45, 135, -135):                                                               # the three buttons
        c = c + zx(sector(80, R_IN - 0.5, ang - 16, ang + 16), 2.8, 12.4)
    c = c + box(GRILLE[0], GRILLE[1], GRILLE[2], GRILLE[3], Z_BP - 1, 0.5)                   # speaker
    c = c + Manifold.cylinder(DEPTH, R_IN, circular_segments=SEG)                             # pocket
    c = c + Manifold.cylinder(RIM + 2, RIM_IN, circular_segments=SEG).translate((0, 0, DEPTH - 0.01))  # screen
    # the top half of the front stays open so the pod tilts in (bottom under the rim, top pushed back)
    c = c + zx(sector(R_IN, 0, PAST, 180 - PAST), DEPTH - 0.01, FRONT + 1)
    return c


def robot_head():
    """A round head (the owner, v4: "the robot head can be round"): the cup and snap as on
    the clip-stand, a round back that houses the horn duct, the curved horn on top,
    and the antenna on the horn."""
    head = cup() + zx(CrossSection.circle(R_OUT, SEG), Z_SPINE, Z_BP + 0.01) + horn_solid()
    zc = (Z_SPINE + FRONT) / 2 - 4
    head = head + Manifold.cylinder(11, 1.8, circular_segments=24).rotate((-90, 0, 0)).translate((0, HOOD_R1 - 1, zc))
    head = head + Manifold.sphere(3.6, 32).translate((0, HOOD_R1 + 12, zc))
    return head


def rounded_box(x0, x1, y0, y1, z0, z1, r):
    """A box with rounded edges along Z (blocky, but no sharp corners)."""
    cs = CrossSection.square((x1 - x0 - 2 * r, y1 - y0 - 2 * r), center=True).offset(r, circular_segments=32)
    return zx(cs.translate(((x0 + x1) / 2, (y0 + y1) / 2)), z0, z1)


def head_to_world(m):
    """Device frame -> world (Z up): lean back LEAN degrees."""
    return m.rotate((90 - LEAN, 0, 0))


def robot():
    tx, ty = TORSO
    z_t0, z_t1 = LEGS_H, LEGS_H + TORSO_H
    torso = rounded_box(-tx, tx, -ty, ty, z_t0, z_t1, 3.0)
    torso = torso + rounded_box(-10, 10, -ty - 1.2, -ty + 1, z_t0 + 10, z_t1 - 8, 0.8)   # a chest panel (rounding < half its 2.2 mm depth)
    neck = rounded_box(-NECK, NECK, -NECK, NECK, z_t1 - 2, z_t1 + 10, 2.0)
    arms = Manifold()
    for s in (-1, 1):
        arms = arms + rounded_box(*sorted((s * tx, s * (tx + 8))), -6, 6, z_t1 - 30, z_t1 - 2, 2.0)
        arms = arms + rounded_box(*sorted((s * (tx + 1), s * (tx + 9))), -7, 3, z_t1 - 36, z_t1 - 29, 1.5)  # hands
    legs = Manifold()
    for s in (-1, 1):
        x0, x1 = sorted((s * 5, s * 17))
        legs = legs + rounded_box(x0, x1, -8, 8, 0, LEGS_H + 1, 2.0)
        legs = legs + rounded_box(x0 - 1, x1 + 1, -14, 8, 0, 5, 2.0)                       # feet
    body = torso + neck + arms + legs
    # the head on the neck: its lowest point sits 6 mm into the neck
    head = head_to_world(robot_head())
    lift = (z_t1 + 10 - 6) - head.bounding_box()[2]
    head = head.translate((0, 0, lift))
    whole = (body + head) - head_to_world(head_cuts()).translate((0, 0, lift))
    # cable: from the plug room down inside the neck and the body, out at the back
    room = head_to_world(box(-PORT_HALF, PORT_HALF, -R_OUT - 16, -R_IN + 3.0, Z_SPINE + 2, DEPTH - 0.3)).translate((0, 0, lift))
    rb_ = room.bounding_box()
    chan = (box(-PORT_HALF, PORT_HALF, -6, 6, z_t0 + 4, rb_[2] + 6)
            + box(-PORT_HALF, PORT_HALF, -6, ty + 5, z_t0 + 4, z_t0 + 16))
    return whole - chan, lift


def to_trimesh(m):
    import trimesh
    t = m.to_mesh()
    return trimesh.Trimesh(np.asarray(t.vert_properties)[:, :3], np.asarray(t.tri_verts), process=False)


def pod_in_device_frame(path):
    import trimesh
    m = trimesh.load(path, force="mesh")
    parts = [p for p in m.split(only_watertight=False) if p.bounds[0][2] > -30 and p.bounds[1][2] < 40]
    pod = trimesh.util.concatenate(parts)
    v = pod.vertices
    pod.vertices = np.column_stack([-v[:, 2], v[:, 1], v[:, 0]])  # port at the bottom: X = -z, Y = y, Z = x
    pod.vertices[:, 2] += GAP_T / 2
    return pod


def to_manifold(t):
    return Manifold(Mesh(vert_properties=np.asarray(t.vertices, np.float32), tri_verts=np.asarray(t.faces, np.uint32)))


def stand_angle(m, back_part=None):
    """How far the clip-stand leans back on a table: the angle at which its front feet
    and the open leg's foot touch the table together (found numerically)."""
    v = to_trimesh(m).vertices
    front = v[v[:, 2] > 0]
    back = to_trimesh(back_part if back_part is not None else leg_open()).vertices
    best = None
    for th in np.arange(0, 45, 0.05):
        t = math.radians(th)
        hf = (front[:, 1] * math.cos(t) + front[:, 2] * math.sin(t)).min()
        hb = (back[:, 1] * math.cos(t) + back[:, 2] * math.sin(t)).min()
        if best is None or abs(hf - hb) < best[1]:
            best = (th, abs(hf - hb))
    return best[0]


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--pod")
    a = ap.parse_args()
    here = os.path.dirname(os.path.abspath(__file__))
    cs, g, lg = clip_stand(), gate(), leg()
    rb, lift = robot()
    out = {"minimux-clip-stand.stl": cs, "minimux-clip-gate.stl": g, "minimux-clip-leg.stl": lg, "minimux-robot.stl": rb}
    for name, m in out.items():
        t = to_trimesh(m)
        t.export(os.path.join(here, name))
        print(f"{name}: {np.round(t.extents, 1)} mm, {t.volume / 1000:.1f} cm3, watertight {t.is_watertight}")
    print(f"leg opens to {leg_open_angle():.1f} degrees; clip-stand on a table leans back {stand_angle(cs):.1f} degrees")
    print(f"gate vs clip-stand overlap: {(cs ^ g).volume():.3f} mm3")
    print(f"leg (closed) vs clip-stand: {(cs ^ lg).volume():.3f} mm3 (the pins sit in their seats: small is fine), vs gate: {(g ^ lg).volume():.3f} mm3")
    lo = leg_open()
    print(f"leg (open) vs clip-stand: {(cs ^ lo).volume():.3f} mm3, vs gate: {(g ^ lo).volume():.3f} mm3")
    print(f"robot pieces: {len(to_trimesh(rb).split(only_watertight=False))}")
    if a.pod:
        pod = pod_in_device_frame(a.pod)
        parts = pod.split(only_watertight=False)
        print(f"clip-stand vs pod overlap: {sum((cs ^ to_manifold(p)).volume() for p in parts):.3f} mm3 (0 = fits)")
        ov = 0.0
        for p in parts:
            pm = head_to_world(to_manifold(p)).translate((0, 0, lift))
            ov += (rb ^ pm).volume()
        print(f"robot vs pod overlap: {ov:.3f} mm3 (0 = fits)")
        print(f"robot height with the pod: {rb.bounding_box()[5]:.1f} mm")
