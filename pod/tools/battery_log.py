"""Read the pod's battery log over USB and say how fast it drained.

    python pod/tools/battery_log.py            # find the pod on USB, read it, save it, summarise it
    python pod/tools/battery_log.py --file X   # summarise a log file saved earlier
    python pod/tools/battery_log.py --port COM3

The pod keeps a battery log in memory (one entry every 10 minutes while it runs, 48 hours): minute,
percent, millivolts, usb, screen-on minutes, link-rest minutes. Typing `b` over the USB cable prints it.
Do not flash or reset the pod before reading: the log lives in its memory.
Opening the port here does not reset the pod (the reset lines are held off).

Per stretch on battery it prints the drain in percent and millivolts an hour, how much of that time the
screen was on, and how much the phone link rested (link sleep). Pass for link sleep: about 3 %/h or
better with the link resting most of the time (it was 6-8 %/h with the link on, 2.7 %/h with it off).
"""
import re
import sys
import time
from datetime import datetime
from pathlib import Path


def find_port():
    from serial.tools import list_ports
    for p in list_ports.comports():
        if p.vid == 0x303A:  # Espressif USB serial (the pod)
            return p.device
    return None


def read_from_pod(port):
    import serial
    s = serial.Serial()
    s.port, s.baudrate, s.dtr, s.rts, s.timeout = port, 115200, False, False, 0.3
    s.open()
    buf = b""
    end = time.time() + 2
    while time.time() < end:
        buf += s.read(4096)
    s.write(b"b\n")
    end = time.time() + 3
    while time.time() < end:
        buf += s.read(4096)
    s.close()
    return buf.decode(errors="replace")


def parse(text):
    rows = []
    for line in text.splitlines():
        p = [x.strip() for x in line.split(",")]
        if len(p) in (5, 6, 7) and all(x.lstrip("-").isdigit() for x in p):
            v = list(map(int, p))
            # old logs have no link-rest column (before 2026-12-01) and no deep-sleep column (before 2026-12-02)
            rows.append(v + [0] * (7 - len(v)))
    return rows


def slope(xs, ys):
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    d = sum((x - mx) ** 2 for x in xs)
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / d if d else 0.0


def runs_on_battery(rows):
    run = []
    for r in rows:
        if r[3] == 0:
            run.append(r)
        elif run:
            yield run
            run = []
    if run:
        yield run


def summarise(rows):
    if not rows:
        print("No log entries found. Is the pod running the battery-log firmware? Is it plugged in and awake?")
        return
    print(f"{len(rows)} entries, minute {rows[0][0]} to {rows[-1][0]}; now {rows[-1][1]} % ({rows[-1][2]} mV), "
          f"USB {'on' if rows[-1][3] else 'off'}\n")
    print(f"{'on battery (minutes)':<24}{'level':<12}{'%/h':>6}{'mV/h':>7}{'screen on':>11}{'link rested':>13}{'deep sleep':>12}")
    for run in runs_on_battery(rows):
        if len(run) < 3:
            continue
        mins = [r[0] for r in run]
        span = mins[-1] - mins[0]
        pct = -slope(mins, [r[1] for r in run]) * 60
        mv = -slope(mins, [r[2] for r in run]) * 60
        screen = run[-1][4] - run[0][4]
        rest = run[-1][5] - run[0][5]
        deep = run[-1][6] - run[0][6]
        print(f"{mins[0]:>5} - {mins[-1]:<5} ({span:>4} min)  {run[0][1]:>3}->{run[-1][1]:<3}%  {pct:6.1f}{mv:7.0f}"
              f"{screen:>8} min{rest:>9} min{deep:>8} min")
        # the last two hours of that stretch, to see a change late in the run
        tail = [r for r in run if r[0] >= mins[-1] - 120]
        if len(tail) >= 4 and span > 150:
            tm = [r[0] for r in tail]
            print(f"{'   last 2 hours':<24}{'':<12}{-slope(tm, [r[1] for r in tail]) * 60:6.1f}"
                  f"{-slope(tm, [r[2] for r in tail]) * 60:7.0f}")
    print("\nPass for link sleep: about 3 %/h or better, link rested most of the screen-off time.")


def main():
    args = sys.argv[1:]
    if "--file" in args:
        text = Path(args[args.index("--file") + 1]).read_text(encoding="utf-8", errors="replace")
    else:
        port = args[args.index("--port") + 1] if "--port" in args else find_port()
        if not port:
            sys.exit("The pod is not on USB (no Espressif serial port). Plug it in with a data cable and try again.")
        print(f"Reading the pod on {port} ...")
        text = read_from_pod(port)
        out = Path("battery-logs")
        out.mkdir(exist_ok=True)
        path = out / f"{datetime.now():%Y-%m-%d-%H%M}-pod-log.txt"
        path.write_text(text, encoding="utf-8")
        print(f"Saved the raw log to {path}\n")
    summarise(parse(text))


if __name__ == "__main__":
    main()