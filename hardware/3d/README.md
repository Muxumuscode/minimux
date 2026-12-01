# MiniMux holders (3D print)

Design and decisions: ``MINIMUX_HOLDERS_BACKLOG.md`` (repo root).

- ``minimux-clip-stand.stl``: holds the pod (USB-C port at the bottom) with a
  curved speaker horn over the top; locks onto a backpack strap or belt (up to
  ~40 mm wide); off the bag it stands on two front feet and the fold-out leg.
- ``minimux-clip-gate.stl``: the strap tunnel's back wall; slides up into the
  clip-stand and clicks; its tongue presses thin straps snug.
- ``minimux-clip-leg.stl``: the fold-out leg; snaps onto two pins near the top
  of the back; flat when worn, swings out to about 24 degrees for the stand.
- ``minimux-robot.stl``: the robot desk stand: a blocky body with a round head;
  the pod snaps into the head (same cup and snap), with its own horn and a
  hidden USB-C plug. Previews: ``preview.png``.

Made by ``make_minimux_holders.py`` from M5Stack's dimension drawing and its
official ``StopWatch.stl`` (github.com/m5stack/M5_Hardware); with ``--pod`` it
checks every fit against that model. ``render_minimux.py`` draws previews.
Earlier versions are in git history.
