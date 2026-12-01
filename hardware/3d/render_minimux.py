"""Preview pictures of the MiniMux holders v2 (needs --pod, M5Stack's StopWatch.stl)."""
import argparse

import matplotlib
import numpy as np
import trimesh

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from mpl_toolkits.mplot3d.art3d import Poly3DCollection

import make_minimux_holders as h


def shade(m, color, light=(0.35, -0.55, 0.75)):
    l = np.array(light) / np.linalg.norm(light)
    k = np.clip(m.face_normals @ l * 0.55 + 0.5, 0.2, 1.0)
    return np.clip(k[:, None] * np.array(matplotlib.colors.to_rgb(color)), 0, 1)


def draw(ax, meshes, el, az, title, lim):
    tris = np.concatenate([m.vertices[m.faces] for m, _ in meshes])
    cols = np.concatenate([shade(m, c) for m, c in meshes])
    ax.add_collection3d(Poly3DCollection(tris, facecolors=cols, linewidths=0))
    (x0, x1), (y0, y1), (z0, z1) = lim
    ax.set_xlim(x0, x1); ax.set_ylim(y0, y1); ax.set_zlim(z0, z1)
    ax.set_box_aspect((x1 - x0, y1 - y0, z1 - z0))
    ax.view_init(elev=el, azim=az)
    ax.set_axis_off()
    ax.set_title(title, fontsize=11)


def section(ax, mesh, pod, title):
    """Cut at X = 0 (left-right middle), drawn as outlines: the horn duct, the
    strap tunnel and the USB room show as enclosed gaps."""
    from trimesh.intersections import mesh_plane
    for m, col, lw in ((mesh, "#e07b39", 1.4), (pod, "#2b2f36", 0.8)):
        seg = mesh_plane(m, plane_normal=(1, 0, 0), plane_origin=(0, 0, 0))
        for (p, q) in seg:
            ax.plot([p[2], q[2]], [p[1], q[1]], color=col, lw=lw)
    ax.set_aspect("equal")
    ax.set_title(title, fontsize=11)
    ax.set_xlabel("back  <-  Z (mm)  ->  front")
    ax.set_ylabel("Y (mm), USB port at the bottom")
    ax.grid(alpha=0.3)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--pod", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    pod = h.pod_in_device_frame(a.pod)
    csm = h.clip_stand()
    cs, gt = h.to_trimesh(csm), h.to_trimesh(h.gate())
    lg_open, lg_closed = h.to_trimesh(h.leg_open()), h.to_trimesh(h.leg())
    # the clip-stand on a table at its natural lean
    ang = h.stand_angle(csm)
    R = trimesh.transformations.rotation_matrix(np.radians(90 - ang), [1, 0, 0])
    tbl = [m.copy() for m in (cs, gt, pod, lg_open)]
    for m in tbl:
        m.apply_transform(R)
    zmin = min(m.bounds[0][2] for m in (tbl[0], tbl[1], tbl[3]))
    for m in tbl:
        m.apply_translation((0, 0, -zmin))
    # the robot, with the pod in its head
    rbm, lift = h.robot()
    rb = h.to_trimesh(rbm)
    Rr = trimesh.transformations.rotation_matrix(np.radians(90 - h.LEAN), [1, 0, 0])
    pod_r = pod.copy(); pod_r.apply_transform(Rr); pod_r.apply_translation((0, 0, lift))

    fig = plt.figure(figsize=(18, 10))
    oc, gc, pc, rc = "#e07b39", "#c0601f", "#2b2f36", "#6fb3e0"
    L = ((-45, 45), (-55, 45), (-5, 85))
    lc = "#8a3d10"
    draw(fig.add_subplot(2, 4, 1, projection="3d"), [(tbl[0], oc), (tbl[1], gc), (tbl[3], lc), (tbl[2], pc)], 15, -70, "Clip-stand on a table (front)", L)
    draw(fig.add_subplot(2, 4, 2, projection="3d"), [(tbl[0], oc), (tbl[1], gc), (tbl[3], lc)], 20, 110, "Back: leg swung out", L)
    draw(fig.add_subplot(2, 4, 3, projection="3d"), [(tbl[0], oc), (tbl[1], gc), (tbl[3], lc), (tbl[2], pc)], 0, 0, f"Side: leans back {ang:.0f} deg, gap under the port", L)
    section(fig.add_subplot(2, 4, 4), trimesh.util.concatenate([cs, gt, lg_closed]), pod, "Worn: leg folded flat (cut)")
    LR = ((-55, 55), (-55, 55), (0, 135))
    draw(fig.add_subplot(2, 4, 5, projection="3d"), [(rb, rc), (pod_r, pc)], 10, -70, "Robot (front)", LR)
    draw(fig.add_subplot(2, 4, 6, projection="3d"), [(rb, rc), (pod_r, pc)], 10, -25, "Robot (three-quarter)", LR)
    draw(fig.add_subplot(2, 4, 7, projection="3d"), [(rb, rc)], 10, 110, "Robot (back: cable exit)", LR)
    draw(fig.add_subplot(2, 4, 8, projection="3d"), [(rb, rc)], 0, 0, "Robot (side)", LR)
    plt.tight_layout()
    plt.savefig(a.out, dpi=80)
    print("saved", a.out)